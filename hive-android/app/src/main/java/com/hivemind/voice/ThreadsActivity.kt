package com.hivemind.voice

import android.app.Activity
import android.content.Intent
import android.graphics.Color
import android.graphics.drawable.GradientDrawable
import android.os.Bundle
import android.os.Handler
import android.os.Looper
import android.view.View
import android.view.ViewGroup
import android.widget.*
import java.util.concurrent.Executors

/** All hub conversations, including noncanonical DMs, groups and routines. */
class ThreadsActivity : Activity() {
    private val io = Executors.newSingleThreadExecutor()
    private lateinit var api: ApiClient
    private lateinit var list: ListView
    private lateinit var status: TextView
    private var generation = 0

    override fun onCreate(state: Bundle?) {
        super.onCreate(state)
        setContentView(R.layout.activity_threads)
        api = ApiClient(Prefs.hubUrl(this), Prefs.apiKey(this))
        list = findViewById(R.id.threadList)
        status = findViewById(R.id.statusText)
        findViewById<View>(R.id.chatBackButton).setOnClickListener { finish() }
        findViewById<View>(R.id.refreshThreads).setOnClickListener { load() }
    }

    override fun onResume() {
        super.onResume()
        load()
    }

    private fun load() {
        val ticket = ++generation
        status.text = "Loading threads…"
        io.execute {
            val result = runCatching { api.threads() }
            val agents = runCatching { api.listAgents().associateBy { it.id } }.getOrDefault(emptyMap())
            runOnUiThread {
                if (ticket != generation || isDestroyed || isFinishing) return@runOnUiThread
                result.onFailure { status.text = "Couldn’t load threads. Tap Refresh to retry." }
                result.onSuccess { rows ->
                    val dp = resources.displayMetrics.density
                    val pad = (14 * dp).toInt()
                    val count = rows.size
                    status.text = when (count) {
                        0 -> "No threads yet"
                        1 -> "1 conversation"
                        else -> "$count conversations · Latest first"
                    }
                    val names = rows.map { row ->
                        row.participants.joinToString { agents[it]?.name ?: "Unknown agent" }
                    }
                    val titles = rows.mapIndexed { i, row ->
                        row.title.ifBlank { names[i].ifBlank { "Untitled thread" } }
                    }
                    list.adapter = object : BaseAdapter() {
                        override fun getCount() = rows.size
                        override fun getItem(position: Int) = rows[position]
                        override fun getItemId(position: Int) = position.toLong()
                        override fun getView(position: Int, convert: View?, parent: ViewGroup): View {
                            val row = rows[position]
                            val kind = if (row.kind == "dm") "Direct" else row.kind.replaceFirstChar { it.uppercase() }
                            val detail = listOf(kind, names[position], row.updated.take(16).replace("T", " ") +
                                if (row.updated.isEmpty()) "" else " UTC").filter { it.isNotBlank() }.joinToString(" · ")
                            return LinearLayout(this@ThreadsActivity).apply {
                                orientation = LinearLayout.VERTICAL
                                setPadding(pad, pad, pad, pad)
                                background = GradientDrawable().apply {
                                    cornerRadius = pad.toFloat()
                                    setColor(Color.parseColor("#101820"))
                                }
                                addView(TextView(context).apply {
                                    text = titles[position]
                                    textSize = 18f
                                    setTextColor(getColor(R.color.text))
                                })
                                addView(TextView(context).apply {
                                    text = detail
                                    textSize = 13f
                                    setPadding(0, pad / 2, 0, 0)
                                    setTextColor(Color.parseColor("#ABBCCC"))
                                })
                                if (row.unread > 0) addView(TextView(context).apply {
                                    text = "${row.unread} unread"
                                    setTextColor(getColor(R.color.cyan))
                                })
                            }
                        }
                    }
                    list.setOnItemClickListener { _, _, pos, _ ->
                        val row = rows[pos]
                        startActivity(Intent(this, ThreadChatActivity::class.java)
                            .putExtra("thread", row.id).putExtra("title", titles[pos])
                            .putExtra("names", names[pos])
                            .putExtra("agent", row.participants.singleOrNull()))
                    }
                }
            }
        }
    }

    override fun onDestroy() {
        io.shutdownNow()
        super.onDestroy()
    }
}

/** A selected thread never resolves through the default voice DM. */
class ThreadChatActivity : Activity() {
    private val io = Executors.newSingleThreadExecutor()
    private val ui = Handler(Looper.getMainLooper())
    private lateinit var api: ApiClient
    private lateinit var chat: ChatPanel
    private lateinit var steer: Button
    private lateinit var send: Button
    private lateinit var draft: EditText
    private lateinit var usage: UsageBar
    private val approvals = ApprovalDialog()
    private var task = ""
    private var posting = false
    private var generation = 0
    private val poll = Runnable { updateStatus() }

    override fun onCreate(state: Bundle?) {
        super.onCreate(state)
        setContentView(R.layout.chat_panel)
        val id = requireNotNull(intent.getStringExtra("thread"))
        api = ApiClient(Prefs.hubUrl(this), Prefs.apiKey(this))
        findViewById<View>(R.id.chatPanel).visibility = View.VISIBLE
        findViewById<TextView>(R.id.chatTitle).text = intent.getStringExtra("title")
        findViewById<View>(R.id.threadsButton).setOnClickListener { finish() }
        findViewById<View>(R.id.chatBackButton).apply {
            contentDescription = "Back to threads"
            setOnClickListener { finish() }
        }
        usage = UsageBar(findViewById(R.id.chatUsage))
        chat = ChatPanel(this, api, id, intent.getStringExtra("names").orEmpty(), findViewById(R.id.chatList))
        steer = findViewById(R.id.chatSteer)
        send = findViewById(R.id.chatSend)
        draft = findViewById(R.id.chatDraft)
        send.setOnClickListener { post("") }
        steer.setOnClickListener { if (task.isNotEmpty()) post(task) }
    }

    private fun post(target: String) {
        val text = draft.text.toString()
        if (posting || text.isBlank()) return
        posting = true
        steer.isEnabled = false
        send.isEnabled = false
        io.execute {
            val result = runCatching {
                if (target.isEmpty()) api.postMessage(chat.threadId, text)
                else api.steer(chat.threadId, target, text)
            }
            ui.post {
                if (isDestroyed || isFinishing) return@post
                posting = false
                send.isEnabled = true
                steer.isEnabled = task.isNotEmpty()
                if (result.isSuccess) {
                    if (draft.text.toString() == text) draft.text.clear()
                    chat.refresh()
                } else draft.error = "Message not confirmed. Check this thread and retry."
            }
        }
    }

    private fun updateStatus() {
        val ticket = generation
        val id = intent.getStringExtra("agent")
        io.execute {
            val active = runCatching { api.activity(chat.threadId).steerTask }.getOrDefault("")
            val agent = id?.let { runCatching { api.listAgents().firstOrNull { it.id == id } }.getOrNull() }
            ui.post {
                if (ticket != generation || isDestroyed || isFinishing) return@post
                task = active
                steer.isEnabled = task.isNotEmpty() && !posting
                usage.update(agent)
                approvals.update(this, api, io, agent?.takeIf {
                    it.cliStatus.optJSONObject("approval")?.optString("thread_id") == chat.threadId
                })
                ui.postDelayed(poll, 2500)
            }
        }
    }

    override fun onResume() {
        super.onResume()
        chat.start()
        updateStatus()
    }

    override fun onPause() {
        generation++
        ui.removeCallbacks(poll)
        chat.stop()
        super.onPause()
    }

    override fun onBackPressed() {
        if (!chat.closeMedia()) finish()
    }

    override fun onDestroy() {
        chat.closeMedia()
        io.shutdown()
        super.onDestroy()
    }
}
