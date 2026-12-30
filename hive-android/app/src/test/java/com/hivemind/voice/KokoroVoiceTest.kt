package com.hivemind.voice

import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

class KokoroVoiceTest {
    @Test fun defaultAndObsoleteVoicesUseBundledHeart() {
        assertTrue(KokoroTts.DEFAULT_VOICE in KokoroTts.VOICES)
        for (name in listOf(null, "", "alba", "jean", "en-us-x-tpf-local"))
            assertEquals("af_heart", KokoroTts.resolveVoice(name))
    }

    @Test fun selectedVoicesSurviveUnchanged() {
        for (name in KokoroTts.VOICES)
            assertEquals(name, KokoroTts.resolveVoice(name))
    }
}
