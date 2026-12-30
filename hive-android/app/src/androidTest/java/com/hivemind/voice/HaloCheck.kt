package com.hivemind.voice

import android.app.Instrumentation
import android.content.Intent
import android.graphics.Bitmap
import android.os.Handler
import android.os.Looper
import android.os.SystemClock
import android.view.PixelCopy
import java.util.concurrent.CountDownLatch
import java.util.concurrent.TimeUnit
import kotlin.math.hypot

/** Opt-in real DM test. Opens the supplied agent as read. Injects local
 * speech only, never sends a prompt. Samples only the GL surface. */
internal fun Instrumentation.checkHalo(agent: String): String {
    val screen = startActivitySync(Intent(targetContext, VoiceActivity::class.java)
        .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
        .putExtra(VoiceActivity.EXTRA_AGENT_ID, agent)
        .putExtra(VoiceActivity.EXTRA_AGENT_NAME, "Hive")) as VoiceActivity
    val sphere = screen.findViewById<SphereView>(R.id.sphereView)
    val phase = VoiceActivity::class.java.getDeclaredField("phase").apply { isAccessible = true }
    val audio = VoiceActivity::class.java.getDeclaredField("tts").apply { isAccessible = true }
        .get(screen) as TtsEngine
    val notice = VoiceActivity::class.java.getDeclaredMethod("speakNotice", String::class.java)
        .apply { isAccessible = true }
    val ui = Handler(Looper.getMainLooper())
    val edge = 240
    val bmp = Bitmap.createBitmap(edge, edge, Bitmap.Config.ARGB_8888)
    val pixels = IntArray(edge * edge)
    waitForIdleSync()
    check(sphere.width > 0)
    val radii = FloatArray(pixels.size) { i ->
        hypot((i % edge) - edge * .5f, (i / edge - edge * .5f) * sphere.height / sphere.width)
    }
    val levels = mutableListOf<Float>()
    val ring = mutableListOf<Double>()
    try {
        val until = SystemClock.elapsedRealtime() + 12000
        var state = "SETUP"
        while (state == "SETUP" && SystemClock.elapsedRealtime() < until) {
            Thread.sleep(100)
            runOnMainSync { state = phase.get(screen).toString() }
        }
        check(state == "IDLE" && sphere.width > 0)
        runOnMainSync { notice.invoke(screen, "Testing the voice animation. One, two, three.") }
        val start = SystemClock.elapsedRealtime()
        while (SystemClock.elapsedRealtime() - start < 50000) {
            var level = 0f
            runOnMainSync {
                state = phase.get(screen).toString()
                level = audio.level()
            }
            if (state == "IDLE") break
            if (level > .001f || levels.isNotEmpty()) {
                val copy = CountDownLatch(1)
                PixelCopy.request(sphere, bmp, { if (it == PixelCopy.SUCCESS) copy.countDown() }, ui)
                check(copy.await(1, TimeUnit.SECONDS))
                bmp.getPixels(pixels, 0, edge, 0, 0, edge, edge)
                // Innermost white stroke, excluding cyan outer particles.
                var sum = 0.0
                var count = 0
                for (i in pixels.indices) {
                    if (radii[i] in 29f..74f && (pixels[i] ushr 16 and 255) > 170 &&
                        (pixels[i] ushr 8 and 255) > 195 && (pixels[i] and 255) > 160) {
                        sum += radii[i]
                        count++
                    }
                }
                if (count > 20) ring.add(sum / count)
                levels.add(level)
            }
            Thread.sleep(23)
        }
        val range = (ring.maxOrNull() ?: 0.0) - (ring.minOrNull() ?: 0.0)
        val report = "state=$state frames=${ring.size} peak=${levels.maxOrNull()} ringSpan=$range/120"
        check(state == "IDLE" && ring.size > 12 && levels.any { it > .65f } && range > 10) { report }
        return report
    } finally {
        runOnMainSync { screen.finish() }
    }
}
