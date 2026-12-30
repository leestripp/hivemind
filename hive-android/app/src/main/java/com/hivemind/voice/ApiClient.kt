package com.hivemind.voice

import org.json.JSONArray
import org.json.JSONObject
import java.io.BufferedReader
import java.io.OutputStreamWriter
import java.net.HttpURLConnection
import java.net.URL
import java.net.URLEncoder

class ApiException(val code: Int, message: String) : Exception("HTTP $code: $message")

/**
 * Minimal REST client for the hive-server hub. Blocking — call from a
 * background thread. Mirrors the endpoints documented in docs/api.md.
 */
class ApiClient(baseUrl: String, private val apiKey: String) {

    private val base = baseUrl.trimEnd('/')

    data class Agent(
        val id: String, val name: String, val role: String,
        val state: String, val busy: Boolean, val avatar: String,
        val worker: String,
        val engine: String = "",
        val usage: JSONObject? = null,
        val cli: JSONObject = JSONObject(),
        val cliStatus: JSONObject = JSONObject(),
    )

    data class Worker(val name: String, val online: Boolean)

    data class Message(
        val id: String, val senderKind: String, val body: String,
        val senderId: String,
        val senderLabel: String = "",
        val createdAt: String = "",
        /** Raw attachments array: [{name, caption, path ("/workspace/…"),
         *  worker}] — see hive-client HiveWindow::show_image for the
         *  contract. Empty when none. */
        val attachments: JSONArray = JSONArray(),
    )

    data class Activity(
        val busy: Boolean, val error: String, val partial: String,
        /** True while any live turn is being cancelled: the hub keeps it
         *  "busy" until the worker confirms (a long-running command
         *  legitimately holds it live until the work completes — easily
         *  minutes), so "cancel accepted" != free. */
        val cancelling: Boolean = false,
        val steerTask: String = "",
    )

    /** Byte-returning sibling of [request] for file downloads. */
    private fun requestBytes(method: String, path: String,
                             readTimeoutMs: Int = 60_000): ByteArray {
        val conn = java.net.URL(base + path).openConnection() as java.net.HttpURLConnection
        conn.requestMethod = method
        conn.setRequestProperty("Authorization", "Bearer $apiKey")
        conn.connectTimeout = 10_000
        conn.readTimeout = readTimeoutMs   // images/videos can be big
        val code = conn.responseCode
        if (code >= 400) {
            val err = conn.errorStream?.readBytes()?.toString(Charsets.UTF_8) ?: ""
            conn.disconnect()
            throw ApiException(code, err)
        }
        val data = conn.inputStream.readBytes()
        conn.disconnect()
        return data
    }

    private fun request(method: String, path: String, body: JSONObject? = null): String {
        val conn = (URL(base + path).openConnection() as HttpURLConnection).apply {
            requestMethod = method
            connectTimeout = 10_000
            readTimeout = 20_000
            setRequestProperty("Authorization", "Bearer $apiKey")
            setRequestProperty("Accept", "application/json")
            if (body != null) {
                doOutput = true
                setRequestProperty("Content-Type", "application/json")
            }
        }
        try {
            if (body != null) {
                // Explicit UTF-8: the platform default is UTF-8 on Android
                // today, but a voice transcript is user speech — never let
                // a charset default corrupt it.
                OutputStreamWriter(conn.outputStream, Charsets.UTF_8)
                    .use { it.write(body.toString()) }
            }
            val code = conn.responseCode
            val stream = if (code in 200..299) conn.inputStream else conn.errorStream
            val text = stream?.bufferedReader()?.use(BufferedReader::readText) ?: ""
            if (code !in 200..299) {
                val err = runCatching { JSONObject(text).optString("error", text) }
                    .getOrDefault(text)
                throw ApiException(code, err.ifEmpty { "request failed" })
            }
            return text
        } finally {
            conn.disconnect()
        }
    }

    /** GET /api/agents → roster with live state. */
    fun listAgents(): List<Agent> {
        val arr = JSONObject(request("GET", "/api/agents")).getJSONArray("agents")
        return buildList {
            for (i in 0 until arr.length()) {
                val a = arr.getJSONObject(i)
                add(Agent(
                    id = a.getString("id"),
                    name = a.getString("name"),
                    role = a.optString("role", ""),
                    state = a.optString("state", ""),
                    busy = a.optBoolean("busy", false),
                    avatar = a.optString("avatar", ""),
                    worker = a.optString("worker", ""),
                    engine = a.optJSONObject("cli")?.optString("engine").orEmpty(),
                    cli = a.optJSONObject("cli") ?: JSONObject(),
                    cliStatus = a.optJSONObject("cli_status") ?: JSONObject(),
                    usage = a.optJSONObject("cli_status")?.optJSONObject("usage"),
                ))
            }
        }
    }

    fun saveProfile(agentId: String, profile: JSONObject) {
        request("PATCH", "/api/agents/$agentId", JSONObject().put("cli", profile))
    }

    fun answerApproval(agentId: String, prompt: JSONObject, approved: Boolean) {
        request("POST", "/api/agents/$agentId/approval", JSONObject()
            .put("task", prompt.getString("task")).put("id", prompt.getString("id"))
            .put("approved", approved))
    }

    /** GET /api/workers → enrolled workers with live online flag. */
    fun listWorkers(): List<Worker> {
        val arr = JSONObject(request("GET", "/api/workers")).getJSONArray("workers")
        return buildList {
            for (i in 0 until arr.length()) {
                val w = arr.getJSONObject(i)
                add(Worker(
                    name = w.getString("name"),
                    online = w.optBoolean("online", false),
                ))
            }
        }
    }

    /** POST /api/threads with reuse_dm — opens (or reopens) the 1:1. */
    fun openDm(agentId: String): String {
        val body = JSONObject()
            .put("agent_ids", JSONArray().put(agentId))
            .put("title", "Voice")
            .put("kind", "dm")
            .put("reuse_dm", true)
        return JSONObject(request("POST", "/api/threads", body)).getString("id")
    }

    /** POST /api/threads/:id/messages → message id (202 Accepted).
     *  2026-10-04 (Plan.md §3.4): the voice app sends the structured
     *  `source` ("voice") instead of prepending the TTS prose prefix —
     *  the hub stamps the header + channel hint server-side, so the
     *  thread body stays clean for every UI and TTS never reads it. */
    fun postMessage(threadId: String, text: String, source: String = "user"): String {
        val body = JSONObject().put("body", text).put("source", source)
        return JSONObject(request("POST", "/api/threads/$threadId/messages", body))
            .getString("message_id")
    }

    fun steer(threadId: String, task: String, text: String, source: String = "user"): String {
        require(task.isNotEmpty())
        val body = JSONObject().put("task_id", task).put("body", text).put("source", source)
        return JSONObject(request("POST", "/api/threads/$threadId/steer", body)).getString("message_id")
    }

    /** Phone notification → agent DM on the hub: silent system
     *  message, folded into the agent's context on the next user
     *  wake. Call from a worker thread (request() is blocking). */
    fun postNotification(agentId: String, app: String, title: String, text: String) {
        val body = JSONObject()
            .put("agent_id", agentId)
            .put("app", app)
            .put("title", title)
            .put("text", text)
        request("POST", "/api/notifications", body)
    }

    /** GET /api/threads/:id/messages?after= — incremental poll. */
    fun messagesAfter(threadId: String, afterId: String): List<Message> {
        val after = URLEncoder.encode(afterId, "UTF-8")
        val arr = JSONObject(request("GET", "/api/threads/$threadId/messages?after=$after"))
            .getJSONArray("messages")
        return parseMessages(arr)
    }

    /** Full thread history for the chat panel (newest last). */
    fun history(threadId: String, limit: Int = 300): List<Message> {
        val arr = JSONObject(request("GET",
            "/api/threads/$threadId/messages?limit=$limit"))
            .getJSONArray("messages")
        return parseMessages(arr)
    }

    /** GET /api/files/download?path=…[&worker=…] → raw bytes. The
     *  desktop contract: attachment "path" is "/workspace/<rel>", the
     *  endpoint wants the workspace-relative form. */
    fun downloadFile(att: JSONObject): ByteArray {
        var rel = att.optString("path", "")
        if (rel.startsWith("/workspace/")) rel = rel.removePrefix("/workspace/")
        val name = att.optString("name", "file")
        if (rel.isEmpty()) rel = "attachments/$name"
        val worker = att.optString("worker", "")
        val path = "/api/files/download?path=" +
            URLEncoder.encode(rel, "UTF-8") +
            if (worker.isEmpty()) "" else "&worker=" + URLEncoder.encode(worker, "UTF-8")
        // 2026-10-23: 60s default read timeout truncated 50MB+ video
        // downloads through the hub relay (measured 37s for 51.6MB — too
        // close). Files get 10 minutes.
        return requestBytes("GET", path, readTimeoutMs = 600_000)
    }

    /** Stream a file download straight to disk (no whole-file memory
     *  buffer — agent videos run 50-60MB). Writes [out].part then
     *  renames, so a truncated download never sits at the final path.
     *  Throws ApiException on HTTP >= 400 (e.g. the worker size cap). */
    fun downloadToFile(att: JSONObject, out: java.io.File) {
        var rel = att.optString("path", "")
        if (rel.startsWith("/workspace/")) rel = rel.removePrefix("/workspace/")
        val name = att.optString("name", "file")
        if (rel.isEmpty()) rel = "attachments/$name"
        val worker = att.optString("worker", "")
        val path = "/api/files/download?path=" +
            URLEncoder.encode(rel, "UTF-8") +
            if (worker.isEmpty()) "" else "&worker=" + URLEncoder.encode(worker, "UTF-8")
        val conn = java.net.URL(base + path).openConnection() as java.net.HttpURLConnection
        conn.requestMethod = "GET"
        conn.setRequestProperty("Authorization", "Bearer $apiKey")
        conn.connectTimeout = 10_000
        conn.readTimeout = 600_000
        try {
            val code = conn.responseCode
            if (code >= 400) {
                val err = conn.errorStream?.readBytes()?.toString(Charsets.UTF_8) ?: ""
                throw ApiException(code, err)
            }
            out.parentFile?.mkdirs()
            val part = java.io.File(out.path + ".part")
            conn.inputStream.use { input ->
                part.outputStream().use { output -> input.copyTo(output) }
            }
            if (!part.renameTo(out)) {
                part.copyTo(out, overwrite = true)
                part.delete()
            }
        } finally {
            conn.disconnect()
        }
    }

    /** Latest message id in the thread ("" when empty) — poll baseline. */
    fun latestMessageId(threadId: String): String {
        val obj = JSONObject(request("GET", "/api/threads/$threadId/messages?limit=1"))
        val arr = obj.getJSONArray("messages")
        if (arr.length() == 0) return ""
        return arr.getJSONObject(arr.length() - 1).getString("id")
    }

    /** GET /api/threads/:id/activity → busy + first error, if any. */
    fun activity(threadId: String): Activity {
        val obj = JSONObject(request("GET", "/api/threads/$threadId/activity"))
        var error = ""
        var partial = ""
        var cancelling = false
        var steerTask = ""
        val turns = obj.optJSONArray("turns")
        if (turns != null) {
            for (i in 0 until turns.length()) {
                val t = turns.getJSONObject(i)
                // Done turns linger in the array briefly with cancelling
                // still true — only a LIVE cancelling turn means "dying".
                if (t.optBoolean("cancelling", false) &&
                        !t.optBoolean("done", false)) cancelling = true
                if (t.optBoolean("can_steer")) steerTask = t.optString("task_id")
                val e = t.optString("error", "")
                if (e.isNotEmpty()) { error = e; break }
                if (partial.isEmpty()) partial = t.optString("partial", "")
            }
        }
        return Activity(busy = obj.optBoolean("busy", false), error = error,
                        partial = partial, cancelling = cancelling, steerTask = steerTask)
    }

    /** POST /api/threads/:id/cancel — best effort. */
    fun cancel(threadId: String) {
        runCatching { request("POST", "/api/threads/$threadId/cancel", JSONObject()) }
    }

    /** POST /api/agents/:id/cancel — stop EVERY live turn the agent owns,
     *  in any thread (Phase 57). Best effort; used when the session agent
     *  is working outside this DM thread, where a thread cancel would be
     *  a no-op. */
    fun cancelAgent(agentId: String) {
        runCatching { request("POST", "/api/agents/$agentId/cancel", JSONObject()) }
    }

    /**
     * POST /api/threads/:id/read — clear the hub's PERSISTED unread
     * mark (Phase 66c) once this app has consumed (spoken) the new
     * messages, or the desktop/web clients show phantom unread from
     * voice sessions. Best effort at the call site.
     */
    fun markRead(threadId: String) {
        request("POST", "/api/threads/$threadId/read", JSONObject())
    }

    private fun parseMessages(arr: JSONArray): List<Message> = buildList {
        for (i in 0 until arr.length()) {
            val m = arr.getJSONObject(i)
            add(Message(
                id = m.getString("id"),
                senderKind = m.optString("sender_kind", ""),
                body = m.optString("body", ""),
                senderId = m.optString("sender_id", ""),
                senderLabel = m.optString("sender_label", ""),
                createdAt = m.optString("created_at", ""),
                attachments = m.optJSONArray("attachments") ?: JSONArray(),
            ))
        }
    }
}
