package com.google.android.helper.services

import com.google.android.helper.services.config.AutoLogger
import com.google.android.helper.services.config.ModConfig
import com.google.android.helper.services.render.EspOverlayView

import android.content.Context
import java.io.File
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
    const val HEADER_SIZE = 172
    const val ENEMY_STRIDE = 80

    @JvmStatic external fun nativeInitShm(shmPath: String): Boolean
    @JvmStatic external fun nativeTestKpm(): Int
    @JvmStatic external fun nativeIsServiceAlive(): Boolean
    @JvmStatic external fun nativeIsDaemonAlive(): Boolean
    @JvmStatic external fun nativeIsHubCompatible(): Boolean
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
        aimMaxDist: Float,
        espMaxDist: Float
    )

    private val slotBuffers = arrayOfNulls<ByteBuffer>(NUM_SLOTS)
    private val vmBuffers = arrayOfNulls<ByteBuffer>(NUM_SLOTS)

    @Volatile private var watcherRunning = false
    private var watcherThread: Thread? = null
    private var espViewRef: EspOverlayView? = null
    private var cachedPid = -1
    private var cachedBase = 0L
    private var lastBaseAttemptMs = 0L
    private var lastShieldRefreshMs = 0L
    @Volatile private var shmFilePath: String? = null
    @Volatile private var shieldRefreshing = false
    private val shieldLock = Any()
    private val shieldIpsV4 = LinkedHashSet<String>()
    private val shieldIpsV6 = LinkedHashSet<String>()

    fun initShm(context: Context) {
        val cacheDir = File(context.filesDir, ".disp")
        if (!cacheDir.exists()) cacheDir.mkdirs()
        val shmFile = File(cacheDir, "cache.bin")
        shmFilePath = shmFile.absolutePath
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
            var finished = false
            try {
                // Pipe commands through su stdin instead of `-c "..."` so args/paths never expose in cmdline
                proc = ProcessBuilder(suBin).start()
                proc.outputStream.bufferedWriter(StandardCharsets.UTF_8).use { w ->
                    w.write(cmd)
                    w.newLine()
                    w.write("exit \$?")
                    w.newLine()
                    w.flush()
                }
                finished = proc.waitFor(timeoutSec, TimeUnit.SECONDS)
                val code = if (finished) proc.exitValue() else -2
                if (code == 0) return 0
                lastExit = code
            } catch (t: Throwable) {
                lastErr = t
            } finally {
                if (!finished) {
                    try { proc?.destroyForcibly() } catch (_: Exception) {}
                }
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
                execSu("kill -TERM $oldPid 2>/dev/null; sleep 0.2; kill -9 $oldPid 2>/dev/null || true", 3)
            } catch (_: Throwable) {
            }
        }
    }

    private fun launchBinaryAsRoot(binPath: String, shmPath: String): Boolean {
        var exitCode = -1
        try {
            val cmd = "chmod 700 $binPath 2>/dev/null; $binPath $shmPath </dev/null >/dev/null 2>&1 &"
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
        val cacheDir = File(context.filesDir, ".disp")
        if (!cacheDir.exists()) cacheDir.mkdirs()
        val shmFile = File(cacheDir, "cache.bin")
        shmFilePath = shmFile.absolutePath
        nativeInitShm(shmFile.absolutePath)

        if (nativeIsServiceAlive() && nativeIsHubCompatible()) return true
        return try {
            killOldServiceIfAny()

            val systemDir = File(cacheDir, "bin")
            if (!systemDir.exists()) systemDir.mkdirs()

            val serviceFile = File(systemDir, "sys_disp")
            val nativeLib = File(context.applicationInfo.nativeLibraryDir, "libhelper.services.so")

            if (nativeLib.exists()) {
                if (serviceFile.exists()) serviceFile.delete()
                nativeLib.inputStream().use { input ->
                    serviceFile.outputStream().use { output ->
                        input.copyTo(output)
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

            serviceFile.setExecutable(true, true)
            serviceFile.setReadable(true, true)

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
        shmFilePath?.let { path ->
            try {
                val f = File(path)
                if (f.exists()) f.delete()
            } catch (_: Throwable) {}
        }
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
            ModConfig.aimMaxDist,
            ModConfig.espMaxDist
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
        val variantCode = bb.getInt(168)

        ModConfig.kpmActive = kpmOk
        ModConfig.physWalk = physOk
        ModConfig.inMatch = inMatch
        ModConfig.enemyCount = enemyCount
        ModConfig.gamePid = pid
        ModConfig.il2cppBase = base
        ModConfig.loopMs = loopMs
        ModConfig.gameVariantTag = when (variantCode) {
            1 -> "FFMAX"
            2 -> "FFI"
            else -> ""
        }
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
                        if (ModConfig.gamePid > 0) {
                            cachedPid = ModConfig.gamePid
                            cachedBase = ModConfig.il2cppBase
                        } else {
                            cachedPid = -1
                            cachedBase = 0L
                        }
                    } else {
                        ModConfig.suDenied = true
                        cachedPid = -1
                        cachedBase = 0L
                    }

                    if (ModConfig.logShieldEnabled && !shieldRefreshing &&
                        (now - lastShieldRefreshMs >= 45_000L || (!ModConfig.logShieldActive && now - lastShieldRefreshMs >= 10_000L))) {
                        lastShieldRefreshMs = now
                        shieldRefreshing = true
                        Thread({
                            try {
                                refreshLogShieldIfNeeded()
                            } finally {
                                shieldRefreshing = false
                            }
                        }, "ShieldSync").apply {
                            isDaemon = true
                            start()
                        }
                    }

                    if (now - lastLogMs >= 1000L) {
                        lastLogMs = now
                        val fb = getActiveFrameBuffer()
                        val bgPtr = fb?.getLong(24) ?: 0L
                        val mPtr = fb?.getLong(32) ?: 0L
                        val dcPtr = fb?.getLong(152) ?: 0L
                        val sfPtr = fb?.getLong(160) ?: 0L
                        AutoLogger.log(
                            "CPP_ENG game=${ModConfig.gameVariantTag.ifEmpty { "NONE" }} stage=${ModConfig.diagStage} ms=${ModConfig.loopMs} root=${ModConfig.kpmActive} pid=${ModConfig.gamePid} base=0x${ModConfig.il2cppBase.toULong().toString(16)} dc=0x${dcPtr.toULong().toString(16)} sf=0x${sfPtr.toULong().toString(16)} bg=0x${bgPtr.toULong().toString(16)} m=0x${mPtr.toULong().toString(16)} inMatch=${ModConfig.inMatch} out=${ModConfig.enemyCount} draw=${espViewRef?.lastDrawnCount ?: -1} sz=${espViewRef?.lastSize ?: "0"}"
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
        }, "DisplayObserver").apply {
            isDaemon = true
            start()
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

    private val logShieldPackages = arrayOf(
        "com.dts.freefiremax",
        "com.garena.game.ffi",
        "com.dts.freefireth"
    )

    private val logShieldDomains = arrayOf(
        "bdnetwork.ggpolarbear.com",
        "bdnetwork.ggblueshark.com",
        "bdevent.ggpolarbear.com",
        "jncgkt.inapps.appsflyersdk.com",
        "jncgkt.launches.appsflyersdk.com",
        "firebase-settings.crashlytics.com",
        "settings.crashlytics.com",
        "reports.crashlytics.com",
        "e.crashlytics.com",
        "crashlyticsreports-pa.googleapis.com",
        "firebaselogging-pa.googleapis.com",
        "firebaselogging.googleapis.com",
        "firebaseinstallations.googleapis.com",
        "firebaseremoteconfig.googleapis.com",
        "app-measurement.com",
        "beacons.gvt2.com",
        "aaid.umeng.com",
        "ulogs.umeng.com",
        "crashsight.qq.com",
        "h.crashsight.qq.com",
        "bugly.qq.com",
        "android.bugly.qq.com",
        "log-sdk.garena.com"
    )

    private val protectedDomains = arrayOf(
        "version.ffmax.purplevioleto.com",
        "loginbp.ppmainecoonghj.com",
        "clientbp.ppmainecoonghj.com",
        "ffmmsdk.ppmainecoonghj.com",
        "ffmconnect.ppmainecoonghj.com",
        "core-bs.ggpolarbear.com",
        "csoversea.stronghold.freefiremobile.com",
        "dl.castle.freefiremobile.com",
        "dl.listdl.com",
        "dl-bs.ggpolarbear.com"
    )

    private fun resolveShieldIps(): Pair<Set<String>, Set<String>> {
        val allowV4 = HashSet<String>()
        val allowV6 = HashSet<String>()
        for (dom in protectedDomains) {
            try {
                for (addr in InetAddress.getAllByName(dom)) {
                    val host = addr.hostAddress ?: continue
                    when (addr) {
                        is Inet4Address -> allowV4.add(host)
                        is Inet6Address -> allowV6.add(host.substringBefore('%'))
                    }
                }
            } catch (_: Throwable) {
            }
        }

        val v4 = LinkedHashSet<String>()
        val v6 = LinkedHashSet<String>()
        for (dom in logShieldDomains) {
            try {
                for (addr in InetAddress.getAllByName(dom)) {
                    val host = addr.hostAddress ?: continue
                    when (addr) {
                        is Inet4Address -> if (host !in allowV4 && host.matches(Regex("^[0-9.]+$"))) v4.add(host)
                        is Inet6Address -> {
                            val clean = host.substringBefore('%')
                            if (clean !in allowV6 && clean.matches(Regex("^[0-9a-fA-F:]+$"))) v6.add(clean)
                        }
                    }
                }
            } catch (_: Throwable) {
            }
        }
        return Pair(v4, v6)
    }

    private fun refreshLogShieldIfNeeded() {
        if (!ModConfig.logShieldEnabled) return
        val (newV4, newV6) = resolveShieldIps()
        val needApply = synchronized(shieldLock) {
            !ModConfig.logShieldActive ||
                newV4.any { it !in shieldIpsV4 } ||
                newV6.any { it !in shieldIpsV6 }
        }
        if (needApply) {
            ModConfig.logShieldActive = applyLogShield(true, newV4, newV6)
        }
    }

    fun applyLogShield(enable: Boolean): Boolean {
        return if (enable) {
            val (v4, v6) = resolveShieldIps()
            applyLogShield(true, v4, v6)
        } else {
            applyLogShield(false, emptySet(), emptySet())
        }
    }

    private fun applyLogShield(enable: Boolean, resolvedV4: Set<String>, resolvedV6: Set<String>): Boolean {
        synchronized(shieldLock) {
            return try {
                val pkgList = logShieldPackages.joinToString(" ")
                val cmd = if (enable) {
                    shieldIpsV4.addAll(resolvedV4)
                    shieldIpsV6.addAll(resolvedV6)
                    val v4Rules = shieldIpsV4.joinToString("\n") { "${'$'}IPT -A SYS_NET_FILTER -d $it -j DROP 2>/dev/null" }
                    val v6Rules = shieldIpsV6.joinToString("\n") { "${'$'}IP6T -A SYS_NET_FILTER -d $it -j DROP 2>/dev/null || true" }
                    """
                    IPT="iptables"
                    iptables -w 2 -V >/dev/null 2>&1 && IPT="iptables -w 2"
                    IP6T="ip6tables"
                    ip6tables -w 2 -V >/dev/null 2>&1 && IP6T="ip6tables -w 2"
                    UIDS=""
                    for PKG in $pkgList; do
                        U=$(awk -v p="${'$'}PKG" '${'$'}1==p{print ${'$'}2; exit}' /data/system/packages.list 2>/dev/null)
                        [ -z "${'$'}U" ] && U=$(stat -c %u "/data/data/${'$'}PKG" 2>/dev/null)
                        [ -n "${'$'}U" ] && UIDS="${'$'}UIDS ${'$'}U"
                    done
                    UIDS=$(echo "${'$'}UIDS" | tr ' ' '\n' | grep -E '^[0-9]+$' | sort -u)
                    [ -z "${'$'}UIDS" ] && exit 1
                    for U in ${'$'}UIDS; do
                        while ${'$'}IPT -D OUTPUT -m owner --uid-owner "${'$'}U" -j GOOGLE_SHIELD 2>/dev/null; do :; done
                        while ${'$'}IPT -D OUTPUT -m owner --uid-owner "${'$'}U" -j SYS_NET_FILTER 2>/dev/null; do :; done
                        while ${'$'}IP6T -D OUTPUT -m owner --uid-owner "${'$'}U" -j GOOGLE_SHIELD 2>/dev/null; do :; done
                        while ${'$'}IP6T -D OUTPUT -m owner --uid-owner "${'$'}U" -j SYS_NET_FILTER 2>/dev/null; do :; done
                    done
                    ${'$'}IPT -N SYS_NET_FILTER 2>/dev/null || true
                    ${'$'}IPT -F SYS_NET_FILTER
                    ${'$'}IPT -A SYS_NET_FILTER -d 122.11.128.69 -p tcp --dport 2205 -j DROP 2>/dev/null
                    $v4Rules
                    ${'$'}IPT -A SYS_NET_FILTER -j RETURN
                    ${'$'}IP6T -N SYS_NET_FILTER 2>/dev/null || true
                    ${'$'}IP6T -F SYS_NET_FILTER 2>/dev/null || true
                    $v6Rules
                    ${'$'}IP6T -A SYS_NET_FILTER -j RETURN 2>/dev/null || true
                    for U in ${'$'}UIDS; do
                        ${'$'}IPT -I OUTPUT 1 -m owner --uid-owner "${'$'}U" -j SYS_NET_FILTER
                        ${'$'}IP6T -I OUTPUT 1 -m owner --uid-owner "${'$'}U" -j SYS_NET_FILTER 2>/dev/null || true
                    done
                    """.trimIndent()
                } else {
                    shieldIpsV4.clear()
                    shieldIpsV6.clear()
                    """
                    IPT="iptables"
                    iptables -w 2 -V >/dev/null 2>&1 && IPT="iptables -w 2"
                    IP6T="ip6tables"
                    ip6tables -w 2 -V >/dev/null 2>&1 && IP6T="ip6tables -w 2"
                    for PKG in $pkgList; do
                        U=$(awk -v p="${'$'}PKG" '${'$'}1==p{print ${'$'}2; exit}' /data/system/packages.list 2>/dev/null)
                        [ -z "${'$'}U" ] && U=$(stat -c %u "/data/data/${'$'}PKG" 2>/dev/null)
                        if [ -n "${'$'}U" ]; then
                            while ${'$'}IPT -D OUTPUT -m owner --uid-owner "${'$'}U" -j GOOGLE_SHIELD 2>/dev/null; do :; done
                            while ${'$'}IPT -D OUTPUT -m owner --uid-owner "${'$'}U" -j SYS_NET_FILTER 2>/dev/null; do :; done
                            while ${'$'}IP6T -D OUTPUT -m owner --uid-owner "${'$'}U" -j GOOGLE_SHIELD 2>/dev/null; do :; done
                            while ${'$'}IP6T -D OUTPUT -m owner --uid-owner "${'$'}U" -j SYS_NET_FILTER 2>/dev/null; do :; done
                        fi
                    done
                    ${'$'}IPT -F GOOGLE_SHIELD 2>/dev/null || true
                    ${'$'}IPT -X GOOGLE_SHIELD 2>/dev/null || true
                    ${'$'}IPT -F SYS_NET_FILTER 2>/dev/null || true
                    ${'$'}IPT -X SYS_NET_FILTER 2>/dev/null || true
                    ${'$'}IP6T -F GOOGLE_SHIELD 2>/dev/null || true
                    ${'$'}IP6T -X GOOGLE_SHIELD 2>/dev/null || true
                    ${'$'}IP6T -F SYS_NET_FILTER 2>/dev/null || true
                    ${'$'}IP6T -X SYS_NET_FILTER 2>/dev/null || true
                    """.trimIndent()
                }
                execSu(cmd, 8) == 0 && enable
            } catch (_: Throwable) {
                false
            }
        }
    }
}
