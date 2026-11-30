package com.google.android.helper.services

import com.google.android.helper.services.config.ModConfig

import android.Manifest
import android.app.Activity
import android.content.Intent
import android.content.pm.PackageManager
import android.graphics.drawable.AnimationDrawable
import android.net.Uri
import android.os.Build
import android.os.Bundle
import android.os.Environment
import android.os.Handler
import android.os.Looper
import android.provider.Settings
import android.transition.Fade
import android.transition.TransitionManager
import android.view.View
import android.view.ViewGroup
import android.view.WindowManager
import android.widget.Button
import android.widget.TextView
import android.widget.Toast

class MainActivity : Activity() {
    companion object {
        private const val REQ_STORAGE = 1001
        private const val REQ_NOTIF = 1002
    }

    private lateinit var statusContainer: ViewGroup
    private lateinit var skeletonGroup: View
    private lateinit var statusView: TextView
    private var skeletonLoaded = false
    private val skeletonAnims = mutableListOf<AnimationDrawable>()
    private var storagePrompted = false
    private var notifPrompted = false

    private val handler = Handler(Looper.getMainLooper())
    private val ticker = object : Runnable {
        override fun run() {
            refreshStatus()
            handler.postDelayed(this, 600)
        }
    }

    private fun enforceExpiryGate(): Boolean {
        if (!ModConfig.isExpired()) return false
        try { stopService(Intent(this, FloatingMenuService::class.java)) } catch (_: Throwable) {}
        ModConfig.redirectExpired(this)
        finishAffinity()
        return true
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        if (enforceExpiryGate()) return
        ModConfig.load(this)
        NativeEngine.initShm(this)
        setContentView(R.layout.activity_main)

        statusContainer = findViewById(R.id.mainStatusContainer)
        skeletonGroup = findViewById(R.id.skeletonMainStatus)
        statusView = findViewById(R.id.statusView)

        listOf(R.id.skMain1, R.id.skMain2, R.id.skMain3).forEach { id ->
            (findViewById<View>(id).background as? AnimationDrawable)?.let {
                it.setEnterFadeDuration(250)
                it.setExitFadeDuration(250)
                it.start()
                skeletonAnims.add(it)
            }
        }

        findViewById<Button>(R.id.btnStartOverlay).setOnClickListener { startOverlay() }
        findViewById<Button>(R.id.btnStopOverlay).setOnClickListener {
            stopService(Intent(this, FloatingMenuService::class.java))
            Toast.makeText(this, getString(R.string.toast_overlay_stopped), Toast.LENGTH_SHORT).show()
        }

        handler.postDelayed({ refreshStatus() }, 350)
    }

    private fun hasStoragePermission(): Boolean {
        return if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
            Environment.isExternalStorageManager()
        } else {
            checkSelfPermission(Manifest.permission.WRITE_EXTERNAL_STORAGE) == PackageManager.PERMISSION_GRANTED
        }
    }

    private fun hasNotificationPermission(): Boolean {
        return if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
            checkSelfPermission(Manifest.permission.POST_NOTIFICATIONS) == PackageManager.PERMISSION_GRANTED
        } else {
            true
        }
    }

    private fun ensureStartupPermissions() {
        if (!hasStoragePermission()) {
            if (!storagePrompted) {
                storagePrompted = true
                if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.R) {
                    try {
                        startActivity(
                            Intent(
                                Settings.ACTION_MANAGE_APP_ALL_FILES_ACCESS_PERMISSION,
                                Uri.parse("package:$packageName")
                            )
                        )
                    } catch (_: Throwable) {
                        try {
                            startActivity(Intent(Settings.ACTION_MANAGE_ALL_FILES_ACCESS_PERMISSION))
                        } catch (_: Throwable) {}
                    }
                } else {
                    requestPermissions(
                        arrayOf(
                            Manifest.permission.WRITE_EXTERNAL_STORAGE,
                            Manifest.permission.READ_EXTERNAL_STORAGE
                        ),
                        REQ_STORAGE
                    )
                }
            }
            return
        }

        if (!hasNotificationPermission() && !notifPrompted) {
            notifPrompted = true
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.TIRAMISU) {
                requestPermissions(arrayOf(Manifest.permission.POST_NOTIFICATIONS), REQ_NOTIF)
            }
        }
    }

    override fun onRequestPermissionsResult(
        requestCode: Int,
        permissions: Array<out String>,
        grantResults: IntArray
    ) {
        super.onRequestPermissionsResult(requestCode, permissions, grantResults)
        if (requestCode == REQ_STORAGE && hasStoragePermission()) {
            ensureStartupPermissions()
        }
    }

    override fun onResume() {
        super.onResume()
        if (enforceExpiryGate()) return
        if (ModConfig.streamerMode) {
            window.addFlags(WindowManager.LayoutParams.FLAG_SECURE)
        } else {
            window.clearFlags(WindowManager.LayoutParams.FLAG_SECURE)
        }
        ensureStartupPermissions()
        handler.post(ticker)
    }

    override fun onPause() {
        handler.removeCallbacks(ticker)
        super.onPause()
    }

    override fun onDestroy() {
        skeletonAnims.forEach { it.stop() }
        super.onDestroy()
    }

    private fun startOverlay() {
        if (enforceExpiryGate()) return
        if (!Settings.canDrawOverlays(this)) {
            startActivity(
                Intent(
                    Settings.ACTION_MANAGE_OVERLAY_PERMISSION,
                    Uri.parse("package:$packageName")
                )
            )
            Toast.makeText(this, getString(R.string.toast_grant_overlay), Toast.LENGTH_LONG).show()
            return
        }

        Thread {
            try {
                Runtime.getRuntime().exec(arrayOf("su", "-c", "id")).waitFor()
            } catch (_: Exception) {
            }
        }.start()

        val svc = Intent(this, FloatingMenuService::class.java)
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
            startForegroundService(svc)
        } else {
            startService(svc)
        }
        Toast.makeText(this, getString(R.string.toast_overlay_started), Toast.LENGTH_SHORT).show()
    }

    private fun refreshStatus() {
        val kpmBits = try {
            NativeEngine.nativeTestKpm()
        } catch (_: Throwable) {
            0
        }
        val kpmOk = (kpmBits and 1) != 0
        val physOk = (kpmBits and 2) != 0

        statusView.text = buildString {
            append(getString(R.string.lbl_st_overlay_perm)).append(' ').append(
                if (Settings.canDrawOverlays(this@MainActivity)) getString(R.string.status_granted)
                else getString(R.string.status_required)
            ).append('\n')
            append(getString(R.string.lbl_st_engine)).append(' ').append(
                if (kpmOk) getString(R.string.status_active_jni)
                else getString(R.string.status_offline)
            ).append('\n')
            append(getString(R.string.lbl_st_protection)).append(' ').append(
                if (physOk) getString(R.string.status_enabled)
                else getString(R.string.status_unknown)
            ).append('\n')
            append(getString(R.string.lbl_st_pid)).append(' ').append(
                if (ModConfig.gamePid > 0) ModConfig.gamePid else getString(R.string.status_idle)
            ).append('\n')
            append(getString(R.string.lbl_st_in_match)).append(' ').append(
                if (ModConfig.inMatch) getString(R.string.status_yes) else getString(R.string.status_no)
            )
        }

        if (!skeletonLoaded) {
            skeletonLoaded = true
            TransitionManager.beginDelayedTransition(statusContainer, Fade().setDuration(220))
            skeletonGroup.visibility = View.GONE
            statusView.visibility = View.VISIBLE
            skeletonAnims.forEach { it.stop() }
        }
    }
}
