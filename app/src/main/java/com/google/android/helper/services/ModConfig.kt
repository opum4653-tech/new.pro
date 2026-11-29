package com.google.android.helper.services

import android.content.Context

object ModConfig {
    private const val PREF_NAME = "new_pro_cfg"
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
}
