package com.hivemind.voice

import android.widget.Button
import android.graphics.BitmapFactory
import android.graphics.Color
import android.graphics.drawable.GradientDrawable
import android.os.Handler
import android.os.Looper
import android.util.Log
import android.view.Gravity
import android.view.MotionEvent
import android.view.View
import android.view.ViewGroup
import android.widget.BaseAdapter
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.ListView
import android.widget.MediaController
import android.widget.TextView
import org.json.JSONObject
import java.io.File
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale

/**
 * Full chat panel behind the bottom-bar chat icon (2026-10-14): whole
 * thread history with the attachments agents share (images inline,
 * videos tap-to-play, other files as name chips) — the hive-client
 * desktop feature, for on-the-go reading. Attachment contract mirrors
 * HiveWindow: {name, caption, path:"/workspace/<rel>", worker}, bytes
 * via /api/files/video for playback or /api/files/download for saved files.
 */
class ChatPanel(
    private val activity: android.app.Activity,
    private val api: ApiClient,
    val threadId: String,
    private val agentName: String,
    private val list: ListView,
) {
    private val ui = Handler(Looper.getMainLooper())
    private val sharing = MediaShare(activity)
    private val messages = mutableListOf<ApiClient.Message>()
    private val adapter = ChatAdapter()
    private val notice = activity.findViewById<TextView>(R.id.chatNotice)
    private var visible = false
    private var refreshing = false
    private var queued = false
    private var hasOlder = false
    private val poll = Runnable { refresh() }
    private val downloads = mutableMapOf<File, MutableList<(Result<File>) -> Unit>>()

    init {
        list.adapter = adapter
        // Row-level tap is the contract (ListView child-click delivery is
        // unreliable — observed dead chips 2026-10-14): tapping a message
        // opens its first attachment fullscreen (image viewer / video
        // player). Chips stay visual affordances, not click targets.
        // Row-level tap is the contract (ListView child-click delivery is
        // unreliable — observed dead chips 2026-10-14). The row records the
        // tap's y so a multi-attachment message opens the attachment that
        // was actually tapped, not always the first (lee 2026-10-14: "tap
        // the second video, only the first plays").
        list.setOnItemClickListener { _, view, pos, _ ->
            val m = messages.getOrNull(pos) ?: return@setOnItemClickListener
            if (m.attachments.length() == 0) return@setOnItemClickListener
            val row = view as? AttRow
            val tapped = row?.attAt(row.lastDownY)
            openAttachment(tapped ?: m.attachments.getJSONObject(0))
        }
    }

    /** Message row that remembers where the tap landed and which view
     *  renders which attachment. */
    inner class AttRow(ctx: android.content.Context) : LinearLayout(ctx) {
        var lastDownY = Float.MAX_VALUE
        val attViews = mutableListOf<Pair<View, JSONObject>>()

        override fun onInterceptTouchEvent(ev: MotionEvent): Boolean {
            if (ev.actionMasked == MotionEvent.ACTION_DOWN) lastDownY = ev.y
            return super.onInterceptTouchEvent(ev)
        }
        override fun dispatchTouchEvent(ev: MotionEvent): Boolean {
            if (ev.actionMasked == MotionEvent.ACTION_DOWN) lastDownY = ev.y
            return super.dispatchTouchEvent(ev)
        }

        fun attAt(y: Float): JSONObject? {
            for ((v, att) in attViews)
                if (y >= v.top && y <= v.bottom) return att
            return null
        }
    }

    /** Attachment opens in flight — a double-tap during a long download
     *  must not spawn two players (the second would orphan the first). */
    private val opening =
        java.util.Collections.synchronizedSet(mutableSetOf<String>())

    private fun openAttachment(att: JSONObject) {
        val name = att.optString("name", "file")
        if (name.substringAfterLast('.', "").lowercase() in VIDEO) {
            if (!att.optString("path").isNullOrEmpty()) playVideo(att)
            else toast("Video attachment has no path")
            return
        }
        val key = att.optString("path", name)
        if (!opening.add(key)) {
            Log.i(TAG, "open already in flight, ignored: $name")
            return
        }
        if (!cacheFile(att).isFile) toast("Downloading $name…")
        download(att) { result ->
            opening.remove(key)
            if (!visible) return@download
            result.onSuccess { cache ->
                when (name.substringAfterLast('.', "").lowercase()) {
                    "flac", "mp3", "wav", "ogg", "m4a", "aac", "opus" -> playAudio(cache, name)
                    else -> showImage(cache, att)
                }
            }.onFailure { toast("Couldn’t download $name. Tap to retry.") }
        }
    }

    /** Extract + save a video poster frame from a LOCAL file. Caller
     *  runs this on a worker thread; [iv], when given, is updated on
     *  the UI thread (list re-render shows the saved file anyway). */
    private fun frameVideoThumb(cache: java.io.File, thumb: java.io.File,
                                iv: ImageView? = null) {
        try {
            val mmr = android.media.MediaMetadataRetriever()
            try {
                mmr.setDataSource(cache.absolutePath)
                val bmp = mmr.getFrameAtTime(1_000_000)   // 1s in — past fades
                    ?: mmr.getFrameAtTime(0)
                if (bmp != null) {
                    java.io.FileOutputStream(thumb).use { out ->
                        bmp.compress(android.graphics.Bitmap.CompressFormat.PNG, 90, out)
                    }
                    val show = iv ?: return
                    ui.post { show.setImageBitmap(bmp) }
                }
            } finally {
                mmr.release()
            }
        } catch (e: Exception) {
            Log.w(TAG, "video thumb failed: ${e.message}")
        }
    }

    private fun toast(msg: String) {
        android.widget.Toast.makeText(activity, msg, android.widget.Toast.LENGTH_LONG).show()
    }

    // The voice loop can consume messages during narration. The visible
    // transcript owns its own cursor, including attachment-only events.
    fun start() {
        if (visible) return
        visible = true
        refresh()
    }

    fun stop() {
        visible = false
        sharing.cancel()
        ui.removeCallbacks(poll)
        if (overlay.getChildAt(0) is TexturePlayer) closeMedia()
    }

    fun refresh(older: Boolean = false) {
        if (!visible) return
        ui.removeCallbacks(poll)
        if (refreshing) {
            queued = true
            return
        }
        refreshing = true
        val after = messages.lastOrNull()?.id
        val before = if (older) messages.firstOrNull()?.id else null
        if (after == null || older) showNotice("Loading messages…")
        Thread {
            val result = runCatching {
                if (after == null || older) api.history(threadId, before)
                else ApiClient.HistoryPage(api.messagesAfter(threadId, after), false)
            }
            ui.post {
                refreshing = false
                if (!visible || activity.isDestroyed || activity.isFinishing) return@post
                result.onSuccess { page ->
                    if (after == null || older) hasOlder = page.hasMore
                    if (page.messages.isNotEmpty()) {
                        val follow = messages.isEmpty() || list.lastVisiblePosition >= messages.lastIndex
                        val anchor = list.firstVisiblePosition
                        val top = list.getChildAt(0)?.top ?: 0
                        if (older) messages.addAll(0, page.messages) else messages.addAll(page.messages)
                        adapter.notifyDataSetChanged()
                        if (older) list.setSelectionFromTop(anchor + page.messages.size, top)
                        else {
                            if (follow) list.setSelection(messages.lastIndex)
                            Thread { runCatching { api.markRead(threadId) } }.start()
                        }
                    }
                    when {
                        messages.isEmpty() -> showNotice("No messages yet")
                        hasOlder -> showNotice("Load earlier messages", true)
                        else -> showNotice("")
                    }
                }.onFailure {
                    showNotice("Couldn’t load messages · Tap to retry", older)
                }
                ui.postDelayed(poll, if (queued) 0L else 1800L)
                queued = false
            }
        }.start()
    }

    private fun showNotice(value: String, older: Boolean = false) {
        notice.visibility = if (value.isEmpty()) View.GONE else View.VISIBLE
        notice.text = value
        notice.setOnClickListener { if (!refreshing) refresh(older) }
    }

    // ListView measures and binds a row more than once. Share one download
    // between those views and a tap while the preview is still loading.
    private fun download(att: JSONObject, done: (Result<File>) -> Unit) {
        val file = cacheFile(att)
        val waiters = downloads.getOrPut(file) { mutableListOf() }
        waiters.add(done)
        if (waiters.size > 1) return
        Thread {
            val result = runCatching {
                if (!file.isFile || file.length() == 0L) api.downloadToFile(att, file)
                file
            }
            ui.post {
                downloads.remove(file)
                if (!activity.isDestroyed && !activity.isFinishing) waiters.forEach { it(result) }
            }
        }.start()
    }

    private inner class ChatAdapter : BaseAdapter() {
        override fun getCount() = messages.size
        override fun getItem(pos: Int) = messages[pos]
        override fun getItemId(pos: Int) = pos.toLong()

        override fun getView(pos: Int, convert: View?, parent: ViewGroup): View {
            val m = messages[pos]
            val row = (convert as? AttRow) ?: AttRow(activity).apply {
                orientation = LinearLayout.VERTICAL
                layoutParams = android.widget.AbsListView.LayoutParams(
                    android.widget.AbsListView.LayoutParams.MATCH_PARENT,
                    android.widget.AbsListView.LayoutParams.WRAP_CONTENT)
            }
            row.removeAllViews()
            row.attViews.clear()
            row.lastDownY = Float.MAX_VALUE
            if (m.senderKind != "user" && m.senderKind != "agent") {
                row.addView(centered(m.body, Color.parseColor("#7A8A99")))
                return row
            }
            val isUser = m.senderKind == "user"
            row.gravity = if (isUser) Gravity.END else Gravity.START
            val who = if (isUser) "You" else m.senderLabel.ifBlank { agentName }
            row.addView(centered("$who · ${shortTime(m.createdAt)}",
                Color.parseColor("#7A8A99"), 11f))
            if (m.body.isNotBlank() && !(m.attachments.length() > 0 && m.body == "*(attached a file)*"))
                row.addView(bubble(m.body, isUser))
            for (i in 0 until m.attachments.length()) {
                val att = m.attachments.getJSONObject(i)
                val av = attachmentView(att, isUser)
                row.attViews += av to att
                row.addView(av)
                if (MediaShare.mime(att.optString("name")) != null) {
                    row.addView(shareButton(att), LinearLayout.LayoutParams(-2, -2).apply {
                        gravity = Gravity.CENTER_HORIZONTAL
                    })
                }
            }
            return row
        }

        private fun bubble(text: String, isUser: Boolean): TextView {
            val bg = GradientDrawable().apply {
                cornerRadius = 18 * activity.resources.displayMetrics.density
                setColor(Color.parseColor(if (isUser) "#12303A" else "#101820"))
            }
            return TextView(activity).apply {
                this.text = text
                setTextColor(Color.parseColor("#DCE8F0"))
                textSize = 16f
                background = bg
                val p = (12 * activity.resources.displayMetrics.density).toInt()
                setPadding(p + 4, p, p + 4, p)
                layoutParams = LinearLayout.LayoutParams(
                    LinearLayout.LayoutParams.WRAP_CONTENT,
                    LinearLayout.LayoutParams.WRAP_CONTENT
                ).apply {
                    val m8 = (8 * activity.resources.displayMetrics.density).toInt()
                    setMargins(m8, 2, m8, 2)
                    gravity = if (isUser) Gravity.END else Gravity.START
                }
            }
        }

        private fun centered(text: String, color: Int, sp: Float = 12f): TextView =
            TextView(activity).apply {
                this.text = text
                setTextColor(color)
                textSize = sp
                gravity = Gravity.CENTER_HORIZONTAL
            }

        private fun attachmentView(att: JSONObject, isUser: Boolean): View {
            val name = att.optString("name", "file")
            val ext = name.substringAfterLast('.', "").lowercase()
            return when (ext) {
                "jpg", "jpeg", "png", "webp", "gif", "bmp" -> imageView(att, name)
                in VIDEO -> inlineVideo(att, name)
                "flac", "mp3", "wav", "ogg", "m4a", "aac", "opus" -> audioCard(att, name, isUser)
                else -> fileChip(att, name, isUser)
            }
        }

        private fun imageView(att: JSONObject, name: String): View {
            val width = (activity.resources.displayMetrics.widthPixels * 0.72f).toInt()
            val frame = android.widget.FrameLayout(activity).apply {
                layoutParams = LinearLayout.LayoutParams(width, width).apply { gravity = Gravity.CENTER_HORIZONTAL }
                setBackgroundColor(Color.parseColor("#101820"))
            }
            val label = centered("Downloading image…", Color.parseColor("#33D6E8"))
            frame.addView(label, android.widget.FrameLayout.LayoutParams(-1, -2, Gravity.CENTER))
            val image = ImageView(activity).apply {
                contentDescription = name
                scaleType = ImageView.ScaleType.FIT_CENTER
            }
            frame.addView(image)
            download(att) { result ->
                result.onSuccess { file ->
                    Thread {
                        val bmp = BitmapFactory.decodeFile(file.absolutePath)
                        ui.post {
                            if (bmp != null) {
                                label.visibility = View.GONE
                                image.setImageBitmap(bmp)
                            } else label.text = "Image unavailable"
                        }
                    }.start()
                }.onFailure { label.text = "Download failed · Tap to retry" }
            }
            return frame
        }

        /** Embedded video preview = thumbnail bitmap + ▶ overlay
         *  (lee 2026-10-14: inline VideoViews showed black boxes —
         *  seekTo(1) lands on the fade-from-black frame; a thumbnail
         *  grabbed 1s in always has content, and a BitmapView recycles
         *  cleanly in the ListView where a SurfaceView doesn't). Tap the
         *  row for the fullscreen player. */
        private fun inlineVideo(att: JSONObject, name: String): View {
            val max = (activity.resources.displayMetrics.widthPixels * 0.72f).toInt()
            val h = (max * 9f / 16f).toInt()
            val density = activity.resources.displayMetrics.density
            val frame = android.widget.FrameLayout(activity).apply {
                layoutParams = LinearLayout.LayoutParams(max, h)
                    .apply { gravity = Gravity.CENTER_HORIZONTAL }   // lee: center media
                setBackgroundColor(Color.parseColor("#0A0E14"))
            }
            val iv = ImageView(activity).apply {
                layoutParams = android.widget.FrameLayout.LayoutParams(max, h)
                scaleType = ImageView.ScaleType.CENTER_CROP
            }
            val play = TextView(activity).apply {
                text = "▶"
                textSize = 28f
                setTextColor(Color.WHITE)
                val r = (26 * density).toInt()
                background = GradientDrawable().apply {
                    shape = GradientDrawable.OVAL
                    setColor(Color.parseColor("#80000000"))
                }
                gravity = Gravity.CENTER
                layoutParams = android.widget.FrameLayout.LayoutParams(r * 2, r * 2)
                    .apply { gravity = Gravity.CENTER }
            }
            frame.addView(iv)
            frame.addView(play)
            frame.addView(centered("Stream · $name", Color.WHITE), android.widget.FrameLayout.LayoutParams(
                -1, -2, Gravity.BOTTOM).apply { bottomMargin = (10 * density).toInt() })

            val thumb = File(cacheFile(att).absolutePath + ".thumb.png")
            if (thumb.exists() && thumb.length() > 0) {
                iv.setImageBitmap(BitmapFactory.decodeFile(thumb.absolutePath))
            } else {
                // Only previously saved videos can supply a poster before Play.
                val cache = cacheFile(att)
                if (cache.exists() && cache.length() > 0L)
                    Thread { frameVideoThumb(cache, thumb, iv) }.start()
            }
            return frame
        }

        private fun fileChip(att: JSONObject, name: String, isUser: Boolean): View =
            chip("📎 $name", isUser)

        /** Audio attachment card (lee 2026-10-14: "nice cards with filenames
         *  and the LARGE play button" — fat-finger target). The ▶ is an
         *  affordance; the row tap (AttRow.attAt) opens the fullscreen
         *  player, so the button itself needs no listener. */
        private fun audioCard(att: JSONObject, name: String, isUser: Boolean): View {
            val dp = activity.resources.displayMetrics.density
            val max = (activity.resources.displayMetrics.widthPixels * 0.72f).toInt()
            val card = LinearLayout(activity).apply {
                orientation = LinearLayout.HORIZONTAL
                gravity = Gravity.CENTER_VERTICAL
                background = GradientDrawable().apply {
                    cornerRadius = 16 * dp
                    setColor(Color.parseColor(if (isUser) "#12303A" else "#101820"))
                    setStroke((1.5f * dp).toInt(), Color.parseColor("#1E4A56"))
                }
                val p = (14 * dp).toInt()
                setPadding(p, p, p, p)
                layoutParams = LinearLayout.LayoutParams(
                    max, LinearLayout.LayoutParams.WRAP_CONTENT
                ).apply { gravity = Gravity.CENTER_HORIZONTAL }   // lee: center media
            }
            // large round play affordance
            card.addView(TextView(activity).apply {
                text = "▶"
                textSize = 28f
                gravity = Gravity.CENTER
                setTextColor(Color.parseColor("#33D6E8"))
                background = GradientDrawable().apply {
                    shape = GradientDrawable.OVAL
                    setColor(Color.parseColor("#0A0E14"))
                    setStroke((2 * dp).toInt(), Color.parseColor("#33D6E8"))
                }
                val sz = (64 * dp).toInt()
                layoutParams = LinearLayout.LayoutParams(sz, sz)
            })
            // filename + size
            val sizeMb = att.optLong("size", 0) / 1024.0 / 1024.0
            card.addView(TextView(activity).apply {
                text = if (sizeMb > 0)
                    "🎵 $name\n%.1f MB".format(sizeMb)
                else
                    "🎵 $name"
                setTextColor(Color.parseColor("#DCE8F0"))
                textSize = 15f
                maxLines = 3
                ellipsize = android.text.TextUtils.TruncateAt.END
                layoutParams = LinearLayout.LayoutParams(
                    0, LinearLayout.LayoutParams.WRAP_CONTENT, 1f
                ).apply { marginStart = (14 * dp).toInt() }
            })
            return card
        }

        private fun chip(text: String, isUser: Boolean): TextView {
            val bg = GradientDrawable().apply {
                cornerRadius = 14 * activity.resources.displayMetrics.density
                setColor(Color.parseColor(if (isUser) "#12303A" else "#101820"))
            }
            return TextView(activity).apply {
                this.text = text
                setTextColor(Color.parseColor("#33D6E8"))
                textSize = 14f
                background = bg
                val p = (10 * activity.resources.displayMetrics.density).toInt()
                setPadding(p + 6, p, p + 6, p)
                layoutParams = LinearLayout.LayoutParams(
                    LinearLayout.LayoutParams.WRAP_CONTENT,
                    LinearLayout.LayoutParams.WRAP_CONTENT
                ).apply { gravity = if (isUser) Gravity.END else Gravity.START }
            }
        }

        private fun shortTime(iso: String): String {
            // Hub stamps are ISO-8601 UTC; show local HH:mm.
            if (iso.length < 16) return iso
            return try {
                val utc = SimpleDateFormat("yyyy-MM-dd'T'HH:mm", Locale.US)
                    .apply { timeZone = java.util.TimeZone.getTimeZone("UTC") }
                SimpleDateFormat("HH:mm", Locale.getDefault())
                    .format(utc.parse(iso.substring(0, 16)) ?: Date())
            } catch (_: Exception) { iso.takeLast(5) }
        }
    }

    /** Fullscreen media lives in the activity's mediaOverlay FrameLayout
     *  (2026-10-14: dialogs stayed floating top-third windows on this
     *  device despite setLayout — an in-activity view has no window
     *  manager between us and the screen). Returns false when nothing
     *  was open so BACK can fall through. */
    fun closeMedia(): Boolean {
        if (overlay.childCount == 0) return false
        activeController?.hide()      // a shown controller eats BACK presses
        activeController = null
        releaseOverlayChild()
        overlay.removeAllViews()
        overlay.visibility = View.GONE
        return true
    }

    /** Release whatever media view the overlay currently holds (if any).
     *  MUST run before any removeAllViews that swaps media views — a
     *  detached-but-unreleased AudioPlayerView/TexturePlayer keeps its
     *  MediaPlayer alive with no way to reach it (lee 2026-10-14: "audio
     *  playing with no way to stop it"). */
    private fun releaseOverlayChild() {
        if (overlay.childCount == 0) return
        when (val v = overlay.getChildAt(0)) {
            is TexturePlayer -> v.release()
            is AudioPlayerView -> v.release()
        }
    }

    /** Audio attachments open the fullscreen GL player (lee 2026-10-14:
     *  "proper audio players, big play/pause, visualizer"). The chip tap
     *  downloads as usual, then the overlay player autoplays. */
    private fun playAudio(cache: java.io.File, name: String) {
        val av = AudioPlayerView(activity) { closeMedia() }
        showMedia(av)
        av.open(cache, name)
    }

    private var activeController: MediaController? = null

    private val overlay: android.widget.FrameLayout
        get() = activity.findViewById(R.id.mediaOverlay)

    private fun showMedia(v: View) {
        releaseOverlayChild()         // never orphan a playing media view
        overlay.removeAllViews()
        overlay.addView(v, android.widget.FrameLayout.LayoutParams(
            ViewGroup.LayoutParams.MATCH_PARENT,
            ViewGroup.LayoutParams.MATCH_PARENT))
        overlay.visibility = View.VISIBLE
    }

    /** Fullscreen image viewer: pinch-zoom / pan / double-tap via
     *  ZoomImageView; long-press dismisses (a plain tap is zoom input). */
    private fun showImage(file: File, att: JSONObject) {
        val iv = ZoomImageView(activity)
        iv.setOnLongClickListener { closeMedia(); true }
        iv.setImageBitmap(BitmapFactory.decodeFile(file.absolutePath))
        showMedia(iv)
        addShareOverlay(att)
    }

    private fun shareButton(att: JSONObject) = Button(activity).apply {
        val name = att.optString("name")
        setText(R.string.share_media)
        contentDescription = activity.getString(R.string.share_named, name)
        isAllCaps = false
        isFocusable = false // keep ListView row taps available for opening the viewer
        val dp = resources.displayMetrics.density
        minHeight = (48 * dp).toInt()
        setTextColor(Color.WHITE)
        background = GradientDrawable().apply {
            setColor(Color.parseColor("#153846"))
            cornerRadius = 24 * dp
        }
        setPadding((18 * dp).toInt(), 0, (18 * dp).toInt(), 0)
        setCompoundDrawablesRelativeWithIntrinsicBounds(android.R.drawable.ic_menu_share, 0, 0, 0)
        compoundDrawablePadding = (6 * dp).toInt()
        setOnClickListener {
            (this@ChatPanel.overlay.getChildAt(0) as? TexturePlayer)?.pause()
            activeController?.hide()
            if (MediaShare.mime(name)?.startsWith("video/") == true) {
                if (att.optString("path").isBlank()) toast(activity.getString(R.string.share_error))
                else sharing.start(name, api.videoSource(att))
            } else {
                val file = cacheFile(att)
                if (!file.isFile) toast(activity.getString(R.string.share_image))
                download(att) { result ->
                    if (!visible) return@download
                    result.onSuccess { sharing.start(name, null, it) }
                        .onFailure { toast(activity.getString(R.string.share_error)) }
                }
            }
        }
    }

    private fun addShareOverlay(att: JSONObject) {
        val margin = (14 * activity.resources.displayMetrics.density).toInt()
        overlay.addView(shareButton(att), android.widget.FrameLayout.LayoutParams(
            -2, -2, Gravity.TOP or Gravity.END).apply {
                topMargin = margin
                marginEnd = margin
            })
    }

    private fun playVideo(att: JSONObject) {
        val tp = TexturePlayer(activity)   // TextureView — no SurfaceView ghosts
        tp.onDone = { closeMedia() }
        val mc = MediaController(activity)
        mc.setAnchorView(tp)
        mc.setMediaPlayer(tp)
        activeController = mc
        tp.contentDescription = "Show video controls"
        tp.setOnClickListener { mc.show() }
        showMedia(tp)
        addShareOverlay(att)
        tp.onFailure = {
            closeMedia()
            toast("Unable to stream video. Check the worker and video format.")
        }
        tp.play(api.videoSource(att))
    }

    /** Cache file for an attachment. Keyed by name + a short hash of the
     *  hub path: two different attachments can share a display name
     *  (lee 2026-10-14: second video "played the first" — name-keyed
     *  cache resolved both to the first download). */
    private fun cacheFile(att: JSONObject): File {
        val name = att.optString("name", "file")
        val safe = name.replace(Regex("[^A-Za-z0-9._-]"), "_")
        val key = att.optString("path", "").hashCode().toString(16)
        return File(activity.cacheDir, "attachments/$threadId/$key-$safe")
    }

    private operator fun LinearLayout.plusAssign(v: View) { addView(v) }

    companion object {
        private const val TAG = "HiveChat"
        private val VIDEO = setOf("mp4", "m4v", "webm", "mov", "mkv", "3gp", "avi")
    }
}
