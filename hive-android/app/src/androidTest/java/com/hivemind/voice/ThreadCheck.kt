package com.hivemind.voice

import android.app.Instrumentation
import android.content.Intent
import android.os.SystemClock
import android.view.View
import android.view.ViewGroup
import android.widget.ImageView
import android.widget.ListView

/** Opt-in, marks the selected conversation read. No posts or microphone. */
internal fun Instrumentation.checkImageThread(id: String): String {
    val api = ApiClient(Prefs.hubUrl(targetContext), Prefs.apiKey(targetContext))
    val row = api.threads().single { it.id == id }
    val recent = api.history(id).messages
    val last = recent.last().id
    api.messagesAfter(id, last)
    check(api.history(id).messages.any { it.id == last })
    val chat = startActivitySync(Intent(targetContext, ThreadChatActivity::class.java)
        .addFlags(Intent.FLAG_ACTIVITY_NEW_TASK).putExtra("thread", id)
        .putExtra("title", row.title)) as ThreadChatActivity
    fun hasImage(view: View): Boolean = when (view) {
        is ImageView -> view.drawable != null
        is ViewGroup -> (0 until view.childCount).any { hasImage(view.getChildAt(it)) }
        else -> false
    }
    try {
        val start = SystemClock.elapsedRealtime()
        while (SystemClock.elapsedRealtime() - start < 15000) {
            var ready = false
            runOnMainSync {
                val list = chat.findViewById<ListView>(R.id.chatList)
                ready = list.count >= recent.size && hasImage(list)
            }
            if (ready) return "Thread history and inline image passed"
            SystemClock.sleep(100)
        }
        error("Expected a recent inline image in the selected thread")
    } finally {
        runOnMainSync { chat.finish() }
    }
}
