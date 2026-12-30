package com.hivemind.voice

import android.Manifest
import android.app.Activity
import android.content.pm.PackageManager
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.util.Log
import android.view.View
import android.widget.Button
import android.widget.TextView
import java.util.concurrent.Executors

/**
 * Voice session with one agent.
 *
 * Big round button: tap once to talk, tap again to send; while the agent
 * speaks it becomes an interrupt (cut off → straight back to recording).
 * Small side button: cancel / do not send.
 *
 * The reply is STREAMED to TTS: while the turn runs, the hub's live
 * partial (task_delta stream, same source as the desktop client's live
 * chunks) is sentence-chunked and queued to TextToSpeech, so the agent
 * starts speaking from its first sentence.
 *
 * IDLE ──tap──▶ LISTENING ──tap──▶ THINKING ──first sentence──▶ STREAMING ──speech done──▶ IDLE
 *                  │                    │                          │ tap: cut off
 *                  └────── ✕ cancel anywhere ──────────────────────┴──▶ IDLE
 */
class VoiceActivity : Activity() {

    companion object {
        const val EXTRA_AGENT_ID = "agent_id"
        const val EXTRA_AGENT_NAME = "agent_name"
        const val EXTRA_AGENT_AVATAR = "agent_avatar"
        private const val TAG = "HiveVoice"
        private const val REQ_AUDIO = 42
        private const val POLL_MS = 700L
        private const val IDLE_POLL_MS = 2_500L
        private const val STALL_TIMEOUT_MS = 240_000L  // no text growth
        private const val NET_FAIL_TIMEOUT_MS = 45_000L  // consecutive poll failures
        private const val STOP_CONFIRM_MS = 12_000L  // bounded wait for a stop to confirm
        private const val MAX_UTTER_CHARS = 2000  // TTS rejects very long utterances
    }

    private enum class Phase { SETUP, IDLE, LISTENING, THINKING, STREAMING }

    private val io = Executors.newSingleThreadExecutor()
    private val ui = Handler(Looper.getMainLooper())

    private lateinit var sphere: SphereView
    private lateinit var usageBar: UsageBar
    private lateinit var status: TextView
    private lateinit var talk: Button
    private lateinit var cancel: Button
    private lateinit var steer: Button
    private var steerTarget = ""
    private var recordingTarget = ""
    private var postingText = false

    private fun updateSteer(task: String) {
        steerTarget = task
        steer.visibility = if (!chatMode && task.isNotEmpty() && !stopping &&
            (phase == Phase.THINKING || phase == Phase.STREAMING)) View.VISIBLE else View.GONE
        findViewById<Button>(R.id.chatSteer).isEnabled = task.isNotEmpty() && !postingText
    }

    private fun sendChat(target: String) {
        val draft = findViewById<android.widget.EditText>(R.id.chatDraft)
        val text = draft.text.toString()
        val thread = threadId
        if (text.isBlank() || postingText || thread.isEmpty()) return
        postingText = true
        updateSteer(steerTarget)
        val send = findViewById<Button>(R.id.chatSend)
        send.isEnabled = false
        io.execute {
            val result = runCatching {
                if (target.isEmpty()) api.postMessage(thread, text)
                else api.steer(thread, target, text)
            }
            ui.post {
                postingText = false
                send.isEnabled = true
                updateSteer(steerTarget)
                if (result.isSuccess) {
                    if (draft.text.toString() == text) draft.text.clear()
                    chatPanel?.refresh()
                } else draft.error = result.exceptionOrNull()?.message ?: "Message not confirmed"
            }
        }
    }
    private lateinit var stt: SttEngine
    private lateinit var tts: TtsEngine
    private lateinit var api: ApiClient
    private val approvals = ApprovalDialog()

    private var phase = Phase.SETUP
    private var agentId = ""
    private var agentName = ""
    private var threadId = ""
    /** Edge-triggered working chrome (sphere THINKING + visible cancel)
     *  for the session agent being busy in ANOTHER thread — the DM's own
     *  activity endpoint stays quiet there, so without the roster's
     *  agent-global busy flag the screen would show idle mid-task. */
    private var showingAgentBusy = false
    /** A stop was requested and the agent has NOT confirmed free yet.
     *  A long-running command (big build, batch job) is healthy work:
     *  the agent finishes it before going free, so the turn stays
     *  "busy" throughout — easily minutes. Input stays locked until
     *  the polls below see the agent actually idle.
     *  Written on the io thread (confirm loops), read on the UI thread. */
    @Volatile private var stopping = false
    /** A message was sent while the agent was still busy/cancelling.
     *  The hub durably queues the wake; the UI must neither stream the
     *  dying turn's partial as the answer nor give up in the dead zone
     *  between the old turn dying and the queued wake dispatching. */
    private var queuedBehindStop = false
    private var lastMessageId = ""
    private val finalReply = StringBuilder()

    // -- conversation watch ----------------------------------------------------------
    /** Agent id -> display name, for "PA says: …" conversation attribution. */
    private var agentNames = mapOf<String, String>()
    /** A whole message awaiting speech: the text plus WHO sent it, so
     *  it can be read in the sender's own voice (Phase 68). */
    /** Edge-triggered state-change announcements (see AgentStateAnnouncer).
     *  The session agent's routine working/finished edges are skipped —
     *  the reply stream itself narrates it. */
    private val stateAnnouncer = AgentStateAnnouncer(
        enabled = { Prefs.stateAnnounce(this) },
        suppressedAgentId = { agentId },
    )

    private data class PendingNote(val senderId: String, val text: String)
    /** Whole messages awaiting speech — only ever drained at IDLE, so an
     *  arriving note can never interleave with recording or a live reply. */
    private val pendingSpeech = ArrayDeque<PendingNote>()

    // -- streaming-speech state ---------------------------------------------
    /** The reply text [spokenLen] refers to (live partial while busy). */
    private var streamText = ""
    /** Chars of [streamText] already queued to TTS. */
    private var spokenLen = 0
    private var turnDone = false
    /** App is backgrounded: the speech drain freezes (no on-device audio)
     *  but the agent's turn is NEVER cancelled — work continues
     *  server-side and the unheard remainder speaks on resume. */
    private var backgrounded = false
    /** Last time the reply visibly grew (partial or stored messages) —
     *  a turn only times out when it STALLS, never for being long. */
    private var lastProgressMs = 0L
    private var lastPartialLen = 0
    /** Partial length a stalled narration gave up at — conversationWatch must not
     *  re-narrate the same stuck turn until the partial GROWS past this
     *  (reset when the turn ends / busy goes false). */
    private var narrationGiveUpLen = 0
    /** Text already queued to TTS from the live partial feed (snapshot of
     *  streamText[0..spokenLen]). When the turn's stored messages arrive
     *  later (stall-abort recovery / long gaps), only the final-text tail
     *  past the credited prefix is spoken — never the whole reply twice. */
    private var narratedLive = ""
    /** Chars of finalReply already spoken, via live-feed credit or an
     *  earlier final-tail pass. Monotonic within a turn. */
    private var finalCredit = 0
    /** First consecutive poll-failure time (0 = polls healthy). Written on
     *  the io thread, read on the UI thread. */
    @Volatile private var netFailSince = 0L
    /** Invalidates in-flight poll ticks: a tick fetched under an older
     *  generation is dropped in [handleTick], so a cancelled turn's stale
     *  partial can never resurrect speech inside the NEXT turn. */
    private var turnGen = 0

    private var speakAnimator: Runnable? = null
    private var lastStatusUpdate = 0L
    private var lastTalkClick = 0L

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        setContentView(R.layout.activity_voice)

        // A voice session must never let the screen time out: locking
        // pauses us, which cancels recording / kills the audio reply.
        window.addFlags(android.view.WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)

        agentId = intent.getStringExtra(EXTRA_AGENT_ID).orEmpty()
        agentName = intent.getStringExtra(EXTRA_AGENT_NAME).orEmpty()
        val agentName = this.agentName
        findViewById<TextView>(R.id.agentNameText).text = agentName
        findViewById<android.widget.ImageView>(R.id.agentAvatar).setImageBitmap(
            Avatars.bitmap(this, agentName,
                intent.getStringExtra(EXTRA_AGENT_AVATAR).orEmpty()))

        sphere = findViewById(R.id.sphereView)
        usageBar = UsageBar(findViewById(R.id.voiceUsage), findViewById(R.id.chatUsage))
        status = findViewById(R.id.statusText)
        talk = findViewById(R.id.talkButton)
        // Fixed bottom row: STOP — TALK — CHAT (lee 2026-10-14: chat
        // lives right of TALK; the chat screen has a top-left back arrow).
        findViewById<android.widget.ImageButton>(R.id.chatButton)
            .setOnClickListener { showChatMode() }
        findViewById<android.widget.ImageButton>(R.id.chatBackButton)
            .setOnClickListener { showVoiceMode() }
        cancel = findViewById(R.id.cancelButton)
        steer = findViewById(R.id.steerButton)
        steer.setOnClickListener {
            if (steerTarget.isEmpty() || stopping ||
                (phase != Phase.THINKING && phase != Phase.STREAMING)) return@setOnClickListener
            tts.stop()
            stopSpeakAnimator()
            turnGen++
            recordingTarget = steerTarget
            maybeStartListening()
            if (phase == Phase.LISTENING) {
                talk.isEnabled = true
                talk.text = "STEER"
                steer.visibility = View.GONE
            }
        }
        findViewById<Button>(R.id.chatSend).setOnClickListener { sendChat("") }
        findViewById<Button>(R.id.chatSteer).setOnClickListener {
            if (steerTarget.isNotEmpty()) sendChat(steerTarget)
        }

        api = ApiClient(Prefs.hubUrl(this), Prefs.apiKey(this))
        stt = SttEngine(
            this,
            onLevel = { if (phase == Phase.LISTENING) sphere.setLevel(it) },
            onTranscript = { text ->
                if (phase == Phase.LISTENING) {
                    // Live transcript (tail) so the user sees capture is
                    // alive — throttled to cut accessibility event churn.
                    val now = System.currentTimeMillis()
                    if (now - lastStatusUpdate > 300) {
                        lastStatusUpdate = now
                        status.text = if (text.isEmpty()) "Listening…"
                        else "…" + text.takeLast(160)
                    }
                }
            },
            onStopped = { msg -> onEngineStopped(msg) },
        )
        tts = TtsEngine(this, onQueueEmpty = {
            ui.post {
                if (phase == Phase.STREAMING && turnDone) toIdle("")
            }
        }, onInitFailed = {
            status.text = "No text-to-speech engine on this device — " +
                          "replies will be silent"
        })
        // On-device Kokoro (audio.cpp — same voices as desktop).
        // Blocking model load (~1-4s) on a bg thread; on failure the
        // system-TTS path simply stays active.
        Thread { tts.initLocal(applicationContext) }.start()
        // Per-agent voice (chosen in VoicePickerActivity); "" = default.
        Prefs.voiceFor(this, agentId).ifEmpty { null }?.let {
            tts.preferredVoiceName = it
        }
        // Push-to-talk hold (2026-10-14): agents never talk over the
        // user's recording — capture transitions hold/resume playback;
        // the interrupted sentence restarts on release (Android TTS
        // has no mid-word pause).
        stt.onRecordingChanged = { rec ->
            android.util.Log.i("HiveVoice", "hold wiring: rec=$rec")
            ui.post { tts.setHeld(rec) }
        }

        talk.isEnabled = false
        status.text = "Connecting…"

        talk.setOnClickListener {
            // Debounce: a double-fired click would TALK->SEND an empty take.
            val now = System.currentTimeMillis()
            if (now - lastTalkClick < 500) return@setOnClickListener
            lastTalkClick = now
            when (phase) {
                // stopping: input is locked until the stop confirms
                // (talk.isEnabled is false too — this is the backstop).
                Phase.IDLE -> if (!stopping) maybeStartListening()
                Phase.LISTENING -> sendTranscript()
                Phase.STREAMING -> interruptAndTalk()
                else -> Unit  // SETUP/THINKING: disabled
            }
        }
        cancel.setOnClickListener { cancelCurrent() }

        openThread()
    }

    // -- Setup ------------------------------------------------------------

    /** Chat mode: full history panel over the sphere. Voice capture /
     *  TTS keep running underneath — this is a VIEW switch, not a
     *  session change. */
    private fun showChatMode() {
        if (chatMode) return
        chatMode = true
        updateSteer(steerTarget)
        sphere.visibility = android.view.View.GONE
        findViewById<android.view.View>(R.id.buttonRow).visibility = android.view.View.GONE
        findViewById<android.view.View>(R.id.chatPanel).visibility = android.view.View.VISIBLE
        findViewById<android.widget.TextView>(R.id.chatTitle).text = agentName
        if (chatPanel == null)
            chatPanel = ChatPanel(this, api, threadId, agentName,
                findViewById(R.id.chatList))
        chatPanel?.refresh()
    }

    private fun showVoiceMode() {
        if (!chatMode) return
        chatMode = false
        updateSteer(steerTarget)
        findViewById<android.view.View>(R.id.chatPanel).visibility = android.view.View.GONE
        sphere.visibility = android.view.View.VISIBLE
        findViewById<android.view.View>(R.id.buttonRow).visibility = android.view.View.VISIBLE
    }

    override fun onBackPressed() {
        if (chatPanel?.closeMedia() == true) return
        if (chatMode) showVoiceMode() else super.onBackPressed()
    }

    private fun openThread() {
        io.execute {
            try {
                threadId = api.openDm(agentId)
                lastMessageId = api.latestMessageId(threadId)
                // 2026-10-01: opening the voice chat == viewing the
                // thread — clear the hub's unread mark (best effort).
                runCatching { api.markRead(threadId) }
                val roster = runCatching { api.listAgents() }.getOrDefault(emptyList())
                agentNames = roster.associate { it.id to it.name }
                ui.post {
                    usageBar.update(roster.firstOrNull { it.id == agentId })
                    toIdle("Tap TALK and speak")
                    ui.postDelayed(conversationWatch, IDLE_POLL_MS)
                }
            } catch (e: Exception) {
                ui.post {
                    status.text = "Couldn't open conversation:\n${e.message}\n(tap to retry)"
                    status.setOnClickListener {
                        if (phase == Phase.SETUP) {
                            status.text = "Connecting…"
                            openThread()
                        }
                    }
                }
            }
        }
    }

    // -- Phase transitions --------------------------------------------------

    private fun toIdle(message: String) {
        turnGen++
        stopping = false
        queuedBehindStop = false
        phase = Phase.IDLE
        recordingTarget = ""
        updateSteer("")
        finalReply.clear()
        finalCredit = 0
        narratedLive = ""
        streamText = ""
        spokenLen = 0
        turnDone = false
        sphere.setSphereState(SphereState.IDLE)
        sphere.setLevel(0f)
        stopSpeakAnimator()
        talk.text = "TALK"
        talk.setBackgroundResource(R.drawable.btn_talk)
        talk.isEnabled = true
        cancel.visibility = View.INVISIBLE
        if (message.isNotEmpty()) status.text = message
        // Notes that arrived mid-turn wait for exactly this moment.
        if (pendingSpeech.isNotEmpty()) speakPending()
    }

    private fun maybeStartListening() {
        if (checkSelfPermission(Manifest.permission.RECORD_AUDIO) !=
            PackageManager.PERMISSION_GRANTED) {
            requestPermissions(arrayOf(Manifest.permission.RECORD_AUDIO), REQ_AUDIO)
            return
        }
        phase = Phase.LISTENING
        sphere.setSphereState(SphereState.LISTENING)
        talk.text = "SEND"
        talk.setBackgroundResource(R.drawable.btn_talk_active)
        cancel.visibility = View.VISIBLE
        status.text = if (stt.engineReady) "Listening…"
        else "Loading speech model…"
        stt.start()
    }

    private fun sendTranscript() {
        sphere.setLevel(0f)
        phase = Phase.THINKING
        turnGen++
        // New turn: old narration state must not credit or trim new messages.
        narratedLive = ""
        finalReply.clear()
        finalCredit = 0
        // The streamed reply comes from the SESSION agent — re-apply its
        // voice (a just-spoken conversation note may have left another agent's
        // voice active on the engine).
        tts.applyVoice(voiceNameFor(agentId))
        sphere.setSphereState(SphereState.PROCESSING)
        talk.text = "···"
        talk.setBackgroundResource(R.drawable.btn_talk)
        talk.isEnabled = false
        cancel.visibility = View.VISIBLE
        status.text = "Transcribing…"
        lastProgressMs = System.currentTimeMillis()
        lastPartialLen = 0
        netFailSince = 0L

        // Capture teardown + tail decode finish off the UI thread; the
        // message is posted once the transcript is FINAL (the alternative —
        // reading it here — would drop the last fraction of a second of
        // speech, or block the UI on the capture-thread join).
        val target = recordingTarget
        stt.stop {
            if (phase != Phase.THINKING) return@stop  // cancelled meanwhile
            val text = stt.transcript.trim()
            if (text.isEmpty()) {
                toIdle("Didn't catch that — tap TALK to retry")
                return@stop
            }
            ui.post { status.text = "Sending…" }
            io.execute { postTranscript(text, target) }
        }
    }

    /** Clean whisper artifacts without ever splitting the user's input
     *  into separate hub messages. Sentence splitting is for outbound TTS
     *  narration only. */
    private fun sanitizeTranscript(text: String): String {
        val original = text.trim()
        if (original.isEmpty()) return ""
        val cleaned = StringBuilder()
        var removedArtifact = false
        var i = 0
        while (i < original.length) {
            while (i < original.length && original[i].isWhitespace()) i++
            if (i >= original.length) break
            var end = i
            while (end < original.length) {
                val c = original[end++]
                if (c == '.' || c == '!' || c == '?' || c == '\n') break
            }
            val part = original.substring(i, end).trim()
            if (part.isNotEmpty()) {
                if (isSilenceArtifact(part)) {
                    removedArtifact = true
                } else {
                    if (cleaned.isNotEmpty()) cleaned.append(' ')
                    cleaned.append(part)
                }
            }
            i = end
        }
        return if (removedArtifact) cleaned.toString() else original
    }

    // whisper silence/noise artifacts — never send these to the hub as
    // user messages (lee, 2026-10-25: [BLANK_AUDIO] landed in Bob's
    // context as an unanswered question).
    private fun isSilenceArtifact(part: String): Boolean {
        val norm = part.filter { it.isLetterOrDigit() }.lowercase()
        return norm.isEmpty() || norm == "blankaudio" || norm == "silence"
    }

    /** Post the complete transcript as exactly ONE user message. A vanished
     *  DM is re-resolved once before surfacing a failure. */
    private fun postTranscript(text: String, target: String = "") {
        val cleaned = sanitizeTranscript(text)
        if (cleaned.isEmpty()) {
            ui.post { toIdle("Didn't catch that — tap TALK to retry") }
            return
        }
        try {
            sendAndEnterWait(cleaned, target)
        } catch (e: Exception) {
            if (target.isEmpty() && reresolveIfThreadGone(e)) {
                try {
                    sendAndEnterWait(cleaned)
                    return
                } catch (_: Exception) {
                    // fall through to the visible failure below
                }
            }
            ui.post {
                toIdle("Send failed: ${e.message}")
                speakNotice("Your message didn't send. " +
                            "Check the connection and try again.")
            }
        }
    }

    /**
     * Post the transcript and enter the matching wait state. The agent
     * is POLLED FIRST: if it is still tied up — finishing a long-running
     * command, working a task on another thread — the hub durably
     * queues the message's wake, so say "queued"
     * and wait for the REAL reply turn instead of streaming the dying
     * turn's leftovers as if they answered (the "old message read out"
     * bug).
     */
    private fun sendAndEnterWait(text: String, target: String = "") {
        val preAct = runCatching { api.activity(threadId) }.getOrNull()
        val agentBusy = runCatching {
            api.listAgents().firstOrNull { it.id == agentId }?.busy == true
        }.getOrDefault(false)
        val queued = target.isEmpty() && (preAct?.cancelling == true || agentBusy)
        if (target.isEmpty()) api.postMessage(threadId, text, source = "voice")
        else api.steer(threadId, target, text, source = "voice")
        ui.post {
            if (phase != Phase.THINKING) return@post
            queuedBehindStop = queued
            sphere.setSphereState(SphereState.THINKING)
            status.text = if (queued)
                "${agentName.ifEmpty { "Agent" }} is busy — " +
                    "your message is queued\u2026"
            else "Thinking\u2026"
            ui.postDelayed(pollTick, POLL_MS)
        }
    }

    /**
     * The cached DM thread id can dangle: the thread may be deleted from
     * another client while we sit on it (2026-09-30 incident — the app
     * 404-looped forever and voice messages posted into the void). When a
     * call fails with HTTP 404 thread-not-found, re-resolve the canonical
     * DM via openDm and let the caller retry/continue. Returns true when
     * the thread was re-resolved.
     */
    private fun reresolveIfThreadGone(e: Exception): Boolean {
        if (e !is ApiException || e.code != 404) return false
        return try {
            threadId = api.openDm(agentId)
            lastMessageId = api.latestMessageId(threadId)
            runCatching { api.markRead(threadId) }
            narratedLive = ""
            finalReply.clear()
            finalCredit = 0
            Log.w(TAG, "DM thread vanished - re-resolved to $threadId")
            true
        } catch (e2: Exception) {
            Log.w(TAG, "DM re-resolve failed: ${e2.message}")
            false
        }
    }

    // -- DM idle watch -------------------------------------------------

    /**
     * At IDLE, poll the current DM for anything new. Agent
     * messages become pending speech — spoken ONLY at idle boundaries,
     * in arrival order, one after another (TTS is itself a serial
     * queue). While the user records or a reply streams, arriving notes
     * wait silently: voices never mix.
     */
    /** Full-chat panel (bottom-bar chat icon, 2026-10-14). */
    private var chatPanel: ChatPanel? = null
    private var chatMode = false

    private val conversationWatch = object : Runnable {
        override fun run() {
            if (backgrounded || isDestroyed) return
            if (phase != Phase.IDLE) {
                // Active turns skip the idle message watch. Refresh stats at
                // roster cadence, independently of fast streaming polls.
                io.execute {
                    val agent = runCatching { api.listAgents().firstOrNull { it.id == agentId } }.getOrNull()
                    ui.post {
                        if (!backgrounded && !isDestroyed) {
                            usageBar.update(agent)
                            approvals.update(this@VoiceActivity, api, io, agent)
                            ui.removeCallbacks(this)
                            ui.postDelayed(this, IDLE_POLL_MS)
                        }
                    }
                }
                return
            }
            io.execute {
                try {
                    val fresh = mutableListOf<PendingNote>()
                    var dmConsumed = false
                    for (m in api.messagesAfter(threadId, lastMessageId)) {
                        lastMessageId = m.id
                        dmConsumed = true
                        if (m.senderKind == "agent" && m.body.isNotBlank()) {
                            // Accumulate into the turn's final text and speak
                            // only the unheard tail (credited against the live
                            // narration). Per-message credit — never re-reads
                            // earlier messages.
                            if (finalReply.isNotEmpty()) finalReply.append(' ')
                            finalReply.append(m.body.trim())
                            val tail = unheardFinalTail()
                            if (tail.isNotEmpty())
                                fresh.add(PendingNote(m.senderId, tail))
                        }
                    }
                    if (chatMode && dmConsumed) chatPanel?.refresh()
                    // Live-turn watch: a reply STARTED ELSEWHERE (desktop /
                    // web / routine) streams into the hub's partial feed —
                    // narrate it as it grows instead of waiting for the
                    // stored message (2026-09-29: "chunks sit in the live
                    // feed while the user waits").
                    val act = runCatching { api.activity(threadId) }.getOrNull()
                    // Agent state edge watch (2026-10-01): read state
                    // transitions aloud, edge-triggered + dwelled. Also
                    // refresh agentNames so conversation notes name new agents.
                    val roster = runCatching { api.listAgents() }
                        .getOrDefault(emptyList())
                    // Agent-global busy (any thread) — the roster is the
                    // only source; the thread activity endpoint below is
                    // blind to turns running outside this DM.
                    val me = roster.firstOrNull { it.id == agentId }
                    if (roster.isNotEmpty()) {
                        agentNames = roster.associate { it.id to it.name }
                        // Announcement notes carry the transitioning
                        // agent's id, so speakPending reads them in THAT
                        // agent's configured voice (falls back to the
                        // session voice) — you can tell who it is by ear.
                        for (ann in stateAnnouncer.diff(roster))
                            fresh.add(PendingNote(ann.agentId, ann.text))
                    }
                    // Clear the persisted unread marks (66c) for anything
                    // this session consumed, or desktop/web show phantom
                    // unread from voice sessions.
                    if (dmConsumed) runCatching { api.markRead(threadId) }
                    ui.post {
                        usageBar.update(me)
                        approvals.update(this@VoiceActivity, api, io, me)
                        updateSteer(act?.steerTask.orEmpty())
                        // Stop confirmation (agent level): the agent was
                        // told to stop while a long-running command was
                        // in progress and it stayed busy past the bounded
                        // wait — stand down only
                        // now that the roster confirms it is free.
                        if (stopping && me != null && !me.busy) {
                            stopping = false
                            showingAgentBusy = false
                            toIdle("Stopped")
                        }
                        if (act != null) {
                            if (!act.busy) narrationGiveUpLen = 0
                            // Busy alone is enough to start: the empty-
                            // partial guard used to block entry while the
                            // agent was mid-tool-call (0 > 0). After a
                            // stall-abort the give-up mark still demands
                            // partial GROWTH before re-narrating.
                            else if (narrationGiveUpLen == 0 ||
                                     act.partial.length > narrationGiveUpLen)
                                startIdleNarration()
                        }
                        if (fresh.isNotEmpty()) {
                            pendingSpeech.addAll(fresh)
                            speakPending()
                        }
                        // Working chrome, edge-triggered on the roster's
                        // agent-global busy flag: busy in ANOTHER thread
                        // shows the sphere working + a Stop button, which
                        // agent-cancel (not the thread cancel) stops.
                        // Only transitions AT IDLE are recorded: chrome/
                        // narration/recording phases own the screen, and
                        // recording a busy edge mid-turn would suppress
                        // the chrome when the turn hands back to IDLE
                        // with the agent still working. A vanished roster
                        // fetch (me == null) keeps the last state.
                        if (me != null && phase == Phase.IDLE &&
                                me.busy != showingAgentBusy) {
                            showingAgentBusy = me.busy
                            if (me.busy) {
                                sphere.setSphereState(SphereState.THINKING)
                                status.text =
                                    "${agentName.ifEmpty { "Agent" }} is working\u2026"
                                cancel.visibility = View.VISIBLE
                            } else {
                                sphere.setSphereState(SphereState.IDLE)
                                cancel.visibility = View.INVISIBLE
                                // Clear only labels WE set — never
                                // clobber status text from other paths
                                // ("Stopping\u2026" = our own cancel).
                                val was = "${agentName.ifEmpty { "Agent" }} is working\u2026"
                                if (status.text.toString() == was ||
                                        status.text.toString() == "Stopping\u2026")
                                    status.text = ""
                            }
                        }
                        ui.postDelayed(this, IDLE_POLL_MS)
                    }
                } catch (e: Exception) {
                    if (!reresolveIfThreadGone(e))
                        Log.w(TAG, "conversation poll failed: ${e.message}")
                    ui.postDelayed(this, IDLE_POLL_MS)
                }
            }
        }
    }

    /**
     * Narrate a live turn the USER did not start here (desktop/web/routine
     * reply on this DM thread): mirror sendTranscript's THINKING setup and
     * let pollTick/handleTick drive the same sentence-by-sentence streaming
     * as a voice-started reply. pollTick consumes the final stored message
     * itself, so conversationWatch never speaks it twice.
     */
    private fun startIdleNarration() {
        if (phase != Phase.IDLE) return
        turnGen++
        narratedLive = ""
        finalReply.clear()
        finalCredit = 0
        streamText = ""
        spokenLen = 0
        lastPartialLen = 0
        lastProgressMs = System.currentTimeMillis()
        netFailSince = 0L
        phase = Phase.THINKING
        tts.applyVoice(voiceNameFor(agentId))
        sphere.setSphereState(SphereState.THINKING)
        talk.text = "\u00b7\u00b7\u00b7"
        talk.setBackgroundResource(R.drawable.btn_talk)
        talk.isEnabled = false
        cancel.visibility = View.VISIBLE
        status.text = "Replying\u2026"
        ui.postDelayed(pollTick, POLL_MS)
    }

    /**
     * Speak a short status notice aloud — voice-first UX: the user is not
     * watching the screen, so abnormal endings must be HEARD. Call AFTER
     * toIdle; re-enters STREAMING for the notice and returns to IDLE via
     * onQueueEmpty when it has played.
     */
    private fun speakNotice(text: String) {
        tts.applyVoice(voiceNameFor(agentId))
        turnDone = true            // standalone utterance: nothing more coming
        streamText = text
        spokenLen = 0
        drainSpeech(flush = true)
    }

    /**
     * The voice a message should be READ in: the sender's configured
     * voice when they have one (VoicePickerActivity), else the session
     * agent's, else null = engine default. This is what makes an conversation
     * note from Honey sound like Honey while chatting with PA.
     */
    private fun voiceNameFor(senderId: String): String? {
        Prefs.voiceFor(this, senderId).ifEmpty { null }?.let { return it }
        if (senderId != agentId)
            Prefs.voiceFor(this, agentId).ifEmpty { null }?.let { return it }
        return null
    }

    /** Speak the next pending note — IDLE only. */
    private fun speakPending() {
        if (phase != Phase.IDLE || pendingSpeech.isEmpty()) return
        if (backgrounded) return  // notes speak on resume via conversationWatch
        val note = pendingSpeech.removeFirst()
        tts.applyVoice(voiceNameFor(note.senderId))
        turnDone = true            // standalone note: nothing more coming
        streamText = note.text
        spokenLen = 0
        drainSpeech(flush = true)  // queues it whole → STREAMING via queueSpeech
    }

    /** First chunk of the reply is being spoken: go green, stay receiving. */
    private fun enterStreaming() {
        phase = Phase.STREAMING
        sphere.setSphereState(SphereState.SPEAKING)
        talk.text = "TALK"          // interrupt-into-recording
        talk.setBackgroundResource(R.drawable.btn_talk)
        talk.isEnabled = true
        cancel.visibility = View.VISIBLE
        status.text = ""
        startSpeakAnimator()
    }

    // -- Turn polling + streamed speech ---------------------------------------

    private val pollTick = object : Runnable {
        override fun run() {
            if (phase != Phase.THINKING && phase != Phase.STREAMING) return
            val now = System.currentTimeMillis()
            if (netFailSince != 0L && now - netFailSince > NET_FAIL_TIMEOUT_MS) {
                tts.stop()
                narratedLive = streamText.substring(0, spokenLen)
                narrationGiveUpLen = lastPartialLen
                toIdle("Connection lost")
                speakNotice("I lost the connection to the hub. " +
                            "Check your network, then ask again.")
                return
            }
            if (now - lastProgressMs > STALL_TIMEOUT_MS) {
                tts.stop()
                narratedLive = streamText.substring(0, spokenLen)
                narrationGiveUpLen = lastPartialLen
                toIdle("Agent stopped responding")
                speakNotice("The agent stopped responding partway through. " +
                            "I'll read the full reply out when it arrives.")
                return
            }
            val gen = turnGen
            io.execute {
                try {
                    val act = api.activity(threadId)
                    var appended = false
                    for (m in api.messagesAfter(threadId, lastMessageId)) {
                        lastMessageId = m.id
                        if (m.senderKind == "agent" && m.body.isNotBlank()) {
                            if (finalReply.isNotEmpty()) finalReply.append(' ')
                            finalReply.append(m.body.trim())
                            appended = true
                        }
                    }
                    netFailSince = 0L
                    // finalReply + activity state converge on this thread;
                    // hand a snapshot to the UI side.
                    val busy = act.busy
                    val error = act.error
                    val partial = act.partial
                    val cancelling = act.cancelling
                    val grew = appended || partial.length > lastPartialLen
                    if (partial.isNotEmpty()) lastPartialLen = partial.length
                    ui.post {
                        if (gen == turnGen) updateSteer(act.steerTask)
                        handleTick(busy, error, partial, cancelling, gen, grew)
                    }
                } catch (e: Exception) {
                    // A vanished DM thread is not a network blip — re-resolve
                    // onto the canonical DM and keep polling.
                    if (reresolveIfThreadGone(e)) {
                        netFailSince = 0L
                    } else if (netFailSince == 0L) {
                        // Transient hub/network blip — keep polling until the
                        // failure streak itself times out (checked above).
                        netFailSince = System.currentTimeMillis()
                    }
                    ui.postDelayed(this, POLL_MS)
                }
            }
        }
    }

    private fun handleTick(busy: Boolean, error: String, partial: String,
                           cancelling: Boolean, gen: Int, grew: Boolean) {
        if (gen != turnGen) return  // stale tick from a cancelled turn
        if (phase != Phase.THINKING && phase != Phase.STREAMING) return
        if (grew) lastProgressMs = System.currentTimeMillis()
        if (error.isNotEmpty()) {
            tts.stop()
            toIdle("Agent error: $error")
            speakNotice("Sorry, the agent hit an error and stopped. " +
                        "Please try again.")
            return
        }
        // Stop confirmation: only stand down once the turn actually died.
        if (!busy && stopping) {
            toIdle("Stopped")
            return
        }
        // A cancelling turn's partial is the OLD reply on its way out —
        // never stream it as the answer; just wait for the turn to
        // clear. Suppresses the stall watchdog too: a long-running
        // command legitimately holds the cancelling turn live until the
        // work completes — easily minutes — and that is by design.
        if (busy && cancelling) {
            lastProgressMs = System.currentTimeMillis()
            ui.postDelayed(pollTick, POLL_MS)
            return
        }
        if (busy && queuedBehindStop) queuedBehindStop = false
        if (!busy && queuedBehindStop) {
            // Dead zone: the old turn died and the hub hasn't dispatched
            // our queued message's wake yet. Not done — the reply is
            // still coming. lastProgressMs is deliberately NOT refreshed
            // here: the stall watchdog stays armed as the safety net if
            // the wake is never dispatched (a normal dispatch lands in
            // ~1 tick, far below STALL_TIMEOUT).
            ui.postDelayed(pollTick, POLL_MS)
            return
        }
        // The text the spoken length refers to: the live partial while the
        // turn runs, the final message body once it's stored.
        if (!busy && finalReply.isNotEmpty()) {
            // Turn over with posted messages: the final text is the source
            // of truth. Speak only what neither the live feed nor an
            // earlier final-tail pass already covered.
            if (spokenLen > 0) narratedLive = streamText.substring(0, spokenLen)
            val tail = unheardFinalTail()
            if (tail.isNotEmpty()) {
                if (backgrounded)
                    pendingSpeech.add(PendingNote(agentId, tail))
                else
                    queueSpeech(tail)
            }
            // Consumed: keep the backgrounded hand-off below from re-adding
            // this text as a stream tail.
            streamText = ""
            spokenLen = 0
        } else {
        val next = partial
        if (busy && next.isEmpty()) {
            // Transient empty partial (tool call / turn hand-over): keep
            // the speech cursor — an empty source must NOT reset it.
            ui.postDelayed(pollTick, POLL_MS)
            return
        }
        if (!next.startsWith(streamText)) {
            // Source diverged (revision): re-speak only from the first
            // differing character, never the whole message again.
            val lcp = next.commonPrefixWith(streamText).length
            if (streamText.isNotEmpty() && lcp < spokenLen) {
                Log.d(TAG, "stream diverged at $lcp (spoken=$spokenLen)")
            }
            spokenLen = minOf(spokenLen, lcp)
            streamText = next
        } else {
            streamText = next
        }
        drainSpeech(flush = !busy)
        // The posted message for this turn arrives after the turn ends (or
        // via the conversation watch mid-turn); remember exactly what the live
        // feed already queued so the message handler can trim down to the
        // unheard tail instead of re-reading the whole reply.
        if (spokenLen > 0) narratedLive = streamText.substring(0, spokenLen)
        }
        if (busy) {
            ui.postDelayed(pollTick, POLL_MS)
        } else {
            turnDone = true
            // Turn finished while backgrounded: the drain was frozen, so
            // everything past the spoken cursor was never heard — and
            // toIdle() below wipes that cursor. Hand the unheard tail to
            // the pending-note queue instead; it speaks on resume via the
            // re-armed conversationWatch / onResume drain.
            if (backgrounded && spokenLen < streamText.length) {
                val tail = streamText.substring(spokenLen).trim()
                if (tail.isNotEmpty())
                    pendingSpeech.add(PendingNote(agentId, tail))
            }
            if (tts.outstanding == 0) toIdle("")
        }
    }

    /**
     * Queue newly-completed sentences of [streamText] to TTS. While the
     * turn is still running only text up to a SAFE sentence boundary is
     * spoken (the tail may be mid-sentence and still change); [flush]
     * speaks the remainder once the turn is done.
     */
    /** The not-yet-heard tail of the turn's accumulated final messages.
     *  Credits everything the live feed already queued (narratedLive) and
     *  everything a previous pass spoke (finalCredit); advances the credit
     *  so repeated calls never re-speak. */
    private fun unheardFinalTail(): String {
        val ft = finalReply.toString()
        if (ft.isEmpty()) return ""
        var credit = ft.commonPrefixWith(narratedLive).length
        if (credit < finalCredit) credit = finalCredit
        finalCredit = ft.length
        return if (credit < ft.length) ft.substring(credit).trim() else ""
    }

    private fun drainSpeech(flush: Boolean) {
        // Frozen while backgrounded: nothing reaches TTS (no on-device
        // audio) and the spoken cursor holds, so onResume can speak the
        // unheard remainder instead of losing the reply.
        if (backgrounded) return
        if (flush) {
            val tail = streamText.substring(spokenLen).trim()
            if (tail.isNotEmpty()) queueSpeech(tail)
            spokenLen = streamText.length
            return
        }
        var end = -1
        for (i in streamText.length - 1 downTo spokenLen + 1) {
            val ch = streamText[i - 1]
            if ((ch == '.' || ch == '!' || ch == '?' || ch == ':' ||
                        ch == ';' || ch == '\n') && streamText[i].isWhitespace()) {
                end = i
                break
            }
        }
        if (end > spokenLen) {
            val chunk = streamText.substring(spokenLen, end).trim()
            if (chunk.isNotEmpty()) queueSpeech(chunk)
            spokenLen = end
        }
    }

    private fun queueSpeech(text: String) {
        val clean = SpeechText.forSpeech(text)
        if (clean.isEmpty()) return
        // TextToSpeech silently REJECTS very long utterances (typical cap
        // ~4000 chars) — a single oversized sentence would vanish from the
        // spoken reply. Split on word boundaries so nothing is dropped.
        var rest = clean
        while (rest.length > MAX_UTTER_CHARS) {
            var cut = rest.lastIndexOf(' ', MAX_UTTER_CHARS)
            if (cut < MAX_UTTER_CHARS / 2) cut = MAX_UTTER_CHARS
            queueSpeechChunk(rest.substring(0, cut))
            rest = rest.substring(cut).trimStart()
        }
        queueSpeechChunk(rest)
    }

    private fun queueSpeechChunk(text: String) {
        if (text.isEmpty()) return
        Log.d(TAG, "speak chunk: ${text.take(40)}…")
        tts.speakQueued(text)
        if (phase == Phase.THINKING || phase == Phase.IDLE) enterStreaming()
    }

    // -- Interrupt / cancel ---------------------------------------------------

    private fun onEngineStopped(msg: String) {
        when {
            phase != Phase.LISTENING ->
                status.text = msg  // never swallow an idle-phase failure
            stt.transcript.isNotEmpty() -> {
                status.text = "⚠ $msg — SEND keeps what you have, TALK restarts"
                // Phase stays LISTENING: SEND posts stt.transcript as-is.
            }
            else -> toIdle(msg)
        }
    }

    /** Cut the agent's reply short and immediately start recording. The
     *  user is about to queue a NEW message — cancel the old turn in the
     *  background (no idle-wait: the send's pre-poll handles the agent
     *  being slow to actually die). */
    private fun interruptAndTalk() {
        tts.stop()
        issueCancelAndResync()
        toIdle("")
        maybeStartListening()
    }

    private fun cancelCurrent() {
        // Stop means STOP: queued conversation notes must not start playing the
        // moment the cancel lands (toIdle would otherwise drain them).
        pendingSpeech.clear()
        when (phase) {
            Phase.LISTENING -> {
                stt.discard()
                toIdle("Cancelled")
            }
            // The stop must CONFIRM before input unlocks: a long-running
            // command keeps the turn busy while the agent finishes the
            // work, and accepting a new message then reads the old
            // turn's leftovers out as the answer.
            Phase.THINKING, Phase.STREAMING -> {
                tts.stop()
                confirmStopThread()   // toIdles itself once the stop confirms
            }
            Phase.IDLE -> if (showingAgentBusy) {
                // Agent mid-task in ANOTHER thread: only an agent-level
                // cancel can stop it — and it too must confirm.
                io.execute { stopAgentAndConfirm() }
            } else toIdle("Cancelled")
            else -> {}
        }
    }

    /**
     * Hub-side cancel + baseline resync, fire-and-forget (interrupt path:
     * the user is queuing a new message whose pre-poll copes with a still-
     * busy agent). Anything the cancelled turn still STORES is swallowed
     * (the poll baseline moves past it) so its ghost can't be picked up by
     * conversationWatch and spoken as a "note" later.
     */
    private fun issueCancelAndResync() {
        io.execute {
            api.cancel(threadId)
            val deadline = System.currentTimeMillis() + 15_000
            while (System.currentTimeMillis() < deadline) {
                val act = runCatching { api.activity(threadId) }.getOrNull()
                    ?: break
                if (!act.busy) break
                Thread.sleep(500)
            }
            runCatching { api.latestMessageId(threadId) }.getOrNull()
                ?.let { if (it.isNotEmpty()) lastMessageId = it }
        }
    }

    /**
     * Thread-level stop that CONFIRMS. Polls the thread's activity
     * (bounded) until the turn actually dies before standing down. On
     * timeout the stop stays pending: [stopping] locks input, and
     * pollTick — which skips a cancelling turn's partial — toIdles on
     * the first not-busy tick, whenever the command finally returns.
     */
    private fun confirmStopThread() {
        io.execute {
          try {
            api.cancel(threadId)
            val deadline = System.currentTimeMillis() + STOP_CONFIRM_MS
            var free = false
            while (System.currentTimeMillis() < deadline) {
                Thread.sleep(500)
                val act = runCatching { api.activity(threadId) }.getOrNull()
                    ?: break
                if (!act.busy) { free = true; break }
            }
            if (free) runCatching { api.latestMessageId(threadId) }.getOrNull()
                ?.let { if (it.isNotEmpty()) lastMessageId = it }
            ui.post {
                if (free) {
                    toIdle("Cancelled")
                } else if (phase == Phase.THINKING || phase == Phase.STREAMING) {
                    stopping = true
                    talk.text = "\u00b7\u00b7\u00b7"
                    talk.isEnabled = false
                    status.text = "Still busy — the current command " +
                                  "must finish first\u2026"
                }
            }
          } catch (e: Exception) {
            // Cancel call itself failed — stand back down rather than
            // wedging the UI with input locked.
            Log.w(TAG, "confirmStopThread failed: ${e.message}")
            ui.post { toIdle("Stop failed — try again") }
          }
        }
    }

    /**
     * Agent-level stop that CONFIRMS (the busy turn may live in another
     * thread, where a thread cancel is a no-op). Polls the roster
     * (bounded) for the agent to go truly idle; on timeout [stopping]
     * locks input and the idle watch stands the UI down when the agent
     * actually finishes.
     */
    private fun stopAgentAndConfirm() {
      try {
        api.cancelAgent(agentId)
        val deadline = System.currentTimeMillis() + STOP_CONFIRM_MS
        var free = false
        while (System.currentTimeMillis() < deadline) {
            Thread.sleep(500)
            free = runCatching {
                api.listAgents().firstOrNull { it.id == agentId }?.busy != true
            }.getOrDefault(false)
            if (free) break
        }
        ui.post {
            if (free) {
                showingAgentBusy = false
                toIdle("Stopped")
            } else if (phase == Phase.IDLE) {
                stopping = true
                talk.isEnabled = false
                status.text = "Still busy — the current command " +
                              "must finish first\u2026"
            }
        }
      } catch (e: Exception) {
        Log.w(TAG, "stopAgentAndConfirm failed: ${e.message}")
        ui.post { toIdle("Stop failed — try again") }
      }
    }

    // -- Sphere level while speaking ------------------------------------------

    private fun startSpeakAnimator() {
        stopSpeakAnimator()
        val start = System.nanoTime()
        val r = object : Runnable {
            override fun run() {
                if (phase != Phase.STREAMING) return
                val t = (System.nanoTime() - start) / 1_000_000_000f
                sphere.setLevel(tts.level(t))
                ui.postDelayed(this, 50)
            }
        }
        speakAnimator = r
        ui.post(r)
    }

    private fun stopSpeakAnimator() {
        speakAnimator?.let { ui.removeCallbacks(it) }
        speakAnimator = null
    }

    // -- Permission -----------------------------------------------------------

    override fun onRequestPermissionsResult(
        requestCode: Int, permissions: Array<out String>, grantResults: IntArray
    ) {
        super.onRequestPermissionsResult(requestCode, permissions, grantResults)
        if (requestCode == REQ_AUDIO) {
            if (grantResults.firstOrNull() == PackageManager.PERMISSION_GRANTED) {
                maybeStartListening()
            } else {
                status.text = "Microphone permission is required"
            }
        }
    }

    // -- Lifecycle --------------------------------------------------------------

    override fun onResume() {
        super.onResume()
        sphere.onResume()
        // Re-arm the idle watch (removeCallbacks first — onResume also
        // fires at creation, before openThread's own first post).
        ui.removeCallbacks(conversationWatch)
        ui.postDelayed(conversationWatch, IDLE_POLL_MS)
        backgrounded = false
        // Speak anything captured while away: unheard turn tails (noted
        // at turn end — toIdle wipes the speech cursor) and queued conversation
        // notes. A turn still live resumes via its next poll tick.
        speakPending()
    }

    override fun onPause() {
        sphere.onPause()
        // Stop the idle watch entirely: no on-device audio from queued
        // announcements or conversation narration while backgrounded.
        ui.removeCallbacks(conversationWatch)
        backgrounded = true
        // 2026-10-16 (lee): backgrounding must NEVER cancel the agent's
        // turn — work continues server-side and the reply (with any
        // attachments) arrives whether the app is open or not. The old
        // on-device-audio guard called cancelCurrent() on LISTENING /
        // STREAMING / THINKING, which POSTed /cancel to the hub and
        // KILLED long jobs (renders, builds) the moment the screen went
        // off. Now: mute locally only. An open mic is discarded (never
        // record from an on-device engine) — that path is local, no hub call — and
        // the speech drain freezes until onResume.
        if (phase == Phase.LISTENING) {
            stt.discard()
            toIdle("")
        }
        tts.stop()
        super.onPause()
    }

    override fun onDestroy() {
        stopSpeakAnimator()
        ui.removeCallbacksAndMessages(null)
        // runCatching: a destroy-time engine bug must NEVER crash the app
        // (2026-10-14: PcmPlayer.destroy NPE → "app keeps stopping" dialog
        // + whole task wiped on a simple BACK from the voice screen).
        runCatching { stt.destroy() }
        runCatching { tts.destroy() }
        io.shutdownNow()
        super.onDestroy()
    }
}
