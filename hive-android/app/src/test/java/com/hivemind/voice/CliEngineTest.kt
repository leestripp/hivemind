package com.hivemind.voice

import org.junit.Assert.*
import org.junit.Test

class CliEngineTest {
    @Test fun thinkingLevelsComeOnlyFromTheSelectedModel() {
        assertEquals(listOf(""), thinkingLevels(null))
        val options = thinkingLevels(listOf("low", "high", "high", "", "xhigh"))
        assertEquals(listOf("", "low", "high", "xhigh"), options)
        assertFalse("high in" in options)
    }

    @Test fun editorDefaultsMatchSupervisor() {
        assertEquals(mapOf("codex" to "never", "icarus" to "auto", "kimi" to "yolo"),
            CliEngine.values().associate { it.id to it.approvals.keys.first() })
        assertEquals("Always ask", CliEngine.KIMI.approvals["manual"])
        assertEquals("Never ask", CliEngine.KIMI.approvals["auto"])
        assertTrue(CliEngine.ICARUS.approvals.containsKey("ask"))
        assertTrue(CliEngine.CODEX.approvals.containsKey("on-request"))
    }

    @Test fun onlyCodexAdvertisesSandboxAndFullAccess() {
        assertEquals(setOf("read-only", "workspace-write", "danger-full-access"),
            CliEngine.CODEX.sandboxes.keys)
        assertTrue(CliEngine.ICARUS.sandboxes.isEmpty())
        assertTrue(CliEngine.KIMI.sandboxes.isEmpty())
    }

    @Test fun nativeFeaturesAreEngineSpecific() {
        for (cli in CliEngine.values()) {
            assertTrue(cli.supportsNative("skills"))
            assertFalse(cli.supportsNative("secrets"))
            assertFalse(cli.supportsNative("brain"))
            assertFalse(cli.supportsNative("browser"))
            assertEquals(cli != CliEngine.KIMI, cli.supportsNative("personal_memory"))
            assertEquals(cli != CliEngine.ICARUS, cli.supportsNative("web_search"))
        }
    }
}
