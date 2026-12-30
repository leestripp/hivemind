package com.hivemind.voice

import android.app.Activity
import android.app.AlertDialog
import android.app.Notification
import android.content.ComponentName
import android.content.Context
import android.content.Intent
import java.security.MessageDigest
import android.provider.Settings
import android.service.notification.NotificationListenerService
import android.service.notification.StatusBarNotification
import android.util.Log
import java.util.concurrent.Executors

/** Silent relay of other apps' notifications to the chosen HiveMind DM.
 *  Never send notification text to TTS or logs. Only the HiveMind UI
 *  owns voice replies and agent state announcements.
 */
class NotifyListenerService : NotificationListenerService() {

    companion object {
        private const val TAG = "HiveNotify"
        /** Persisted relay dedupe, service-local prefs file. */
        private const val PUSHED_FILE = "hive_notify"
        private const val KEY_PUSHED = "pushed"
        private const val MAX_PUSHED = 120

        /** Is Notification Access granted for this app? Read straight
         *  from Settings.Secure — no androidx dependency. */
        fun granted(ctx: Context): Boolean {
            val flat = Settings.Secure.getString(
                ctx.contentResolver, "enabled_notification_listeners") ?: return false
            return flat.split(':').mapNotNull { ComponentName.unflattenFromString(it) }
                .any { it.packageName == ctx.packageName }
        }

        /**
         * The built-in grant popup: explains + routes to the system
         * toggle screen. Call when the feature is enabled without the
         * permission. Returns granted state (true = no dialog needed).
         */
        fun ensureGranted(activity: Activity): Boolean {
            if (granted(activity)) return true
            AlertDialog.Builder(activity)
                .setTitle("Notification access")
                .setMessage("Share notifications from other apps privately in your selected " +
                            "agent’s DM, including notifications already on screen. " +
                            "They will not be read aloud. Enable HiveMind on the next screen.")
                .setPositiveButton("Open settings") { _, _ ->
                    activity.startActivity(
                        Intent(Settings.ACTION_NOTIFICATION_LISTENER_SETTINGS))
                }
                .setNegativeButton("Not now", null)
                .show()
            return false
        }
    }

    /** Fingerprints of everything already relayed to the hub —
     *  survives restarts so reconnect catch-up never double-sends. */
    private val pushed = LinkedHashSet<String>()

    /** Single-file push queue: a catch-up burst must hit the hub one
     *  POST at a time (ordered, polite) — a thread-per-notification
     *  storm is what triggered the sqlite write-lock collisions. */
    private val pushExecutor = Executors.newSingleThreadExecutor()

    override fun onCreate() {
        super.onCreate()
        val prefs = getSharedPreferences(PUSHED_FILE, Context.MODE_PRIVATE)
        val old = prefs.getStringSet(KEY_PUSHED, emptySet()) ?: emptySet()
        // Migrate older plaintext fingerprints without replaying them.
        for (entry in old) pushed.add(if ('|' in entry) digest(entry) else entry)
        if (old != pushed) prefs.edit().putStringSet(KEY_PUSHED, HashSet(pushed)).apply()
    }

    override fun onListenerConnected() {
        pushExecutor.execute {
            if (!Prefs.notifyRelay(this)) return@execute
            val snapshot = try { activeNotifications } catch (_: Exception) { null }
            snapshot?.forEach { relay(it) }
        }
    }

    override fun onNotificationPosted(sbn: StatusBarNotification) {
        pushExecutor.execute { relay(sbn) }
    }

    private fun digest(value: String): String = android.util.Base64.encodeToString(
        MessageDigest.getInstance("SHA-256").digest(value.toByteArray()), android.util.Base64.NO_WRAP)

    private fun relay(sbn: StatusBarNotification) {
        if (!Prefs.notifyRelay(this)) return
        val agentId = Prefs.notifyAgent(this)
        if (agentId.isEmpty() || agentId == Prefs.OPT_OUT) return
        if (sbn.packageName == packageName) return
        val n = sbn.notification
        if (n.flags and Notification.FLAG_ONGOING_EVENT != 0) return
        if (n.flags and Notification.FLAG_GROUP_SUMMARY != 0) return

        val extras = n.extras
        val title = extras.getCharSequence(Notification.EXTRA_TITLE)
            ?.toString()?.trim().orEmpty()
        val big = extras.getCharSequence(Notification.EXTRA_BIG_TEXT)?.toString()
        val text = (big ?: extras.getCharSequence(Notification.EXTRA_TEXT)?.toString())
            ?.trim().orEmpty()
        if (title.isEmpty() && text.isEmpty()) return

        val fp = digest(sbn.packageName + "|" + sbn.key + "|" + sbn.postTime + "|" + title + "|" + text)
        if (fp in pushed) return
        val pkg = sbn.packageName
        val label = try {
            val ai = packageManager.getApplicationInfo(pkg, 0)
            packageManager.getApplicationLabel(ai).toString()
        } catch (e: Exception) {
            pkg
        }
        val appLabel = if (label.length > 24) pkg else label
        try {
            ApiClient(Prefs.hubUrl(this), Prefs.apiKey(this))
                .postNotification(agentId, appLabel, title, text)
        } catch (_: Exception) {
            Log.w(TAG, "Notification relay failed")
            return
        }
        if (pushed.size >= MAX_PUSHED) pushed.remove(pushed.first())
        pushed.add(fp)
        getSharedPreferences(PUSHED_FILE, Context.MODE_PRIVATE).edit()
            .putStringSet(KEY_PUSHED, HashSet(pushed)).apply()
    }

    override fun onDestroy() {
        pushExecutor.shutdownNow()
        super.onDestroy()
    }
}
