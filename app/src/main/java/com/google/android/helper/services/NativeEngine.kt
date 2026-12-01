package com.google.android.helper.services

import com.google.android.helper.services.config.AutoLogger
import com.google.android.helper.services.config.ModConfig
import com.google.android.helper.services.render.EspOverlayView

import android.content.Context
import java.io.BufferedReader
import java.io.File
import java.io.InputStreamReader
import java.net.Inet4Address
import java.net.Inet6Address
import java.net.InetAddress
import java.nio.ByteBuffer
import java.nio.ByteOrder
import java.nio.charset.StandardCharsets
import java.util.concurrent.TimeUnit

object NativeEngine {
    init {
        System.loadLibrary("helper_services")
    }

    const val NUM_SLOTS = 4
    const val MAX_ENEMIES = 48
    const val HEADER_SIZE = 168
    const val ENEMY_STRIDE = 80

    private const val GAME_PKG = "com.dts.freefiremax"
    private const val GAME_FACADE = 0xAD68E18L
    private const val GAME_FACADE_ALT = 0xAD6DC18L

    @JvmStatic external fun nativeInitShm(shmPath: String): Boolean
    @JvmStatic external fun nativeTestKpm(): Int
    @JvmStatic external fun nativeIsServiceAlive(): Boolean
    @JvmStatic external fun nativeIsDaemonAlive(): Boolean
    @JvmStatic external fun nativeGetServicePid(): Int
    @JvmStatic external fun nativeGetPid(pkg: String): Int
    @JvmStatic external fun nativeReadInt(pid: Int, addr: Long): Int
    @JvmStatic external fun nativeReadLong(pid: Int, addr: Long): Long
    @JvmStatic external fun nativeInit(espOverlayView: EspOverlayView): Boolean
    @JvmStatic external fun nativeShutdown()
    @JvmStatic external fun nativeSetTarget(pid: Int, il2cppBase: Long)
    @JvmStatic external fun nativeGetSlotBuffer(slot: Int): ByteBuffer?
    @JvmStatic external fun nativeGetVmBuffer(slot: Int): ByteBuffer?
    @JvmStatic external fun nativeGetActiveSlot(): Int
    @JvmStatic external fun nativeGetActiveVmSlot(): Int
    @JvmStatic external fun nativeSetScreenSize(w: Int, h: Int)
    @JvmStatic external fun nativeSetConfig(
        espActive: Boolean,
        needHp: Boolean,
        needKnocked: Boolean,
        needName: Boolean,
        aimEnabled: Boolean,
        aimSafeMode: Boolean,
        aimFov: Float,
        aimSmooth: Float,
        aimTrigger: Int,
        aimBone: Int,
        aimIgnoreKnocked: Boolean,
        aimIgnoreBots: Boolean,
        aimMaxDist: Float
    )

    private val slotBuffers = arrayOfNulls<ByteBuffer>(NUM_SLOTS)
    private val vmBuffers = arrayOfNulls<ByteBuffer>(NUM_SLOTS)

    @Volatile private var watcherRunning = false
    private var watcherThread: Thread? = null
    private var espViewRef: EspOverlayView? = null
    private var cachedPid = -1
    private var cachedBase = 0L
    private var lastBaseAttemptMs = 0L

    fun initShm(context: Context) {
        val googleDir = File(context.filesDir, "google")
        if (!googleDir.exists()) googleDir.mkdirs()
        val shmFile = File(googleDir, "google")
        nativeInitShm(shmFile.absolutePath)
    }

    private val suCandidates = arrayOf(
        "su",
        "/system/bin/su",
        "/system/xbin/su",
        "/sbin/su",
        "/debug_ramdisk/su",
        "/vendor/bin/su",
        "/su/bin/su",
        "/data/adb/ksu/bin/su",
        "/data/adb/ap/bin/su"
    )

    private fun execSu(cmd: String, timeoutSec: Long): Int {
        var lastErr: Throwable? = null
        var lastExit = -1
        for (suBin in suCandidates) {
            if (suBin.startsWith("/") && !File(suBin).exists()) continue
            var proc: Process? = null
            try {
                proc = ProcessBuilder(suBin, "-c", cmd).start()
                val finished = proc.waitFor(timeoutSec, TimeUnit.SECONDS)
                val code = if (finished) proc.exitValue() else -2
                if (code == 0) return 0
                lastExit = code
            } catch (t: Throwable) {
                lastErr = t
            } finally {
                try { proc?.outputStream?.close() } catch (_: Exception) {}
                try { proc?.inputStream?.close() } catch (_: Exception) {}
                try { proc?.errorStream?.close() } catch (_: Exception) {}
            }
        }
        if (lastExit == -1 && lastErr != null) throw lastErr
        return lastExit
    }

    fun requestRootAccess(): Boolean {
        return try {
            execSu("id", 10) == 0
        } catch (_: Throwable) {
            false
        }
    }

    private fun killOldServiceIfAny() {
        val oldPid = try { nativeGetServicePid() } catch (_: Throwable) { 0 }
        val myPid = android.os.Process.myPid()
        if (oldPid > 0 && oldPid != myPid) {
            try {
                execSu("kill -9 $oldPid 2>/dev/null || true", 3)
            } catch (_: Throwable) {
            }
        }
    }

    private fun launchBinaryAsRoot(binPath: String, shmPath: String): Boolean {
        var exitCode = -1
        try {
            val cmd = "chmod 755 $binPath 2>/dev/null; $binPath $shmPath </dev/null >/dev/null 2>&1 &"
            exitCode = execSu(cmd, 10)
        } catch (t: Throwable) {
            AutoLogger.log("SU_EXEC_ERR bin=$binPath err=${t.message}")
        }

        for (i in 0 until 25) {
            if (nativeIsServiceAlive()) {
                AutoLogger.log("SERVICE_UP bin=$binPath pid=${nativeGetServicePid()}")
                return true
            }
            Thread.sleep(100)
        }
        AutoLogger.log("SERVICE_FAIL bin=$binPath exit=$exitCode alive=${nativeIsServiceAlive()}")
        return nativeIsServiceAlive()
    }

    fun ensureServiceRunning(context: Context): Boolean {
        val googleDir = File(context.filesDir, "google")
        if (!googleDir.exists()) googleDir.mkdirs()
        val shmFile = File(googleDir, "google")
        nativeInitShm(shmFile.absolutePath)

        if (nativeIsServiceAlive()) return true
        return try {
            killOldServiceIfAny()

            val systemDir = File(googleDir, "system")
            if (!systemDir.exists()) systemDir.mkdirs()

            val serviceFile = File(systemDir, "helper.services")
            val nativeLib = File(context.applicationInfo.nativeLibraryDir, "libhelper.services.so")

            if (nativeLib.exists()) {
                if (!serviceFile.exists() || serviceFile.length() != nativeLib.length()) {
                    if (serviceFile.exists()) serviceFile.delete()
                    nativeLib.inputStream().use { input ->
                        serviceFile.outputStream().use { output ->
                            input.copyTo(output)
                        }
                    }
                }
            } else if (!serviceFile.exists()) {
                try {
                    context.assets.open("helper.services").use { input ->
                        serviceFile.outputStream().use { output ->
                            input.copyTo(output)
                        }
                    }
                } catch (_: Exception) {}
            }

            serviceFile.setExecutable(true, false)
            serviceFile.setReadable(true, false)

            val shmPath = shmFile.absolutePath
            if (launchBinaryAsRoot(serviceFile.absolutePath, shmPath)) {
                return true
            }
            // Fallback for strict SELinux ROMs blocking app_data_file exec: execute from nativeLibraryDir
            if (nativeLib.exists() && launchBinaryAsRoot(nativeLib.absolutePath, shmPath)) {
                return true
            }
            false
        } catch (t: Throwable) {
            AutoLogger.log("SERVICE_START_ERR: ${t.message}")
            false
        }
    }

    fun ensureDaemonRunning(context: Context): Boolean = ensureServiceRunning(context)

    fun start(context: Context, espView: EspOverlayView): Boolean {
        val alive = ensureServiceRunning(context)
        if (!alive) {
            ModConfig.suDenied = true
            return false
        }
        ModConfig.suDenied = false
        start(espView)
        return true
    }

    fun start(espView: EspOverlayView) {
        espViewRef = espView
        for (i in 0 until NUM_SLOTS) {
            slotBuffers[i] = nativeGetSlotBuffer(i)?.order(ByteOrder.LITTLE_ENDIAN)
            vmBuffers[i] = nativeGetVmBuffer(i)?.order(ByteOrder.LITTLE_ENDIAN)
        }
        if (espView.width > 0 && espView.height > 0) {
            nativeSetScreenSize(espView.width, espView.height)
        }
        syncConfig()
        nativeInit(espView)
        startTargetWatcher()
    }

    fun stop() {
        watcherRunning = false
        watcherThread?.interrupt()
        watcherThread = null
        nativeShutdown()
        killOldServiceIfAny()
        cachedPid = -1
        cachedBase = 0L
    }

    fun syncConfig() {
        val espActive = ModConfig.espBox || ModConfig.espLine || ModConfig.espHealth ||
                ModConfig.espDistance || ModConfig.espName || ModConfig.espCount
        nativeSetConfig(
            espActive,
            ModConfig.espHealth || ModConfig.aimEnabled,
            ModConfig.espBox || ModConfig.aimEnabled,
            ModConfig.espName,
            ModConfig.aimEnabled,
            ModConfig.aimSafeMode,
            ModConfig.aimFov,
            ModConfig.aimSmooth,
            ModConfig.aimTrigger,
            ModConfig.aimBone,
            ModConfig.aimIgnoreKnocked,
            ModConfig.aimIgnoreBots,
            ModConfig.aimMaxDist
        )
    }

    fun getActiveFrameBuffer(): ByteBuffer? {
        val idx = nativeGetActiveSlot()
        return if (idx in 0 until NUM_SLOTS) slotBuffers[idx] else null
    }

    fun getActiveVmBuffer(): ByteBuffer? {
        val idx = nativeGetActiveVmSlot()
        return if (idx in 0 until NUM_SLOTS) vmBuffers[idx] else null
    }

    fun refreshTelemetryFromActiveSlot() {
        val serviceLive = try { nativeIsServiceAlive() } catch (_: Throwable) { false }
        val bb = getActiveFrameBuffer()
        if (bb == null) {
            ModConfig.kpmActive = serviceLive
            ModConfig.physWalk = serviceLive
            return
        }
        val kpmOk = (bb.get(4) != 0.toByte()) || serviceLive
        val physOk = (bb.get(5) != 0.toByte()) || serviceLive
        val inMatch = bb.get(6) != 0.toByte()
        val diagCode = bb.get(9).toInt() and 0xFF
        val enemyCount = bb.getShort(10).toInt() and 0xFFFF
        val pid = bb.getInt(12)
        val base = bb.getLong(16)
        val loopMs = bb.getInt(148)

        ModConfig.kpmActive = kpmOk
        ModConfig.physWalk = physOk
        ModConfig.inMatch = inMatch
        ModConfig.enemyCount = enemyCount
        ModConfig.gamePid = pid
        ModConfig.il2cppBase = base
        ModConfig.loopMs = loopMs
        ModConfig.diagStage = when (diagCode) {
            0 -> "IDLE"
            1 -> "NO_ROOT"
            2 -> "NO_PID"
            3 -> "NO_BASE"
            4 -> "NO_CHAIN"
            5 -> "NO_LP"
            6 -> "NO_DICT"
            7 -> "NO_VM"
            8 -> "OK($enemyCount)"
            else -> "?"
        }
    }

    private fun startTargetWatcher() {
        if (watcherRunning) return
        watcherRunning = true
        watcherThread = Thread({
            var lastLogMs = 0L
            while (watcherRunning) {
                val now = System.currentTimeMillis()
                try {
                    refreshTelemetryFromActiveSlot()
                    val alive = nativeIsServiceAlive()
                    if (alive) {
                        ModConfig.suDenied = false
                        if (ModConfig.gamePid <= 0) {
                            val suPid = resolvePidSu(GAME_PKG)
                            if (suPid > 0) {
                                cachedPid = suPid
                                nativeSetTarget(suPid, 0L)
                            }
                        } else {
                            cachedPid = ModConfig.gamePid
                            cachedBase = ModConfig.il2cppBase
                        }
                    } else {
                        ModConfig.suDenied = true
                        cachedPid = -1
                        cachedBase = 0L
                    }

                    if (now - lastLogMs >= 1000L) {
                        lastLogMs = now
                        val fb = getActiveFrameBuffer()
                        val bgPtr = fb?.getLong(24) ?: 0L
                        val mPtr = fb?.getLong(32) ?: 0L
                        val dcPtr = fb?.getLong(152) ?: 0L
                        val sfPtr = fb?.getLong(160) ?: 0L
                        AutoLogger.log(
                            "CPP_ENG stage=${ModConfig.diagStage} ms=${ModConfig.loopMs} root=${ModConfig.kpmActive} pid=${ModConfig.gamePid} base=0x${ModConfig.il2cppBase.toULong().toString(16)} dc=0x${dcPtr.toULong().toString(16)} sf=0x${sfPtr.toULong().toString(16)} bg=0x${bgPtr.toULong().toString(16)} m=0x${mPtr.toULong().toString(16)} inMatch=${ModConfig.inMatch} out=${ModConfig.enemyCount} draw=${espViewRef?.lastDrawnCount ?: -1} sz=${espViewRef?.lastSize ?: "0"}"
                        )
                    }
                } catch (_: Throwable) {
                }

                try {
                    Thread.sleep(1000L)
                } catch (_: InterruptedException) {
                    break
                }
            }
        }, "new-target-watcher").apply {
            isDaemon = true
            start()
        }
    }

    private fun resolvePidSu(pkg: String): Int {
        for (suBin in suCandidates) {
            if (suBin.startsWith("/") && !File(suBin).exists()) continue
            var proc: Process? = null
            try {
                proc = ProcessBuilder(suBin, "-c", "pidof $pkg || ps -A -o PID,NAME 2>/dev/null || ps -A").start()
                val reader = BufferedReader(InputStreamReader(proc.inputStream))
                var found = -1
                while (true) {
                    val line = reader.readLine() ?: break
                    val trimmed = line.trim()
                    val directPid = trimmed.toIntOrNull()
                    if (directPid != null && directPid > 0) {
                        found = directPid
                        break
                    }
                    if (!trimmed.endsWith(" $pkg") && !trimmed.endsWith("\t$pkg")) continue
                    val parts = trimmed.split(' ', '\t')
                    for (part in parts) {
                        if (part.isEmpty()) continue
                        val p = part.toIntOrNull()
                        if (p != null && p > 0) {
                            found = p
                            break
                        }
                    }
                    if (found > 0) break
                }
                reader.close()
                proc.waitFor(3, TimeUnit.SECONDS)
                if (found > 0) return found
            } catch (_: Throwable) {
            } finally {
                try { proc?.outputStream?.close() } catch (_: Exception) {}
                try { proc?.inputStream?.close() } catch (_: Exception) {}
                try { proc?.errorStream?.close() } catch (_: Exception) {}
            }
        }
        return -1
    }

    private fun resolveModuleBase(pid: Int, moduleName: String): Long {
        if (pid <= 0) return 0L
        return try {
            val cmd = "grep '$moduleName' /proc/$pid/maps"
            val proc = Runtime.getRuntime().exec(arrayOf("su", "-c", cmd))
            val reader = BufferedReader(InputStreamReader(proc.inputStream))
            val allLines = reader.readLines()
            reader.close()
            proc.waitFor()

            val elfCands = ArrayList<Long>()
            var firstMatch = 0L
            for (line in allLines) {
                val dash = line.indexOf('-')
                if (dash <= 0) continue
                val start = line.substring(0, dash).trim().toLongOrNull(16) ?: continue
                if (firstMatch == 0L) firstMatch = start
                if (!line.contains(" r") || !line.contains("p ")) continue
                val magic = nativeReadInt(pid, start)
                if (magic == 0x464C457F && !elfCands.contains(start)) {
                    elfCands.add(start)
                }
            }
            for (cand in elfCands) {
                if (nativeReadLong(pid, cand + GAME_FACADE) > 0x10000000L) return cand
                if (nativeReadLong(pid, cand + GAME_FACADE_ALT) > 0x10000000L) return cand
            }
            if (elfCands.isNotEmpty()) return elfCands[0]
            firstMatch
        } catch (_: Exception) {
            0L
        }
    }

    fun readAsciiName(bb: ByteBuffer, offset: Int, maxLen: Int): String {
        var n = 0
        val tmp = ByteArray(maxLen)
        while (n < maxLen) {
            val b = bb.get(offset + n)
            if (b == 0.toByte()) break
            tmp[n++] = b
        }
        return if (n == 0) "" else String(tmp, 0, n, StandardCharsets.US_ASCII)
    }

    private val logShieldDomains = arrayOf(
        "bdnetwork.ggpolarbear.com",
        "bdnetwork.ggblueshark.com",
        "bdevent.ggpolarbear.com",
        "jncgkt.inapps.appsflyersdk.com",
        "jncgkt.launches.appsflyersdk.com",
        "firebase-settings.crashlytics.com",
        "crashlyticsreports-pa.googleapis.com",
        "firebaselogging-pa.googleapis.com",
        "firebaselogging.googleapis.com",
        "app-measurement.com",
        "aaid.umeng.com",
        "ulogs.umeng.com"
    )

    fun applyLogShield(enable: Boolean): Boolean {
        return try {
            val cmd = if (enable) {
                val v4 = LinkedHashSet<String>()
                val v6 = LinkedHashSet<String>()
                for (dom in logShieldDomains) {
                    try {
                        for (addr in InetAddress.getAllByName(dom)) {
                            val host = addr.hostAddress ?: continue
                            when (addr) {
                                is Inet4Address -> v4.add(host)
                                is Inet6Address -> v6.add(host.substringBefore('%'))
                            }
                        }
                    } catch (_: Exception) {
                    }
                }
                val v4Rules = v4.joinToString("\n") { "iptables -A GOOGLE_SHIELD -d $it -j DROP 2>/dev/null" }
                val v6Rules = v6.joinToString("\n") { "ip6tables -A GOOGLE_SHIELD -d $it -j DROP 2>/dev/null" }
                """
                UID=$(awk '/^com\.dts\.freefiremax[[:space:]]/{print ${'$'}2; exit}' /data/system/packages.list)
                [ -z "${'$'}UID" ] && UID=$(stat -c %u /data/data/com.dts.freefiremax 2>/dev/null)
                [ -z "${'$'}UID" ] && exit 1
                iptables -D OUTPUT -m owner --uid-owner "${'$'}UID" -j GOOGLE_SHIELD 2>/dev/null || true
                iptables -N GOOGLE_SHIELD 2>/dev/null || true
                iptables -F GOOGLE_SHIELD
                iptables -A GOOGLE_SHIELD -d 122.11.128.69 -p tcp --dport 2205 -j DROP 2>/dev/null
                $v4Rules
                iptables -A GOOGLE_SHIELD -j RETURN
                iptables -I OUTPUT 1 -m owner --uid-owner "${'$'}UID" -j GOOGLE_SHIELD
                ip6tables -D OUTPUT -m owner --uid-owner "${'$'}UID" -j GOOGLE_SHIELD 2>/dev/null || true
                ip6tables -N GOOGLE_SHIELD 2>/dev/null || true
                ip6tables -F GOOGLE_SHIELD
                $v6Rules
                ip6tables -A GOOGLE_SHIELD -j RETURN
                ip6tables -I OUTPUT 1 -m owner --uid-owner "${'$'}UID" -j GOOGLE_SHIELD 2>/dev/null || true
                """.trimIndent()
            } else {
                """
                UID=$(awk '/^com\.dts\.freefiremax[[:space:]]/{print ${'$'}2; exit}' /data/system/packages.list)
                [ -n "${'$'}UID" ] && iptables -D OUTPUT -m owner --uid-owner "${'$'}UID" -j GOOGLE_SHIELD 2>/dev/null || true
                [ -n "${'$'}UID" ] && ip6tables -D OUTPUT -m owner --uid-owner "${'$'}UID" -j GOOGLE_SHIELD 2>/dev/null || true
                iptables -F GOOGLE_SHIELD 2>/dev/null || true
                iptables -X GOOGLE_SHIELD 2>/dev/null || true
                ip6tables -F GOOGLE_SHIELD 2>/dev/null || true
                ip6tables -X GOOGLE_SHIELD 2>/dev/null || true
                """.trimIndent()
            }
            execSu(cmd, 5) == 0 && enable
        } catch (_: Throwable) {
            false
        }
    }
}
