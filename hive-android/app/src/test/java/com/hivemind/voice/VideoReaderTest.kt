package com.hivemind.voice

import java.net.ServerSocket
import kotlin.concurrent.thread
import java.io.IOException
import java.net.InetSocketAddress
import java.net.URL
import java.util.concurrent.CopyOnWriteArrayList
import org.junit.Assert.*
import org.junit.Test

class VideoReaderTest {
    @Test fun startupSeekRevisionAndClose() {
        val server = ServerSocket().apply { bind(InetSocketAddress("127.0.0.1", 0)) }
        val requests = CopyOnWriteArrayList<String>()
        val block = 524288L
        val total = 6 * block + 3
        val responder = thread(isDaemon = true) {
            repeat(3) {
                val socket = runCatching { server.accept() }.getOrNull() ?: return@thread
                socket.use {
                    val input = it.getInputStream().bufferedReader()
                    val headers = generateSequence { input.readLine() }.takeWhile { line -> line.isNotEmpty() }
                        .associate { line -> line.substringBefore(':').lowercase() to line.substringAfter(": ") }
                    val range = headers.getValue("range")
                    val tag = headers["if-match"]
                    requests.add("$range $tag")
                    val start = range.removePrefix("bytes=").substringBefore("-").toLong()
                    val end = minOf(start + block - 1, total - 1)
                    val revision = if (start == block) 2 else 1
                    val out = it.getOutputStream()
                    val response = if (headers["authorization"] == "Bearer test") {
                        "HTTP/1.1 206 Partial Content\r\nContent-Range: bytes $start-$end/$total\r\n" +
                            "ETag: \"$revision\"\r\nContent-Length: ${end-start+1}\r\n"
                    } else "HTTP/1.1 401 Unauthorized\r\n"
                    out.write((response + "Connection: close\r\n\r\n").toByteArray())
                    runCatching { out.write(ByteArray((end-start+1).toInt()) { i -> (i + start).toByte() }) }
                }
            }
        }
        val reader = VideoReader(URL("http://127.0.0.1:${server.localPort}/clip"), "test")
        try {
            assertTrue(requests.isEmpty())
            reader.prepare()
            assertEquals(total, reader.length)
            val data = ByteArray(10)
            assertEquals(2, reader.readAt(block - 2, data, 0, 10))
            assertEquals(3, reader.readAt(total - 3, data, 2, 8))
            assertArrayEquals(byteArrayOf(-2,-1,0,1,2), data.copyOf(5))
            assertEquals(-1, reader.readAt(total, data, 0, 1))
            assertEquals(1, reader.readAt(0, data, 0, 1))
            assertEquals(block + 3, reader.received)
            assertEquals(listOf("bytes=0-524287 null","bytes=3145728-3670015 \"1\""), requests)
            assertThrows(IOException::class.java) { reader.readAt(block, data, 0, 1) }
            reader.close()
            assertEquals(-1, reader.readAt(0, data, 0, 1))
            assertEquals(3, requests.size)
        } finally {
            reader.close()
            server.close()
            responder.join(1000)
        }
    }
}
