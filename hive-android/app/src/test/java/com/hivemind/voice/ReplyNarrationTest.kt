package com.hivemind.voice

import org.junit.Assert.assertEquals
import org.junit.Test

class ReplyNarrationTest {
    private fun tail(final: String, live: String, credited: Int = 0) =
        final.substring(maxOf(credited, SpeechText.finalNarrationCredit(final, live))).trim()

    @Test fun progressAndPartialAnswerOnlyLeaveTheLastSentence() {
        // Phone trace lengths, with synthetic text. Codex deltas between
        // progress and answer can arrive without a separating character.
        val progress = "p".repeat(163) + "."
        val opening = "a".repeat(232) + "."
        val remaining = "b".repeat(72) + "."
        val final = "$opening $remaining"
        val live = progress + opening
        assertEquals(397, live.length)
        assertEquals(307, final.length)
        assertEquals(remaining, tail(final, live))
        assertEquals("", tail(final, progress + final))
    }

    @Test fun partialAndCompleteMatchesAfterOtherText() {
        assertEquals("Next.", tail("Done. Next.", "Checking. Done."))
        assertEquals("", tail("Done.", "Checking. Done. More progress."))
        assertEquals("Next.", tail("Done. Next.", "Done."))
        assertEquals("a!", tail("ababa!", "progress abab"))
        assertEquals("All done.", tail("All done.", "Running."))
        assertEquals("Answer.", tail("Answer.", ""))
        assertEquals("", tail("", "Checking."))
    }

    @Test fun appendedMessagesAndNewTurns() {
        val answer = "Ready 🎉."
        assertEquals("Next.", tail("$answer Next.", "Checking. $answer"))
        assertEquals("Next.", tail("$answer Next.", "", answer.length))
        assertEquals(answer, tail(answer, ""))
    }
}
