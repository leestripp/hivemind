package com.hivemind.voice

import android.app.Instrumentation
import android.content.Intent
import android.os.SystemClock
import android.view.MotionEvent
import android.view.TextureView
import android.view.View
import android.widget.FrameLayout
import android.widget.ListView
import org.json.JSONArray
import org.json.JSONObject

/** Opt-in only. Use a silent 36s test pattern. No real thread or message is changed. */
internal fun Instrumentation.checkVideo(path: String, worker: String, share: Boolean = false, cancelShare: Boolean = false): String {
    val api = ApiClient(Prefs.hubUrl(targetContext), Prefs.apiKey(targetContext))
    val activity = startActivitySync(Intent(targetContext, ThreadsActivity::class.java)
        .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK))
    val name = path.substringAfterLast('/')
    fun saved() = targetContext.cacheDir.resolve("attachments").walk().any { it.isFile && name in it.name }
    val att = JSONObject().put("worker", worker).put("path", path).put("name", name)
    lateinit var panel: ChatPanel
    lateinit var list: ListView
    lateinit var overlay: FrameLayout
    fun await(label: String, ok: () -> Boolean) {
        repeat(250) {
            var ready = false
            runOnMainSync { ready = ok() }
            if (ready) return
            SystemClock.sleep(100)
        }
        error("Timed out waiting for $label")
    }
    try {
        if (!share) check(!saved())
        runOnMainSync {
            activity.setContentView(R.layout.chat_panel)
            activity.findViewById<View>(R.id.chatPanel).visibility = View.VISIBLE
            list = activity.findViewById(R.id.chatList)
            overlay = activity.findViewById(R.id.mediaOverlay)
            panel = ChatPanel(activity, api, "test", "Video check", list)
            // Supply one row without sending anything or starting the history poll.
            if (share) ChatPanel::class.java.getDeclaredField("visible").apply {
                isAccessible = true
                setBoolean(panel, true)
            }
            val field = ChatPanel::class.java.getDeclaredField("messages").apply { isAccessible = true }
            @Suppress("UNCHECKED_CAST")
            (field.get(panel) as MutableList<ApiClient.Message>).add(
                ApiClient.Message("1", "agent", "", "test", attachments = JSONArray().put(att)))
            (list.adapter as android.widget.BaseAdapter).notifyDataSetChanged()
        }
        await("video card") { list.childCount == 1 && list.getChildAt(0).height > 0 }
        if (share) return checkShare(list, name, cancelShare)
        runOnMainSync {
            val row = list.getChildAt(0)
            val now = SystemClock.uptimeMillis()
            for (action in listOf(MotionEvent.ACTION_DOWN, MotionEvent.ACTION_UP)) {
                val ev = MotionEvent.obtain(now, now, action, row.width / 2f, row.y + row.height / 2f, 0)
                list.dispatchTouchEvent(ev)
                ev.recycle()
            }
        }
        lateinit var player: TexturePlayer
        await("player") {
            val p = overlay.getChildAt(0) as? TexturePlayer ?: return@await false
            player = p
            true
        }
        fun frame(ms: Int): Boolean {
            if (!player.isPlaying || player.currentPosition < ms || player.currentPosition > ms + 5000) return false
            val image = (player.getChildAt(0) as TextureView).getBitmap(96, 72) ?: return false
            val colors = (0 until 96).map { image.getPixel(it, 36) }.distinct().size
            image.recycle()
            return colors > 5
        }
        await("decoded frame") { frame(400) }
        var initial = 0L
        var size = 0L
        fun tap(view: View, x: Float = view.width / 2f) {
            val now = SystemClock.uptimeMillis()
            for (action in listOf(MotionEvent.ACTION_DOWN, MotionEvent.ACTION_UP)) {
                val event = MotionEvent.obtain(now, now, action, x, view.height / 2f, 0)
                view.dispatchTouchEvent(event)
                event.recycle()
            }
        }
        runOnMainSync {
            player.pause()
            initial = player.bytesReceived
            size = player.streamSize
            tap(player)
        }
        if (android.os.Build.VERSION.SDK_INT >= 29) {
            lateinit var scrubber: android.widget.SeekBar
            fun seekBar(v: View): android.widget.SeekBar? = when (v) {
                is android.widget.SeekBar -> v
                is android.view.ViewGroup -> (0 until v.childCount).firstNotNullOfOrNull { seekBar(v.getChildAt(it)) }
                else -> null
            }
            await("visible video controls") {
                val slider = android.view.inspector.WindowInspector.getGlobalWindowViews()
                    .firstNotNullOfOrNull { seekBar(it) } ?: return@await false
                scrubber = slider
                slider.isShown && slider.width > 0
            }
            runOnMainSync {
                val width = scrubber.width - scrubber.paddingLeft - scrubber.paddingRight
                tap(scrubber, scrubber.paddingLeft + width * 25000f / player.duration)
            }
        } else {
            runOnMainSync { player.seekTo(25000) }
        }
        runOnMainSync { player.start() }
        check(initial in 1 until size) { "Received $initial/$size at startup" }
        await("seek") { frame(24000) }
        var position = 0
        runOnMainSync {
            position = player.currentPosition
            panel.stop()
        }
        await("release") { overlay.childCount == 0 && !player.isPlaying }
        check(!saved())
        return "Video passed. Startup $initial/$size bytes, seek $position ms, closed, no video cache file."
    } finally {
        runOnMainSync { activity.finish() }
    }
}
