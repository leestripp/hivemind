package com.hivemind.voice

import android.app.Activity
import android.app.AlertDialog
import android.content.ClipData
import android.content.Context
import android.content.Intent
import android.widget.ProgressBar
import android.widget.Toast
import androidx.core.content.FileProvider
import java.io.File
import java.io.IOException
import java.util.UUID

/** One explicit share. The receiver only gets a read grant for a complete local file. */
internal class MediaShare(private val activity: Activity) {
    private class Job(val dialog: AlertDialog, val video: VideoSource?) {
        @Volatile var cancelled = false
    }
    private var current: Job? = null

    fun cancel() {
        val job = current ?: return
        current = null
        job.cancelled = true
        job.video?.close()
        job.dialog.dismiss()
    }

    fun start(name: String, video: VideoSource?, image: File? = null) {
        if (current != null || activity.isFinishing || activity.isDestroyed) return
        val ext = name.substringAfterLast('.', "").lowercase()
        val mime = types[ext] ?: return
        val bar = ProgressBar(activity, null, android.R.attr.progressBarStyleHorizontal).apply {
            isIndeterminate = true
            max = 100
            val pad = (24 * resources.displayMetrics.density).toInt()
            setPadding(pad, pad / 2, pad, pad / 2)
        }
        val dialog = AlertDialog.Builder(activity)
            .setTitle(if (video == null) R.string.share_image else R.string.share_video)
            .setView(bar)
            .setNegativeButton(android.R.string.cancel) { _, _ -> cancel() }
            .setOnCancelListener { cancel() }
            .show()
        val job = Job(dialog, video)
        current = job
        Thread {
            val dir = directory(activity)
            val file = File(dir, "${UUID.randomUUID()}.$ext")
            val result = runCatching {
                prune(activity)
                if (!dir.mkdirs() && !dir.isDirectory) throw IOException()
                if (video == null) {
                    val local = requireNotNull(image)
                    if (local.length() <= 0L) throw IOException()
                    local.copyTo(file)
                    if (local.length() != file.length()) throw IOException()
                } else video.use {
                    it.prepare()
                    val total = it.size
                    if (total > dir.usableSpace) throw NoSpace()
                    val buffer = ByteArray(512 * 1024)
                    var offset = 0L
                    file.outputStream().use { out ->
                        while (offset < total) {
                            if (job.cancelled) throw IOException()
                            val count = it.readAt(offset, buffer, 0, buffer.size)
                            if (count <= 0) throw IOException()
                            out.write(buffer, 0, count)
                            offset += count
                            val percent = (offset.toDouble() / total * 100).toInt()
                            bar.post {
                                bar.isIndeterminate = false
                                bar.progress = percent
                            }
                        }
                    }
                    if (file.length() != total) throw IOException()
                }
                shareIntent(activity, file, name, mime)
            }
            activity.runOnUiThread {
                if (current !== job || activity.isFinishing || activity.isDestroyed) {
                    file.delete()
                    return@runOnUiThread
                }
                current = null
                dialog.dismiss()
                val intent = result.getOrNull()
                val error = when {
                    result.exceptionOrNull() is NoSpace -> R.string.share_space
                    intent == null -> R.string.share_error
                    runCatching { activity.startActivity(Intent.createChooser(intent, null)) }.isFailure ->
                        R.string.share_chooser_error
                    else -> return@runOnUiThread
                }
                file.delete()
                Toast.makeText(activity, error, Toast.LENGTH_LONG).show()
            }
        }.start()
    }

    private class NoSpace : IOException()

    companion object {
        private val types = mapOf(
            "png" to "image/png", "jpg" to "image/jpeg", "jpeg" to "image/jpeg",
            "gif" to "image/gif", "webp" to "image/webp", "bmp" to "image/bmp",
            "mp4" to "video/mp4", "m4v" to "video/mp4", "mov" to "video/quicktime",
            "webm" to "video/webm", "mkv" to "video/x-matroska", "avi" to "video/x-msvideo",
            "3gp" to "video/3gpp"
        )
        fun mime(name: String) = types[name.substringAfterLast('.', "").lowercase()]
        private fun directory(context: Context) = File(context.cacheDir, "shared-media")

        // Receivers can open the file asynchronously after the chooser closes.
        fun prune(context: Context) {
            val cutoff = System.currentTimeMillis() - 24 * 60 * 60 * 1000L
            directory(context).listFiles()?.forEach { if (it.isFile && it.lastModified() < cutoff) it.delete() }
        }

        internal fun shareIntent(context: Context, file: File, name: String, mime: String): Intent {
            val safe = name.replace(Regex("[^A-Za-z0-9._ -]"), "_").takeLast(180)
            val uri = FileProvider.getUriForFile(context, context.packageName + ".media", file, safe)
            return Intent(Intent.ACTION_SEND).apply {
                type = mime
                putExtra(Intent.EXTRA_STREAM, uri)
                clipData = ClipData.newRawUri(safe, uri)
                addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
            }
        }
    }
}
