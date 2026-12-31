package com.hivemind.voice

import android.app.Activity
import android.app.Instrumentation
import android.os.Bundle
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit

/** Opt-in device checks. The default plays two fixed phrases offline.
 * The haloAgent option opens a real DM. See hive-android/README.md. */
class KokoroSmokeTest : Instrumentation() {
    private var cancelShare = false
    private var sharePath: String? = null
    private var videoPath: String? = null
    private var videoWorker: String? = null
    private var silentPlayback = false
    private var thread: String? = null
    private var usageOnly = false
    private var narrationAgent: String? = null
    private var haloAgent: String? = null

    override fun onCreate(arguments: Bundle?) {
        cancelShare = arguments?.getString("cancelShare") == "true"
        sharePath = arguments?.getString("sharePath")
        videoPath = arguments?.getString("videoPath")
        videoWorker = arguments?.getString("videoWorker")
        thread = arguments?.getString("imageThread")
        narrationAgent = arguments?.getString("narrationAgent")
        haloAgent = arguments?.getString("haloAgent")
        silentPlayback = arguments?.getString("check") == "playback"
        usageOnly = arguments?.getString("check") == "usage"
        super.onCreate(arguments)
        start()
    }

    override fun onStart() {
        if (narrationAgent != null || sharePath != null || videoPath != null || usageOnly || silentPlayback || haloAgent != null || thread != null) {
            var outcome = Result.failure<String>(IllegalStateException())
            val agent = haloAgent
            if (sharePath != null) outcome = runCatching {
                checkVideo(requireNotNull(sharePath), requireNotNull(videoWorker), share = true, cancelShare = cancelShare)
            }
            else if (videoPath != null) outcome = runCatching {
                checkVideo(requireNotNull(videoPath), requireNotNull(videoWorker))
            }
            else if (thread != null) outcome = runCatching { checkImageThread(requireNotNull(thread)) }
            else if (silentPlayback) outcome = runCatching { checkPlayback(targetContext) }
            else if (narrationAgent != null) outcome = runCatching { checkNarration(requireNotNull(narrationAgent)) }
            else if (agent != null) outcome = runCatching { checkHalo(agent) }
            else runOnMainSync { outcome = runCatching { checkUsageLayout(targetContext) } }
            finish(if (outcome.isSuccess) Activity.RESULT_OK else Activity.RESULT_CANCELED,
                Bundle().apply { putString("stream", outcome.getOrElse { it.toString() }) })
            return
        }
        val done = CountDownLatch(1)
        var failure: String? = null
        lateinit var engine: TtsEngine
        runOnMainSync {
            engine = TtsEngine(targetContext, onQueueEmpty = { done.countDown() },
                onError = { failure = it; done.countDown() })
            engine.setHeld(true)
            engine.speakQueued("Hive voice check.")
            engine.applyVoice("bm_george")
            engine.speakQueued("Second voice check.")
            engine.applyVoice(null)
        }
        val held = !done.await(500, TimeUnit.MILLISECONDS)
        runOnMainSync { engine.setHeld(false) }
        val drained = done.await(60, TimeUnit.SECONDS)
        // Allow the last AudioTrack buffer to drain before destroying it.
        Thread.sleep(500)
        runOnMainSync { engine.destroy() }
        val ok = held && drained && failure == null
        finish(if (ok) Activity.RESULT_OK else Activity.RESULT_CANCELED, Bundle().apply {
            putString("stream", failure ?: if (ok) "Kokoro playback passed" else "Queue check failed")
        })
    }
}
