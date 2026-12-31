package com.hivemind.voice

/**
 * Text hygiene for the voice channel.
 *
 * 2026-10-04 (Plan.md §3.4): the outgoing TTS directive (formerly
 * OUTGOING_PREFIX) moved SERVER-SIDE — VoiceActivity now sends
 * `source: "voice"` and the hub attaches the header + channel hint to
 * the agent prompt. Nothing client-side prefixes message text anymore.
 *
 * [forSpeech] is the safety net: whatever the agent still emits that
 * reads badly aloud gets cleaned before hitting Kokoro.
 */
object SpeechText {
    /**
     * Length of the saved answer already queued from the live stream.
     * The stream may start with progress updates absent from the saved reply.
     * As on desktop, match a whole answer anywhere, or its longest prefix
     * ending at the playback cursor. KMP keeps repeated fragments linear.
     */
    fun finalNarrationCredit(final: String, live: String): Int {
        if (final.isEmpty() || live.isEmpty()) return 0
        val fallback = IntArray(final.length)
        var matched = 0
        for (i in 1 until final.length) {
            while (matched > 0 && final[i] != final[matched]) matched = fallback[matched - 1]
            if (final[i] == final[matched]) matched++
            fallback[i] = matched
        }
        matched = 0
        for (ch in live) {
            while (matched > 0 && ch != final[matched]) matched = fallback[matched - 1]
            if (ch == final[matched]) matched++
            if (matched == final.length) return matched
        }
        return matched
    }

    /** Make an agent reply safe for Kokoro. */
    fun forSpeech(text: String): String {
        var t = text
        // Fenced code blocks: never read code aloud.
        t = t.replace(Regex("```[\\s\\S]*?```"), " … code omitted … ")
        // Inline code: keep the words, drop the backticks.
        t = t.replace(Regex("`([^`]*)`"), "$1")
        // Markdown links [text](url) → text; bare URLs → "a link".
        t = t.replace(Regex("\\[([^]]+)]\\([^)]*\\)"), "$1")
        t = t.replace(Regex("https?://\\S+"), " a link ")
        // Headings / bullet markers → sentence flow.
        t = t.replace(Regex("(?m)^\\s{0,3}#{1,6}\\s*"), "")
        t = t.replace(Regex("(?m)^\\s*[-*+]\\s+"), "")
        t = t.replace(Regex("(?m)^\\s*\\d+[.)]\\s+"), "")
        // Emphasis markers are meaningless in speech.
        t = t.replace(Regex("[*_~]{1,3}([^*_~]+)[*_~]{1,3}"), "$1")
        // Newlines become pauses, whitespace collapses.
        t = t.replace(Regex("\\n{2,}"), ". ")
        t = t.replace(Regex("\\n"), ", ")
        t = t.replace(Regex("[ \\t]{2,}"), " ")
        t = t.replace(Regex("([.,])\\s*([.,])"), "$1")
        return t.trim()
    }
}
