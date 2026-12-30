package com.hivemind.voice

import android.content.Context
import android.opengl.GLSurfaceView
import android.util.AttributeSet
import javax.microedition.khronos.egl.EGLConfig
import javax.microedition.khronos.opengles.GL10
import android.view.Choreographer

/** Mode numbers match VoiceHalo.h and the GTK voice page. */
enum class SphereState(val fps: Int) {
    IDLE(20), LISTENING(60), THINKING(30), SPEAKING(60), PROCESSING(30)
}

class SphereView @JvmOverloads constructor(
    context: Context, attrs: AttributeSet? = null
) : GLSurfaceView(context, attrs) {

    private val renderer = SphereRenderer()

    init {
        setEGLContextClientVersion(2)
        preserveEGLContextOnPause = true
        setRenderer(renderer)
        renderMode = RENDERMODE_WHEN_DIRTY
    }

    var playbackLevel: (() -> Float)? = null
    private var running = false
    private var visibleToUser = false
    private var nextFrame = 0L
    private var lastMode: SphereState? = null
    private val clock = Choreographer.getInstance()
    private val frame = object : Choreographer.FrameCallback {
        override fun doFrame(now: Long) {
            if (!running || !visibleToUser) return
            val mode = renderer.state
            if (lastMode != mode || now + 500_000L >= nextFrame) {
                val period = 1_000_000_000L / mode.fps
                if (lastMode != mode || now - nextFrame >= period) nextFrame = now
                nextFrame += period
                lastMode = mode
                if (mode == SphereState.SPEAKING)
                    renderer.level = playbackLevel?.invoke() ?: 0f
                requestRender()
            }
            clock.postFrameCallback(this)
        }
    }

    private fun updateFrames() {
        clock.removeFrameCallback(frame)
        nextFrame = 0
        if (running && visibleToUser) clock.postFrameCallback(frame)
    }

    override fun onVisibilityAggregated(isVisible: Boolean) {
        super.onVisibilityAggregated(isVisible)
        visibleToUser = isVisible
        updateFrames()
    }

    override fun onResume() {
        super.onResume()
        running = true
        updateFrames()
    }

    override fun onPause() {
        running = false
        updateFrames()
        // Do not delete GL objects here. EGL can preserve the context across sleep.
        super.onPause()
    }

    fun setLevel(level: Float) { renderer.level = level }
    fun setSphereState(state: SphereState) { renderer.state = state }

    private class SphereRenderer : Renderer {
        @Volatile var level = 0f
        @Volatile var state = SphereState.IDLE
        private var lastNanos = 0L

        override fun onSurfaceCreated(gl: GL10?, config: EGLConfig?) {
            SphereNative.nativeInit()
            lastNanos = System.nanoTime()
        }

        override fun onSurfaceChanged(gl: GL10?, width: Int, height: Int) {
            SphereNative.nativeResize(width, height)
        }

        override fun onDrawFrame(gl: GL10?) {
            val now = System.nanoTime()
            SphereNative.nativeRender((now - lastNanos) / 1_000_000_000f, level, state.ordinal)
            lastNanos = now
        }
    }
}
