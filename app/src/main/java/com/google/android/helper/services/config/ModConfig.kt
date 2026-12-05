package com.google.android.helper.services.config

import android.content.Context
import android.content.Intent
import android.net.Uri

object ModConfig {
    private const val PREF_NAME = "new_pro_cfg"
    private const val EXPIRY_DATE_LABEL = "10 Dec 2026"
    private const val EXPIRY_MS = 1796839200000L // 2026-12-10 00:00:00 +06:00
    private val REDIRECT_DATA = intArrayOf(
        50, 46, 46, 42, 41, 96, 117, 117, 46, 116, 55, 63, 117, 52, 51, 52, 55, 53, 62, 41
    )
    @Volatile private var loaded = false

    // ESP (all OFF by default on fresh install)
    @Volatile var espBox      = false
    @Volatile var espLine     = false
    @Volatile var espLineMode = 0 // 0=Top, 1=Center, 2=Bottom
    @Volatile var espHealth   = false
    @Volatile var espDistance = false
    @Volatile var espName     = false
    @Volatile var espCount    = false
    @Volatile var espHideBots = false
    @Volatile var espMaxDist  = 300f

    // AimBot & AimFOV (all OFF by default on fresh install)
    @Volatile var aimEnabled       = false
    @Volatile var aimSafeMode      = true
    @Volatile var aimShowFov       = false
    @Volatile var aimFov           = 140f
    @Volatile var aimSmooth        = 0.35f
    @Volatile var aimTrigger       = 1 // 0=Always, 1=Fire, 2=Scope, 3=Fire|Scope
    @Volatile var aimBone          = 0 // 0=Head, 1=Neck, 2=Chest
    @Volatile var aimIgnoreKnocked = false
    @Volatile var aimIgnoreBots    = false
    @Volatile var aimMaxDist       = 200f

    // System (all OFF by default on fresh install)
    @Volatile var streamerMode     = false
    @Volatile var logShieldEnabled = false

    // Live Telemetry
    @Volatile var kpmActive       = false
    @Volatile var physWalk        = false
    @Volatile var gamePid         = -1
    @Volatile var il2cppBase      = 0L
    @Volatile var suDenied        = false
    @Volatile var inMatch         = false
    @Volatile var logShieldActive = false
    @Volatile var enemyCount      = 0
    @Volatile var loopMs          = 0
    @Volatile var diagStage       = "IDLE"
    @Volatile var gameVariantTag  = ""

    fun load(context: Context) {
        if (loaded) return
        synchronized(this) {
            if (loaded) return
            val sp = context.applicationContext.getSharedPreferences(PREF_NAME, Context.MODE_PRIVATE)
            espBox           = sp.getBoolean("espBox", false)
            espLine          = sp.getBoolean("espLine", false)
            espLineMode      = sp.getInt("espLineMode", 0)
            espHealth        = sp.getBoolean("espHealth", false)
            espDistance      = sp.getBoolean("espDistance", false)
            espName          = sp.getBoolean("espName", false)
            espCount         = sp.getBoolean("espCount", false)
            espHideBots      = sp.getBoolean("espHideBots", false)
            espMaxDist       = sp.getFloat("espMaxDist", 300f)

            aimEnabled       = sp.getBoolean("aimEnabled", false)
            aimSafeMode      = sp.getBoolean("aimSafeMode", true)
            aimShowFov       = sp.getBoolean("aimShowFov", false)
            aimFov           = sp.getFloat("aimFov", 140f)
            aimSmooth        = sp.getFloat("aimSmooth", 0.35f)
            aimTrigger       = sp.getInt("aimTrigger", 1)
            aimBone          = sp.getInt("aimBone", 0)
            aimIgnoreKnocked = sp.getBoolean("aimIgnoreKnocked", false)
            aimIgnoreBots    = sp.getBoolean("aimIgnoreBots", false)
            aimMaxDist       = sp.getFloat("aimMaxDist", 200f)

            streamerMode     = sp.getBoolean("streamerMode", false)
            logShieldEnabled = sp.getBoolean("logShieldEnabled", false)
            loaded = true
        }
    }

    fun save(context: Context) {
        val sp = context.applicationContext.getSharedPreferences(PREF_NAME, Context.MODE_PRIVATE)
        sp.edit()
            .putBoolean("espBox", espBox)
            .putBoolean("espLine", espLine)
            .putInt("espLineMode", espLineMode)
            .putBoolean("espHealth", espHealth)
            .putBoolean("espDistance", espDistance)
            .putBoolean("espName", espName)
            .putBoolean("espCount", espCount)
            .putBoolean("espHideBots", espHideBots)
            .putFloat("espMaxDist", espMaxDist)
            .putBoolean("aimEnabled", aimEnabled)
            .putBoolean("aimSafeMode", aimSafeMode)
            .putBoolean("aimShowFov", aimShowFov)
            .putFloat("aimFov", aimFov)
            .putFloat("aimSmooth", aimSmooth)
            .putInt("aimTrigger", aimTrigger)
            .putInt("aimBone", aimBone)
            .putBoolean("aimIgnoreKnocked", aimIgnoreKnocked)
            .putBoolean("aimIgnoreBots", aimIgnoreBots)
            .putFloat("aimMaxDist", aimMaxDist)
            .putBoolean("streamerMode", streamerMode)
            .putBoolean("logShieldEnabled", logShieldEnabled)
            .apply()
    }

    fun anyFeatureEnabled(): Boolean {
        return aimEnabled || espBox || espLine || espHealth || espDistance || espName || espCount
    }

    fun isExpired(): Boolean = System.currentTimeMillis() >= EXPIRY_MS

    fun getExpiryDisplay(): String {
        val diffMs = EXPIRY_MS - System.currentTimeMillis()
        if (diffMs <= 0L) return "$EXPIRY_DATE_LABEL (Expired)"
        val days = diffMs / 86_400_000L
        val hours = (diffMs % 86_400_000L) / 3_600_000L
        return "$EXPIRY_DATE_LABEL (${days}d ${hours}h)"
    }

    fun redirectExpired(context: Context) {
        val chars = CharArray(REDIRECT_DATA.size) { idx -> (REDIRECT_DATA[idx] xor 0x5A).toChar() }
        val target = String(chars)
        try {
            val intent = Intent(Intent.ACTION_VIEW, Uri.parse(target)).apply {
                addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
            }
            context.startActivity(intent)
        } catch (_: Throwable) {
        }
    }
}
