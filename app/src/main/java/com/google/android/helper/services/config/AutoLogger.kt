package com.google.android.helper.services.config

import java.io.File
import java.io.FileOutputStream
import java.text.SimpleDateFormat
import java.util.Date
import java.util.Locale
import java.util.concurrent.LinkedBlockingQueue

object AutoLogger {
    private const val LOG_PATH = "/sdcard/Download/newpromod.txt"
    private val queue = LinkedBlockingQueue<String>(256)
    private val fmt = SimpleDateFormat("HH:mm:ss", Locale.US)

    @Volatile private var started = false
    private var suProc: Process? = null

    fun ensureStarted() {
        if (started) return
        synchronized(this) {
            if (started) return
            started = true
            Thread({ writerLoop() }, "new-auto-logger").apply {
                isDaemon = true
                start()
            }
            log("LOGGER_INIT build=v2.0-cpp-jni path=$LOG_PATH")
        }
    }

    fun log(msg: String) {
        ensureStarted()
        val ts = fmt.format(Date())
        queue.offer("[$ts] $msg")
    }

    private fun writerLoop() {
        val sb = StringBuilder()
        while (true) {
            try {
                val first = queue.take()
                sb.setLength(0)
                sb.append(first).append('\n')
                var drained = 0
                while (drained < 32) {
                    val next = queue.poll() ?: break
                    sb.append(next).append('\n')
                    drained++
                }
                writeText(sb.toString())
            } catch (_: InterruptedException) {
                break
            } catch (_: Throwable) {
            }
        }
    }

    private val suCandidates = arrayOf(
        "su", "/system/bin/su", "/system/xbin/su", "/sbin/su",
        "/debug_ramdisk/su", "/vendor/bin/su", "/su/bin/su",
        "/data/adb/ksu/bin/su", "/data/adb/ap/bin/su"
    )

    private fun openSuProcess(): Process? {
        for (bin in suCandidates) {
            if (bin.startsWith("/") && !File(bin).exists()) continue
            try {
                return ProcessBuilder(bin).start()
            } catch (_: Exception) {
            }
        }
        return null
    }

    private fun writeText(text: String) {
        try {
            FileOutputStream(File(LOG_PATH), true).use { fos ->
                fos.write(text.toByteArray(Charsets.UTF_8))
                fos.flush()
            }
            return
        } catch (_: Exception) {
        }

        try {
            if (suProc == null) {
                suProc = openSuProcess()
            }
            val os = suProc?.outputStream ?: return
            val escaped = text.replace("'", "'\\''")
            val cmd = "printf '%s' '$escaped' >> $LOG_PATH\n"
            os.write(cmd.toByteArray(Charsets.UTF_8))
            os.flush()
        } catch (_: Exception) {
            suProc = null
        }
    }
}
