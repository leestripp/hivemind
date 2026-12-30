package com.hivemind.voice

import android.app.Instrumentation
import android.content.Intent
import android.net.Uri
import android.os.SystemClock
import android.provider.OpenableColumns
import android.view.MotionEvent
import android.widget.ListView
import java.security.MessageDigest
import java.util.concurrent.ArrayBlockingQueue
import java.util.concurrent.TimeUnit

/** Exercises the real share sheet. Never select a recipient. Use only synthetic fixtures. */
@Suppress("DEPRECATION")
internal fun Instrumentation.checkShare(list: ListView, name: String, cancel: Boolean): String {
    val intents = ArrayBlockingQueue<Intent>(1)
    val monitor = object : Instrumentation.ActivityMonitor() {
        override fun onStartActivity(intent: Intent): Instrumentation.ActivityResult? {
            if (intent.action == Intent.ACTION_CHOOSER) intents.offer(intent)
            return null
        }
    }
    fun files() = targetContext.cacheDir.resolve("shared-media").listFiles().orEmpty().toSet()
    val existing = files()
    addMonitor(monitor)
    try {
        runOnMainSync {
            val row = list.getChildAt(0) as ChatPanel.AttRow
            val button = row.getChildAt(row.childCount - 1)
            val now = SystemClock.uptimeMillis()
            for (action in listOf(MotionEvent.ACTION_DOWN, MotionEvent.ACTION_UP)) {
                val ev = MotionEvent.obtain(now, now, action,
                    row.x + button.x + button.width / 2f, row.y + button.y + button.height / 2f, 0)
                list.dispatchTouchEvent(ev)
                ev.recycle()
            }
        }
        if (cancel) {
            check(android.os.Build.VERSION.SDK_INT >= 29)
            val deadline = SystemClock.elapsedRealtime() + 12000
            while ((files() - existing).none { it.length() > 0 } && SystemClock.elapsedRealtime() < deadline)
                SystemClock.sleep(50)
            check((files() - existing).any { it.length() > 0 })
            var clicked = false
            runOnMainSync {
                val button = android.view.inspector.WindowInspector.getGlobalWindowViews()
                    .firstNotNullOfOrNull { it.findViewById<android.widget.Button>(android.R.id.button2) }
                clicked = button?.performClick() == true
            }
            check(clicked)
            while ((files() - existing).isNotEmpty() && SystemClock.elapsedRealtime() < deadline)
                SystemClock.sleep(50)
            check((files() - existing).isEmpty() && intents.isEmpty())
            return "Share cancelled and partial file removed"
        }
        val chooser = intents.poll(55, TimeUnit.SECONDS) ?: error("Share sheet did not open")
        val send = requireNotNull(chooser.getParcelableExtra<Intent>(Intent.EXTRA_INTENT))
        check(send.action == Intent.ACTION_SEND && send.type == MediaShare.mime(name))
        check(send.flags and Intent.FLAG_GRANT_READ_URI_PERMISSION != 0)
        check(send.flags and Intent.FLAG_GRANT_WRITE_URI_PERMISSION == 0)
        val uri = requireNotNull(send.getParcelableExtra<Uri>(Intent.EXTRA_STREAM))
        check(uri.scheme == "content" && uri.authority == targetContext.packageName + ".media")
        check(send.clipData?.getItemAt(0)?.uri == uri && !send.hasExtra(Intent.EXTRA_TEXT))
        val resolver = targetContext.contentResolver
        resolver.query(uri, arrayOf(OpenableColumns.DISPLAY_NAME), null, null, null)!!.use {
            check(it.moveToFirst() && it.getString(0) == name)
        }
        val digest = MessageDigest.getInstance("SHA-256")
        resolver.openInputStream(uri)!!.use {
            val buf = ByteArray(65536)
            while (true) {
                val n = it.read(buf)
                if (n < 0) break
                digest.update(buf, 0, n)
            }
        }
        return "Share passed ${send.type} " + digest.digest().joinToString("") { "%02x".format(it) }
    } finally {
        removeMonitor(monitor)
    }
}
