package com.hivemind.voice

import org.junit.Assert.*
import org.junit.Test

class UsageFormatTest {
    @Test fun distinguishExhaustedFromAlmostEmpty() {
        assertEquals("0%", UsageFormat.percent(0.0))
        assertEquals("<1%", UsageFormat.percent(0.2))
        assertEquals(">99%", UsageFormat.percent(99.9))
        assertEquals("100%", UsageFormat.percent(100.0))
        assertEquals("1.2k", UsageFormat.count(1200))
    }

    @Test fun hideInvalidAndExpiredWindowsOnly() {
        assertTrue(UsageFormat.available(0.0, 0, 20))
        assertTrue(UsageFormat.available(100.0, 21, 20))
        assertFalse(UsageFormat.available(40.0, 20, 20))
        assertFalse(UsageFormat.available(Double.NaN, 30, 20))
        assertFalse(UsageFormat.available(101.0, 30, 20))
    }

    @Test fun roundRemainingTimeUpToTheMinute() {
        assertEquals("1m", UsageFormat.countdown(1001, 1000))
        assertEquals("1d 1h 1m", UsageFormat.countdown(90001, 0))
    }
}
