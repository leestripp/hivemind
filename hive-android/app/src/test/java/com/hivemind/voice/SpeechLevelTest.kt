package com.hivemind.voice

import org.junit.Assert.*
import org.junit.Test

class SpeechLevelTest {
    @Test fun syllablesFollowThePlaybackCursor() {
        val pcm = FloatArray(2400) { if (it in 480 until 960) .14f else .002f }
        assertEquals(0f, speechLevel(pcm, 0, 24000))
        assertTrue(speechLevel(pcm, 480, 24000) > .85f)
        assertEquals(0f, speechLevel(pcm, 960, 24000))
        assertEquals(0f, speechLevel(pcm, pcm.size, 24000))
        assertEquals(1f, speechLevel(floatArrayOf(-.5f), 0, 24000))
    }
}
