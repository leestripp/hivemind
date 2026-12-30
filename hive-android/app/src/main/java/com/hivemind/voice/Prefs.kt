package com.hivemind.voice

import android.content.Context

object Prefs {
    private const val FILE = "hive_voice"
    private const val KEY_URL = "hub_url"
    private const val KEY_API = "api_key"
    const val DEFAULT_URL = "https://leestrippai.com"

    fun hubUrl(ctx: Context): String =
        ctx.getSharedPreferences(FILE, Context.MODE_PRIVATE)
            .getString(KEY_URL, DEFAULT_URL) ?: DEFAULT_URL

    fun apiKey(ctx: Context): String =
        ctx.getSharedPreferences(FILE, Context.MODE_PRIVATE)
            .getString(KEY_API, "") ?: ""

    fun save(ctx: Context, url: String, key: String) {
        ctx.getSharedPreferences(FILE, Context.MODE_PRIVATE).edit()
            .putString(KEY_URL, url.trim().trimEnd('/'))
            .putString(KEY_API, key.trim())
            .apply()
    }

    fun isConfigured(ctx: Context): Boolean = apiKey(ctx).isNotEmpty()

    // Keep old preferences intact, but only use IDs in the bundled voice bank.
    private const val KEY_VOICE_PREFIX = "voice_"

    fun voiceFor(ctx: Context, agentId: String): String =
        ctx.getSharedPreferences(FILE, Context.MODE_PRIVATE)
            .getString(KEY_VOICE_PREFIX + agentId, null)
            ?.takeIf { it in KokoroTts.VOICES }.orEmpty()

    fun setVoice(ctx: Context, agentId: String, voiceName: String) {
        ctx.getSharedPreferences(FILE, Context.MODE_PRIVATE).edit()
            .putString(KEY_VOICE_PREFIX + agentId, voiceName)
            .apply()
    }

    // Agent state-change announcements ("Forge started working.") — the
    // voice-first ambient awareness toggle. Default ON (2026-10-01).
    private const val KEY_STATE_ANNOUNCE = "state_announce"

    fun stateAnnounce(ctx: Context): Boolean =
        ctx.getSharedPreferences(FILE, Context.MODE_PRIVATE)
            .getBoolean(KEY_STATE_ANNOUNCE, true)

    fun setStateAnnounce(ctx: Context, on: Boolean) {
        ctx.getSharedPreferences(FILE, Context.MODE_PRIVATE).edit()
            .putBoolean(KEY_STATE_ANNOUNCE, on)
            .apply()
    }

    // Notification sharing is independent of voice. Preserve existing opt-outs.
    private const val KEY_NOTIFY_RELAY = "notify_announce"

    fun notifyRelay(ctx: Context): Boolean =
        ctx.getSharedPreferences(FILE, Context.MODE_PRIVATE)
            .getBoolean(KEY_NOTIFY_RELAY, false)

    fun setNotifyRelay(ctx: Context, on: Boolean) {
        ctx.getSharedPreferences(FILE, Context.MODE_PRIVATE).edit()
            .putBoolean(KEY_NOTIFY_RELAY, on)
            .apply()
    }

    // Sharing requires an explicit agent selection.
    const val OPT_OUT = "-"
    private const val KEY_NOTIFY_AGENT = "notify_agent"

    fun notifyAgent(ctx: Context): String =
        ctx.getSharedPreferences(FILE, Context.MODE_PRIVATE)
            .getString(KEY_NOTIFY_AGENT, "") ?: ""

    fun setNotifyAgent(ctx: Context, agentId: String) {
        ctx.getSharedPreferences(FILE, Context.MODE_PRIVATE).edit()
            .putString(KEY_NOTIFY_AGENT, agentId)
            .apply()
    }
}
