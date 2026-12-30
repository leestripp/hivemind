package com.hivemind.voice

import android.content.Context
import android.os.Handler
import android.os.Looper
import android.util.Log
import java.util.concurrent.Executors

/** Offline audio.cpp playback. Initialization and synthesis share a FIFO so
 *  even the first sentence after a cold start uses the bundled model.
 *  Queue accounting and player lifecycle stay on the main thread. */
class TtsEngine(
    context: Context,
    private val onQueueEmpty: () -> Unit,
    private val onError: (String) -> Unit,
    private val onReady: () -> Unit = {},
) {
    private val ui = Handler(Looper.getMainLooper())
    private val synth = Executors.newSingleThreadExecutor { Thread(it, "hive-tts-synth") }
    private var player: PcmPlayer? = null
    private var voice = KokoroTts.DEFAULT_VOICE
    private var held = false
    private var destroyed = false
    private var failed = false
    @Volatile private var generation = 0
    @Volatile private var rms = 0f
    var outstanding = 0
        private set

    init {
        val app = context.applicationContext
        synth.execute {
            val output = if (!KokoroTts.init(app)) null else try {
                PcmPlayer(app, KokoroTts.sampleRate, onLevel = { rms = it })
            } catch (e: Exception) {
                Log.e(TAG, "Kokoro playback unavailable", e)
                null
            }
            ui.post {
                if (destroyed) {
                    output?.destroy()
                } else if (output == null) {
                    failed = true
                    onError("Could not start offline Kokoro speech. Check the bundled model and audio output.")
                } else {
                    player = output
                    if (held) output.pause()
                    onReady()
                }
            }
        }
    }

    fun applyVoice(name: String?) {
        voice = KokoroTts.resolveVoice(name)
    }

    fun speakQueued(text: String) {
        if (destroyed || failed || text.isBlank()) return
        val epoch = generation
        val selected = voice
        outstanding++
        synth.execute {
            if (generation != epoch) return@execute
            val pcm = KokoroTts.synthesize(text, selected)
            ui.post {
                if (generation != epoch) return@post
                val output = player
                if (pcm == null || pcm.isEmpty() || output == null) {
                    finished(epoch, false)
                    return@post
                }
                Log.d(TAG, "Kokoro voice=$selected frames=${pcm.size}")
                val accepted = output.enqueue(pcm) { played ->
                    ui.post { finished(epoch, played) }
                }
                if (!accepted) finished(epoch, false)
            }
        }
    }

    private fun finished(epoch: Int, played: Boolean) {
        if (generation != epoch) return
        outstanding--
        if (!played && !failed) onError("Kokoro could not play this sentence. The message is in Chat.")
        Log.d(TAG, "Kokoro played=$played remaining=$outstanding")
        if (outstanding == 0) onQueueEmpty()
    }

    fun setHeld(value: Boolean) {
        held = value
        if (held) player?.pause() else player?.resume()
    }

    fun level() = if (held) 0f else rms

    fun stop() {
        generation++
        outstanding = 0
        player?.stop()
        if (held) player?.pause()
    }

    fun destroy() {
        destroyed = true
        stop()
        synth.shutdown()
        player?.destroy()
        player = null
    }

    private companion object {
        const val TAG = "HiveTts"
    }
}
