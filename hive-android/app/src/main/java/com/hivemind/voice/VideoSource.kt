package com.hivemind.voice

import android.media.MediaDataSource
import java.io.IOException
import java.net.HttpURLConnection
import java.net.URL

/** One player, four 512 KiB blocks. No media URL or credentials leave the app. */
internal class VideoSource(endpoint: URL, key: String) : MediaDataSource() {
    private val reader = VideoReader(endpoint, key)
    val received get() = reader.received
    fun prepare() = reader.prepare()
    override fun getSize() = reader.length
    override fun readAt(position: Long, buffer: ByteArray, offset: Int, size: Int) =
        reader.readAt(position, buffer, offset, size)
    override fun close() = reader.close()
}

internal class VideoReader(private val endpoint: URL, private val key: String) {
    private companion object { const val BLOCK = 512L * 1024 }
    private val blocks = LinkedHashMap<Long, ByteArray>(4, 0.75f, true)
    private var revision: String? = null
    @Volatile var length = -1L
        private set
    @Volatile private var closed = false
    @Volatile private var pending: HttpURLConnection? = null
    @Volatile var received = 0L
        private set

    // Call off the UI thread before handing the source to MediaPlayer.
    @Synchronized fun prepare() { block(0) }

    private fun block(start: Long): ByteArray {
        if (closed) throw IOException("Playback closed")
        blocks[start]?.let { return it }
        val end = start + (BLOCK - 1)
        val conn = endpoint.openConnection() as HttpURLConnection
        pending = conn
        try {
            if (closed) throw IOException("Playback closed")
            conn.instanceFollowRedirects = false
            conn.useCaches = false
            conn.connectTimeout = 6000
            conn.readTimeout = 16000
            conn.setRequestProperty("Authorization", "Bearer $key")
            conn.setRequestProperty("Range", "bytes=$start-$end")
            conn.setRequestProperty("Accept-Encoding", "identity")
            revision?.let { conn.setRequestProperty("If-Match", it) }
            if (conn.responseCode != 206) throw IOException("Video HTTP ${conn.responseCode}")
            val range = conn.getHeaderField("Content-Range").orEmpty()
            val total = range.substringAfterLast('/').toLongOrNull() ?: throw IOException("Missing video size")
            val tag = conn.getHeaderField("ETag")
            val last = minOf(end, total - 1)
            if (total <= start || (length >= 0 && length != total) || tag.isNullOrEmpty() ||
                (revision != null && revision != tag) || range != "bytes $start-$last/$total")
                throw IOException("Video changed or invalid range")
            val bytes = ByteArray((last - start + 1).toInt())
            java.io.DataInputStream(conn.inputStream).use { it.readFully(bytes) }
            length = total
            revision = tag
            received += bytes.size
            if (blocks.size >= 4) blocks.remove(blocks.keys.first())
            blocks[start] = bytes
            return bytes
        } finally {
            conn.disconnect()
            pending = null
        }
    }

    @Synchronized fun readAt(position: Long, buffer: ByteArray, offset: Int, size: Int): Int {
        if (size == 0) return 0
        if (position < 0 || position >= length || closed) return -1
        val start = position / BLOCK * BLOCK
        val bytes = block(start)
        val skip = (position - start).toInt()
        val n = minOf(size, bytes.size - skip)
        bytes.copyInto(buffer, offset, skip, skip + n)
        return n
    }

    fun close() {
        closed = true
        pending?.let { connection ->
            // This can run on the UI thread while a decoder read is blocked.
            Thread { runCatching { connection.disconnect() } }.start()
        }
    }
}
