package com.hivemind.voice

/** The first approval option is the supervisor default for an unset preference. */
enum class CliEngine(
    val id: String,
    val label: String,
    val approvals: Map<String, String>,
    val sandboxes: Map<String, String> = emptyMap()
) {
    CODEX("codex", "Codex",
        linkedMapOf("never" to "Never ask (no escalation)", "on-request" to "Ask on request"),
        linkedMapOf("read-only" to "Read only", "workspace-write" to "Workspace write",
            "danger-full-access" to "Full access")),
    ICARUS("icarus", "Icarus", linkedMapOf("auto" to "Auto-approve", "ask" to "Ask first")),
    KIMI("kimi", "Kimi Code", linkedMapOf("yolo" to "Ask when needed",
        "manual" to "Always ask", "auto" to "Never ask"));

    fun supportsNative(feature: String) = when (feature) {
        "skills" -> true
        "personal_memory" -> this != KIMI
        "web_search" -> this != ICARUS
        else -> false
    }
}

/** An empty effort delegates to the CLI. Only advertise levels for this model. */
internal fun thinkingLevels(levels: List<String>?): List<String> =
    listOf("") + levels.orEmpty().filter { it.isNotBlank() }.distinct()
