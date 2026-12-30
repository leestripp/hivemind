package com.hivemind.voice

import android.content.Context
import android.graphics.Matrix
import android.graphics.SurfaceTexture
import android.media.MediaPlayer
import android.view.GestureDetector
import android.view.MotionEvent
import android.view.Surface
import android.view.TextureView
import android.view.ViewGroup
import android.widget.FrameLayout
import android.widget.MediaController

/**
 * TextureView-backed fullscreen video player (2026-10-14). VideoView's
 * SurfaceView punches its own layer through the window: it ghosted frame
 * counters at the screen's top-left after close, mispositioned vs its
 * view bounds, and measured MATCH_PARENT as content-height. TextureView
 * renders in the normal view hierarchy — none of those bugs exist here.
 * Fit-center letterboxing is done with a texture transform matrix.
 */
class TexturePlayer(ctx: Context) : FrameLayout(ctx),
    TextureView.SurfaceTextureListener, MediaController.MediaPlayerControl {

    private val tv = TextureView(ctx)
    private var mp: MediaPlayer? = null
    private var source: VideoSource? = null
    private var prepared = false
    private val loading = android.widget.ProgressBar(ctx)
    var onFailure: (() -> Unit)? = null
    internal val streamSize get() = source?.size ?: 0L
    internal val bytesReceived get() = source?.received ?: 0L
    /** Video's own dimensions, captured onPrepared. fit() needs them to
     *  re-letterbox after rotation: activities declare configChanges, so
     *  a rotate resizes this view in place and the transform matrix
     *  computed for the OLD width/height is stale (lee 2026-10-20:
     *  landscape squashed the video to a thin line pinned at the bottom —
     *  the matrix kept the portrait scale AND the portrait center pivot). */
    private var videoW = 0
    private var videoH = 0
    var onDone: (() -> Unit)? = null
    // NOTE: no BACK handling here — VoiceActivity.onBackPressed owns it
    // (closeMedia). A view-level dispatchKeyEvent override double-fired
    // with the activity dispatcher: one BACK closed the player AND exited
    // chat mode (2026-10-14).

    init {
        addView(tv, LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT,
            ViewGroup.LayoutParams.MATCH_PARENT))
        addView(loading, LayoutParams(-2, -2, android.view.Gravity.CENTER))
        tv.surfaceTextureListener = this
    }

    // A back swipe should never open the controller and consume Back.
    private val taps = GestureDetector(ctx, object : GestureDetector.SimpleOnGestureListener() {
        override fun onDown(e: MotionEvent) = true
        override fun onSingleTapUp(e: MotionEvent) = performClick()
    })

    override fun onTouchEvent(event: MotionEvent) = taps.onTouchEvent(event)
    override fun performClick() = super.performClick()

    internal fun play(video: VideoSource) {
        release()
        source = video
        loading.visibility = VISIBLE
        Thread {
            val ok = runCatching { video.prepare() }.isSuccess
            post {
                if (source !== video) return@post
                if (!ok) onFailure?.invoke()
                else if (tv.isAvailable) startPlayer()
            }
        }.start()
    }

    private fun startPlayer() {
        val video = source ?: return
        if (video.size <= 0 || mp != null) return
        try {
            val player = MediaPlayer()
            mp = player
            player.setDataSource(video)
            val surface = Surface(tv.surfaceTexture)
            try { player.setSurface(surface) } finally { surface.release() }
            player.setOnPreparedListener { m ->
                if (m !== mp) return@setOnPreparedListener
                prepared = true
                videoW = m.videoWidth
                videoH = m.videoHeight
                fit(videoW, videoH)
                m.start()
            }
            player.setOnInfoListener { _, what, _ ->
                when (what) {
                    MediaPlayer.MEDIA_INFO_BUFFERING_START -> loading.visibility = VISIBLE
                    MediaPlayer.MEDIA_INFO_BUFFERING_END,
                    MediaPlayer.MEDIA_INFO_VIDEO_RENDERING_START -> loading.visibility = GONE
                }
                false
            }
            player.setOnSeekCompleteListener { loading.visibility = GONE }
            player.setOnCompletionListener { if (mp === it) onDone?.invoke() }
            player.setOnErrorListener { m, _, _ ->
                if (mp === m) onFailure?.invoke()
                true
            }
            player.prepareAsync()
        } catch (_: Exception) { onFailure?.invoke() }
    }

    /** Letterbox the video centered in the view (fit-center). */
    private fun fit(iw: Int, ih: Int) {
        if (iw <= 0 || ih <= 0 || width == 0 || height == 0) return
        val fitScale = minOf(width.toFloat() / iw, height.toFloat() / ih)
        val sx = iw * fitScale / width
        val sy = ih * fitScale / height
        val m = Matrix()
        m.setScale(sx, sy, width / 2f, height / 2f)
        tv.setTransform(m)
    }

    fun release() {
        prepared = false
        val old = mp
        mp = null
        source?.close()
        source = null
        old?.release()
    }

    override fun onSurfaceTextureAvailable(st: SurfaceTexture, w: Int, h: Int) {
        val player = mp
        if (player == null) startPlayer()
        else {
            val surface = Surface(st)
            try { player.setSurface(surface) } finally { surface.release() }
        }
    }
    override fun onSurfaceTextureSizeChanged(st: SurfaceTexture, w: Int, h: Int) {
        fit(videoW, videoH)
    }

    override fun onSizeChanged(w: Int, h: Int, oldw: Int, oldh: Int) {
        super.onSizeChanged(w, h, oldw, oldh)
        fit(videoW, videoH)
    }
    override fun onSurfaceTextureDestroyed(st: SurfaceTexture): Boolean {
        mp?.setSurface(null)
        return true
    }
    override fun onDetachedFromWindow() {
        release()
        super.onDetachedFromWindow()
    }
    override fun onSurfaceTextureUpdated(st: SurfaceTexture) {
        if (prepared) loading.visibility = GONE
    }

    // MediaController.MediaPlayerControl
    override fun start() { if (prepared) mp?.start() }
    override fun pause() { if (prepared) mp?.pause() }
    override fun getDuration() = if (prepared) mp?.duration ?: 0 else 0
    override fun getCurrentPosition() = if (prepared) mp?.currentPosition ?: 0 else 0
    override fun seekTo(pos: Int) {
        if (!prepared) return
        loading.visibility = VISIBLE
        mp?.seekTo(pos.toLong(), MediaPlayer.SEEK_CLOSEST_SYNC)
    }
    override fun isPlaying() = prepared && mp?.isPlaying == true
    override fun getBufferPercentage() = 0
    override fun canPause() = true
    override fun canSeekBackward() = true
    override fun canSeekForward() = true
    override fun getAudioSessionId() = mp?.audioSessionId ?: 0
}
