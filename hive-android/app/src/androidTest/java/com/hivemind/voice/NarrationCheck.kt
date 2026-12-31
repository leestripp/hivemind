package com.hivemind.voice

import android.app.Instrumentation
import android.content.Intent
import android.os.Handler
import android.os.SystemClock

/** Exercise the activity's real stream -> stored reply handoff on an idle DM.
 * Inject local ticks only. Hold the audio queue and discard it before playback. */
internal fun Instrumentation.checkNarration(agent: String): String {
    val screen = startActivitySync(Intent(targetContext, VoiceActivity::class.java)
        .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
        .putExtra(VoiceActivity.EXTRA_AGENT_ID, agent)
        .putExtra(VoiceActivity.EXTRA_AGENT_NAME, "Hive")) as VoiceActivity
    val type = VoiceActivity::class.java
    fun field(name: String) = type.getDeclaredField(name).apply { isAccessible = true }.get(screen)
    val start = type.getDeclaredMethod("startIdleNarration").apply { isAccessible = true }
    val tick = type.getDeclaredMethod("handleTick", Boolean::class.javaPrimitiveType,
        String::class.java, String::class.java, Boolean::class.javaPrimitiveType,
        Int::class.javaPrimitiveType, Boolean::class.javaPrimitiveType).apply { isAccessible = true }
    try {
        val until = SystemClock.elapsedRealtime() + 12000
        var state = "SETUP"
        while (state == "SETUP" && SystemClock.elapsedRealtime() < until) {
            Thread.sleep(100)
            runOnMainSync { state = field("phase").toString() }
        }
        check(state == "IDLE") { "Voice must be idle" }
        var result = ""
        runOnMainSync {
            val audio = field("tts") as TtsEngine
            val handler = field("ui") as Handler
            val poll = field("pollTick") as Runnable
            check(field("phase").toString() == "IDLE" && audio.outstanding == 0)
            audio.setHeld(true)
            try {
                start.invoke(screen)
                val gen = field("turnGen") as Int
                val live = "Checking. Ready. "
                tick.invoke(screen, true, "", live, false, gen, true)
                val queued = audio.outstanding
                (field("finalReply") as StringBuilder).append("Ready.")
                tick.invoke(screen, false, "", "", false, gen, true)
                result = "queued live=$queued after final=${audio.outstanding}"
            } finally {
                handler.removeCallbacks(poll)
                audio.stop()
            }
        }
        check(result == "queued live=1 after final=1") { result }
        return result
    } finally {
        runOnMainSync { screen.finish() }
    }
}
