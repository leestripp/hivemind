package com.hivemind.voice

import java.util.Locale
import kotlin.math.roundToInt

internal object UsageFormat {
    fun count(n: Int) = when {
        n < 1000 -> n.toString()
        n < 10000 -> String.format(Locale.ROOT, "%.1fk", n / 1000.0)
        else -> "${(n / 1000.0).roundToInt()}k"
    }

    fun percent(n: Double) = when {
        n > 0 && n < 1 -> "<1%"
        n > 99 && n < 100 -> ">99%"
        else -> "${n.roundToInt()}%"
    }

    fun available(left: Double, reset: Long, now: Long) =
        left in 0.0..100.0 && (reset == 0L || reset > now)

    fun countdown(reset: Long, now: Long): String {
        val mins = (reset - now + 59) / 60
        return buildString {
            if (mins >= 1440) append("${mins / 1440}d ")
            if (mins >= 60) append("${mins / 60 % 24}h ")
            append("${mins % 60}m")
        }
    }
}
