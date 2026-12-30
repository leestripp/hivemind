package com.hivemind.voice

import android.content.BroadcastReceiver
import android.content.Context
import android.content.Intent
import android.content.IntentFilter
import android.media.AudioAttributes
import android.media.AudioFormat
import android.media.AudioManager
import android.media.AudioTrack
import android.os.Build
import android.util.Log
import java.util.concurrent.ArrayBlockingQueue
import kotlin.math.sqrt

/**
 * Queued float-PCM player for KokoroTts output (AudioTrack, 24 kHz
 * mono float). One writer thread drains the queue; [pause] is a TRUE
 * hold that keeps the playback position during push-to-talk.
 */
class PcmPlayer(
    context: Context,
    private val sampleRate: Int,
    private val onLevel: (Float) -> Unit,
) {
    private data class Item(val pcm: FloatArray, val generation: Int, val done: (Boolean) -> Unit)
    /** ArrayBlockingQueue rejects NULL elements (offer → NPE — the
     *  2026-10-14 destroy crash): poison is an explicit sentinel Item. */
    private val poison = Item(FloatArray(0), -1) {}
    private val queue = ArrayBlockingQueue<Item>(64)
    /** Bumped by [stop]: the chunk mid-write when a stop lands must
     *  abort (else audio continues past the interrupt and its
     *  completion decrements an already-zeroed count). */
    private val writeGen = java.util.concurrent.atomic.AtomicInteger(0)
    @Volatile private var running = true
    @Volatile var paused = false
        private set
    @Volatile var playing = false
        private set

    private val track: AudioTrack
    private val appContext = context.applicationContext
    private val audioManager = appContext.getSystemService(AudioManager::class.java)
    private var volumeReceiverRegistered = false
    private val volumeReceiver = object : BroadcastReceiver() {
        override fun onReceive(context: Context?, intent: Intent?) {
            val stream = intent?.getIntExtra(EXTRA_VOLUME_STREAM_TYPE, -1) ?: -1
            // MUSIC is included because ASSISTANT is aliased to it on some
            // devices; the gain is always read from the assistant stream.
            if (stream == STREAM_ASSISTANT || stream == AudioManager.STREAM_MUSIC)
                applyPlaybackVolume("key")
        }
    }

    private val writer = Thread({ pump() }, "hive-pcm")

    init {
        val minBuf = AudioTrack.getMinBufferSize(
            sampleRate, AudioFormat.CHANNEL_OUT_MONO, AudioFormat.ENCODING_PCM_FLOAT)
        track = AudioTrack(
            AudioAttributes.Builder()
                .setUsage(AudioAttributes.USAGE_ASSISTANT)
                .setContentType(AudioAttributes.CONTENT_TYPE_SPEECH).build(),
            AudioFormat.Builder()
                .setSampleRate(sampleRate)
                .setEncoding(AudioFormat.ENCODING_PCM_FLOAT)
                .setChannelMask(AudioFormat.CHANNEL_OUT_MONO).build(),
            maxOf(minBuf, sampleRate),   // 250 ms of mono float PCM
            AudioTrack.MODE_STREAM,
            AudioManager.AUDIO_SESSION_ID_GENERATE)
        track.play()
        applyPlaybackVolume("initial")
        val filter = IntentFilter(VOLUME_CHANGED_ACTION)
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU)
            appContext.registerReceiver(volumeReceiver, filter, Context.RECEIVER_NOT_EXPORTED)
        else
            @Suppress("DEPRECATION") appContext.registerReceiver(volumeReceiver, filter)
        volumeReceiverRegistered = true
        writer.start()
    }

    /** Extra low-volume headroom, separate from Android's device attenuation.
     *  Square-root curve: gentle through the middle, full gain at maximum,
     *  and no unexpected +12 dB voice boost at the bottom of the rocker. */
    private fun applyPlaybackVolume(reason: String) {
        try {
            val index = audioManager.getStreamVolume(STREAM_ASSISTANT)
            val max = audioManager.getStreamMaxVolume(STREAM_ASSISTANT)
            val gain = playbackGainForVolume(index, max)
            val result = track.setVolume(gain)
            if (result != AudioTrack.SUCCESS) Log.w(TAG, "setVolume returned $result")
            Log.d(TAG, "volume $reason: assistant=$index/$max gain=%.3f".format(gain))
        } catch (e: RuntimeException) {
            Log.w(TAG, "could not apply assistant volume", e)
        }
    }

    fun enqueue(pcm: FloatArray, done: (Boolean) -> Unit): Boolean =
        running && queue.offer(Item(pcm, writeGen.get(), done))

    /** Hold/resume — position kept, nothing lost. */
    fun pause()  { if (!paused) { paused = true; onLevel(0f); runCatching { track.pause() } } }
    fun resume() { if (paused)  { paused = false; runCatching { track.play() } } }

    /** Drop everything queued + playing (user interrupt). */
    @Synchronized fun stop() {
        writeGen.incrementAndGet()   // abort the mid-write chunk
        queue.clear()
        paused = false               // unpause FIRST or the writer waits
        runCatching {
            track.pause()
            track.flush()
            track.play()
        }
        playing = false
        onLevel(0f)
    }

    fun destroy() {
        running = false
        if (volumeReceiverRegistered) {
            runCatching { appContext.unregisterReceiver(volumeReceiver) }
            volumeReceiverRegistered = false
        }
        queue.clear()
        queue.offer(poison)        // unblock the writer; it breaks on it
        runCatching { writer.join(2_000) }
        runCatching { track.stop(); track.release() }
    }

    /** Keep the sink fed without blocking the meter. Only the playback head
     *  determines the visible syllable and when an utterance is finished.
     *  Track positions use wrapping frame counts, reset to zero on flush. */
    private fun pump() {
        val pending = ArrayDeque<Item>()
        var start = 0
        var gen = writeGen.get()
        var writing: Item? = null
        var offset = 0
        var lastHead = 0
        var stalled = 0
        while (running) {
            if (gen != writeGen.get()) {
                pending.clear()
                writing = null
                start = 0
                gen = writeGen.get()
                stalled = 0
            }
            if (writing == null) {
                val next = if (pending.isEmpty()) queue.take() else queue.poll()
                if (next === poison) break
                if (next != null && next.generation == writeGen.get()) {
                    if (gen != next.generation) {
                        pending.clear()
                        start = 0
                        gen = next.generation
                    }
                    pending.addLast(next)
                    writing = next
                    offset = 0
                    stalled = 0
                }
            }
            if (pending.isEmpty()) continue
            if (paused) { Thread.sleep(16); continue }

            val item = writing
            if (item != null) {
                // Serialize with stop/flush so an interrupted write cannot
                // insert stale PCM into the next generation.
                val n = synchronized(this) {
                    if (gen != writeGen.get()) 0 else track.write(
                        item.pcm, offset, item.pcm.size - offset, AudioTrack.WRITE_NON_BLOCKING)
                }
                if (n < 0) {
                    Log.w(TAG, "AudioTrack write failed ($n)")
                    stalled = 500
                } else {
                    offset += n
                    if (offset == item.pcm.size) writing = null
                }
            }
            val head = track.playbackHeadPosition
            if (gen != writeGen.get()) continue
            if (head == lastHead) stalled++ else if (stalled < 500) stalled = 0
            lastHead = head
            if (stalled >= 500) {
                Log.w(TAG, "AudioTrack did not drain")
                synchronized(this) {
                    if (gen == writeGen.get()) {
                        track.pause()
                        track.flush()
                        track.play()
                        pending.forEach { it.done(false) }
                        pending.clear()
                        writing = null
                        start = 0
                        stalled = 0
                    }
                }
            }
            while (pending.isNotEmpty() && head - start >= pending.first().pcm.size) {
                val played = pending.removeFirst()
                start += played.pcm.size
                played.done(true)
            }
            playing = pending.isNotEmpty()
            val current = pending.firstOrNull()
            onLevel(if (current == null || paused || gen != writeGen.get()) 0f
                else speechLevel(current.pcm, head - start, sampleRate))
            if (playing) Thread.sleep(12)
        }
    }

    companion object {
        private const val TAG = "PcmPlayer"
        // AudioManager.STREAM_ASSISTANT is @SystemApi; stable since API 26,
        // which is also this app's minSdk. Using the public int API is enough.
        private const val STREAM_ASSISTANT = 11
        private const val VOLUME_CHANGED_ACTION = "android.media.VOLUME_CHANGED_ACTION"
        private const val EXTRA_VOLUME_STREAM_TYPE = "android.media.EXTRA_VOLUME_STREAM_TYPE"
    }
}

internal fun playbackGainForVolume(index: Int, maxIndex: Int): Float {
    if (index <= 0 || maxIndex <= 0) return 0f
    return sqrt(index.toFloat() / maxIndex).coerceIn(0f, 1f)
}

/** A 20 ms speech window, calibrated to Kokoro's normalized 0.09 RMS. */
internal fun speechLevel(pcm: FloatArray, frame: Int, sampleRate: Int): Float {
    if (frame !in pcm.indices) return 0f
    val end = minOf(pcm.size, frame + maxOf(1, sampleRate / 50))
    var energy = 0.0
    for (i in frame until end) energy += pcm[i] * pcm[i]
    val rms = sqrt(energy / (end - frame)).toFloat()
    return ((rms - 0.004f) * 6.8f).coerceIn(0f, 1f)
}
