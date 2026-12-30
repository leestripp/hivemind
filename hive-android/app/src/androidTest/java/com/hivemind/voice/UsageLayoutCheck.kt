package com.hivemind.voice

import android.content.Context
import android.view.LayoutInflater
import android.view.View
import android.widget.TextView
import org.json.JSONArray
import org.json.JSONObject

/** Measure the real chat and voice layouts offline, without opening a DM. */
internal fun checkUsageLayout(context: Context): String {
    val screen = LayoutInflater.from(context).inflate(R.layout.activity_voice, null)
    val voice = screen.findViewById<TextView>(R.id.voiceUsage)
    val chat = screen.findViewById<TextView>(R.id.chatUsage)
    screen.findViewById<View>(R.id.chatPanel).visibility = View.VISIBLE
    val bar = UsageBar(voice, chat)
    val metrics = context.resources.displayMetrics
    fun exact(n: Int) = View.MeasureSpec.makeMeasureSpec(n, View.MeasureSpec.EXACTLY)
    val results = mutableListOf<String>()
    for (labels in listOf(listOf("5h", "Weekly", "Monthly"),
                          listOf("5h", "Weekly", "Code/mo", "Monthly"))) {
        val windows = JSONArray()
        labels.forEach { windows.put(JSONObject().put("label", it).put("remaining", 100)) }
        val usage = JSONObject().put("model", "kimi-example").put("response_tokens", 1500)
            .put("total_tokens", 35000).put("max_context_size", 100000)
            .put("cached_tokens", 10000).put("allowances", windows)
        bar.update(ApiClient.Agent("a", "Test", "", "ready", false, "", "test", "kimi", usage))
        screen.measure(exact(metrics.widthPixels), exact(metrics.heightPixels))
        screen.layout(0, 0, screen.measuredWidth, screen.measuredHeight)
        for (view in listOf(voice, chat)) {
            val layout = checkNotNull(view.layout)
            for (label in labels) check(view.text.contains("$label 100% left"))
            check(layout.height <= view.height - view.paddingTop - view.paddingBottom)
            for (i in 0 until layout.lineCount) {
                check(layout.getEllipsisCount(i) == 0 && layout.getLineWidth(i) <= layout.width + 1)
            }
        }
        check(screen.findViewById<View>(R.id.chatList).height > 0)
        check((voice.parent as View).bottom < screen.findViewById<View>(R.id.buttonRow).top)
        results.add("${labels.size} limits: voice ${voice.lineCount} lines, chat ${chat.lineCount} lines")
    }
    return results.joinToString()
}
