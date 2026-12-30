package com.hivemind.voice

import android.content.Context
import java.util.concurrent.LinkedBlockingQueue
import java.util.concurrent.TimeUnit

/** Silent, real AudioTrack exercise. Held and flushed generations must
 * never complete early or get counted against later playback. */
internal fun checkPlayback(context: Context): String {
    val done = LinkedBlockingQueue<Int>()
    val player = PcmPlayer(context, 24000) {}
    fun queue(id: Int, frames: Int = 9600) {
        check(player.enqueue(FloatArray(frames)) { ok -> done.add(if (ok) id else -id) })
    }
    try {
        player.pause()
        queue(1)
        queue(2)
        check(done.poll(550, TimeUnit.MILLISECONDS) == null)
        player.resume()
        Thread.sleep(150)
        player.pause()
        check(done.poll(550, TimeUnit.MILLISECONDS) == null)
        player.resume()
        check(done.poll(3, TimeUnit.SECONDS) == 1)
        check(done.poll(3, TimeUnit.SECONDS) == 2)
        queue(3, 48000)
        Thread.sleep(150)
        player.stop()
        queue(4)
        check(done.poll(3, TimeUnit.SECONDS) == 4)
        check(done.isEmpty())
        return "Passed hold, mid-utterance pause, ordered completion, flush and restart"
    } finally {
        player.destroy()
    }
}
