package com.hivemind.voice

import android.app.AlertDialog
import android.graphics.Color
import android.text.SpannableStringBuilder
import android.text.Spanned
import android.text.style.ForegroundColorSpan
import android.view.View
import android.widget.TextView
import java.text.DateFormat
import java.util.Date
import java.util.Locale
import com.hivemind.voice.UsageFormat.count
import com.hivemind.voice.UsageFormat.percent

/** Voice and chat share one agent snapshot. Telemetry is never narrated. */
class UsageBar(private vararg val views: TextView) {
    fun update(agent: ApiClient.Agent?) {
        val data = agent?.usage
        if (data == null || agent.state == "offline") {
            views.forEach { it.visibility = View.GONE }
            return
        }
        val model = data.optString("model").ifBlank { agent.engine }
        val text = SpannableStringBuilder(model)
        val detail = mutableListOf(model)
        val tokens = data.optInt("response_tokens", -1)
        val cached = data.optInt("cached_tokens", -1)
        val total = data.optInt("total_tokens", -1)
        val cap = data.optInt("max_context_size")
        if (tokens >= 0) {
            text.append(" · Tokens ${count(tokens)}")
            detail.add("Latest response   $tokens tokens")
        }
        if (total >= 0 && cap > 0) {
            val mark = if (data.optBoolean("estimated")) "~" else ""
            text.append(" · Context $mark${percent(total * 100.0 / cap)}")
            detail.add("Context   $mark$total of $cap")
        }
        if (cached >= 0) {
            text.append(" · Cached ${count(cached)}")
            detail.add("Cached input   $cached tokens")
        }
        val now = System.currentTimeMillis() / 1000
        val windows = data.optJSONArray("allowances")
        var shown = 0
        if (windows != null && agent.engine != "icarus") for (i in 0 until minOf(windows.length(), 4)) {
            val window = windows.optJSONObject(i) ?: continue
            val reset = window.optLong("reset_epoch")
            val left = window.optDouble("remaining")
            if (!UsageFormat.available(left, reset, now)) continue
            val label = window.optString("label")
            text.append(if (shown++ % 2 == 0) "\n" else "   ·   ")
            val start = text.length
            text.append("$label ${percent(left)} left")
            val color = when {
                left < 20 -> "#FF858D"
                left <= 50 -> "#FFCD76"
                else -> "#6CE2BC"
            }
            text.setSpan(ForegroundColorSpan(Color.parseColor(color)), start, text.length,
                Spanned.SPAN_EXCLUSIVE_EXCLUSIVE)
            detail.add("\n$label   ${String.format(Locale.ROOT, "%.2f", left)}% left")
            if (reset > now) {
                val date = DateFormat.getDateTimeInstance(DateFormat.MEDIUM, DateFormat.SHORT)
                val time = UsageFormat.countdown(reset, now)
                detail.add("Resets ${date.format(Date(reset * 1000))} (in $time)")
            }
        }
        views.forEach { view ->
            view.visibility = View.VISIBLE
            if (view.text.toString() != text.toString()) view.text = text
            view.setOnClickListener {
                AlertDialog.Builder(view.context).setTitle("${agent.name} usage")
                    .setMessage(detail.joinToString("\n"))
                    .setPositiveButton("Close", null).show()
            }
        }
    }
}
