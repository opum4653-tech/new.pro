package com.google.android.helper.services

import com.google.android.helper.services.config.AutoLogger
import com.google.android.helper.services.config.ModConfig
import com.google.android.helper.services.render.EspOverlayView

import android.animation.ValueAnimator
import android.annotation.SuppressLint
import android.app.NotificationChannel
import android.app.NotificationManager
import android.app.Service
import android.content.Intent
import android.content.pm.ServiceInfo
import android.content.res.Configuration
import android.graphics.LinearGradient
import android.graphics.Matrix
import android.graphics.PixelFormat
import android.graphics.Shader
import android.os.Build
import android.os.Handler
import android.os.IBinder
import android.os.Looper
import android.transition.AutoTransition
import android.transition.Fade
import android.transition.TransitionManager
import android.view.ContextThemeWrapper
import android.view.Gravity
import android.view.LayoutInflater
import android.view.MotionEvent
import android.view.View
import android.view.ViewGroup
import android.view.WindowManager
import android.view.animation.AccelerateDecelerateInterpolator
import android.view.animation.AnimationUtils
import android.widget.Button
import android.widget.ImageButton
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.SeekBar
import android.widget.Switch
import android.widget.TextView
import android.widget.Toast
import kotlin.math.abs

class FloatingMenuService : Service() {
    companion object {
        private const val CHANNEL_ID = "new_overlay_svc"
    }

    private var colorActiveAccent = 0
    private var colorInactiveText = 0

    private lateinit var wm: WindowManager
    private lateinit var espView: EspOverlayView
    private lateinit var floatIconView: View
    private lateinit var menuCardView: View

    private lateinit var espParams: WindowManager.LayoutParams
    private lateinit var iconParams: WindowManager.LayoutParams
    private lateinit var menuParams: WindowManager.LayoutParams

    private var sysStatusSummaryText: TextView? = null
    private var headerTitleView: TextView? = null
    private var headerAnimator: ValueAnimator? = null
    private var resizeAnimator: ValueAnimator? = null
    private var contentFrame: ViewGroup? = null
    private var statusPanelGroup: ViewGroup? = null
    private var menuRootGroup: ViewGroup? = null
    private var sidebarRailView: View? = null
    private var btnMasterStart: Button? = null
    private var layoutStartProgress: View? = null
    @Volatile private var engineStarted = false
    @Volatile private var engineStarting = false

    private lateinit var tabViews: Array<LinearLayout>
    private lateinit var tabIcons: Array<ImageView>
    private lateinit var tabLabels: Array<TextView>
    private lateinit var panelViews: Array<View>

    private var currentTab = 0
    @Volatile private var viewsAttached = false

    private val uiHandler = Handler(Looper.getMainLooper())
    private val statusTicker = object : Runnable {
        override fun run() {
            refreshStatusText()
            uiHandler.postDelayed(this, 500)
        }
    }

    override fun onCreate() {
        super.onCreate()
        ModConfig.load(this)
        startForegroundNotification()
        if (ModConfig.isExpired()) {
            ModConfig.redirectExpired(this)
            stopSelf()
            return
        }
        NativeEngine.initShm(this)

        colorActiveAccent = getColor(R.color.accent_orange)
        colorInactiveText = getColor(R.color.text_muted)

        wm = getSystemService(WINDOW_SERVICE) as WindowManager
        espView = EspOverlayView(this)

        val themedCtx = ContextThemeWrapper(this, android.R.style.Theme_DeviceDefault_NoActionBar)
        val inflater = LayoutInflater.from(themedCtx)

        addEspWindow()
        addFloatingIconWindow(inflater)
        addMenuWindow(inflater)
        viewsAttached = true

        uiHandler.post(statusTicker)
    }

    override fun onStartCommand(intent: Intent?, flags: Int, startId: Int): Int = START_STICKY

    override fun onDestroy() {
        viewsAttached = false
        uiHandler.removeCallbacks(statusTicker)
        headerAnimator?.cancel()
        headerAnimator = null
        resizeAnimator?.cancel()
        resizeAnimator = null
        if (engineStarted) {
            try { NativeEngine.stop() } catch (_: Throwable) {}
        }
        if (ModConfig.logShieldActive || ModConfig.logShieldEnabled) {
            Thread { NativeEngine.applyLogShield(false) }.start()
        }
        if (::espView.isInitialized) removeViewSafe(espView)
        if (::floatIconView.isInitialized) removeViewSafe(floatIconView)
        if (::menuCardView.isInitialized) removeViewSafe(menuCardView)
        super.onDestroy()
    }

    override fun onBind(intent: Intent?): IBinder? = null

    override fun onConfigurationChanged(newConfig: Configuration) {
        super.onConfigurationChanged(newConfig)
        if (!viewsAttached) return
        applyResponsiveMenuBounds(recenter = false, animateResize = true)
        if (::iconParams.isInitialized && ::floatIconView.isInitialized) {
            val dm = resources.displayMetrics
            val maxX = (dm.widthPixels - iconParams.width).coerceAtLeast(0)
            val maxY = (dm.heightPixels - iconParams.height).coerceAtLeast(0)
            iconParams.x = iconParams.x.coerceIn(0, maxX)
            iconParams.y = iconParams.y.coerceIn(0, maxY)
            try { wm.updateViewLayout(floatIconView, iconParams) } catch (_: Exception) {}
        }
    }

    private fun startForegroundNotification() {
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
            val ch = NotificationChannel(
                CHANNEL_ID, "Display Service", NotificationManager.IMPORTANCE_LOW
            )
            getSystemService(NotificationManager::class.java)?.createNotificationChannel(ch)
        }
        val nb = if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
            android.app.Notification.Builder(this, CHANNEL_ID)
        } else {
            @Suppress("DEPRECATION")
            android.app.Notification.Builder(this)
        }
        val n = nb
            .setContentTitle("Display Helper")
            .setContentText(getString(R.string.notif_text))
            .setSmallIcon(android.R.drawable.ic_menu_compass)
            .build()
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.UPSIDE_DOWN_CAKE) {
            startForeground(101, n, ServiceInfo.FOREGROUND_SERVICE_TYPE_SPECIAL_USE)
        } else {
            startForeground(101, n)
        }
    }

    private fun overlayType(): Int {
        return if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
            WindowManager.LayoutParams.TYPE_APPLICATION_OVERLAY
        } else {
            @Suppress("DEPRECATION")
            WindowManager.LayoutParams.TYPE_PHONE
        }
    }

    private fun secureFlag(): Int =
        if (ModConfig.streamerMode) WindowManager.LayoutParams.FLAG_SECURE else 0

    private fun addEspWindow() {
        espParams = WindowManager.LayoutParams(
            WindowManager.LayoutParams.MATCH_PARENT,
            WindowManager.LayoutParams.MATCH_PARENT,
            overlayType(),
            WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE
                    or WindowManager.LayoutParams.FLAG_NOT_TOUCHABLE
                    or WindowManager.LayoutParams.FLAG_LAYOUT_IN_SCREEN
                    or WindowManager.LayoutParams.FLAG_LAYOUT_NO_LIMITS
                    or secureFlag(),
            PixelFormat.TRANSLUCENT
        ).apply {
            title = "ScreenDecorOverlay"
            alpha = 0.78f // Keep below Android 12+ 0.80 obscuring touch threshold
        }
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.P) {
            espParams.layoutInDisplayCutoutMode =
                WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES
        }
        wm.addView(espView, espParams)
    }

    @SuppressLint("ClickableViewAccessibility")
    private fun addFloatingIconWindow(inflater: LayoutInflater) {
        val btn = inflater.inflate(R.layout.overlay_float_icon, null)
        val size = dp(48)
        iconParams = WindowManager.LayoutParams(
            size, size,
            overlayType(),
            WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE or secureFlag(),
            PixelFormat.TRANSLUCENT
        ).apply {
            title = "AssistBubble"
            gravity = Gravity.TOP or Gravity.START
            x = dp(24)
            y = dp(120)
        }

        btn.setOnTouchListener(object : View.OnTouchListener {
            private var startX = 0
            private var startY = 0
            private var touchX = 0f
            private var touchY = 0f
            private var moved = false

            override fun onTouch(v: View, event: MotionEvent): Boolean {
                when (event.actionMasked) {
                    MotionEvent.ACTION_DOWN -> {
                        startX = iconParams.x
                        startY = iconParams.y
                        touchX = event.rawX
                        touchY = event.rawY
                        moved = false
                        return true
                    }
                    MotionEvent.ACTION_MOVE -> {
                        val dm = resources.displayMetrics
                        val maxX = (dm.widthPixels - iconParams.width).coerceAtLeast(0)
                        val maxY = (dm.heightPixels - iconParams.height).coerceAtLeast(0)
                        val dx = (event.rawX - touchX).toInt()
                        val dy = (event.rawY - touchY).toInt()
                        if (abs(dx) > 8 || abs(dy) > 8) moved = true
                        iconParams.x = (startX + dx).coerceIn(0, maxX)
                        iconParams.y = (startY + dy).coerceIn(0, maxY)
                        if (viewsAttached) wm.updateViewLayout(floatIconView, iconParams)
                        return true
                    }
                    MotionEvent.ACTION_UP -> {
                        if (!moved) toggleMenu()
                        return true
                    }
                }
                return false
            }
        })

        floatIconView = btn
        wm.addView(floatIconView, iconParams)
    }

    @SuppressLint("ClickableViewAccessibility")
    private fun addMenuWindow(inflater: LayoutInflater) {
        val root = inflater.inflate(R.layout.overlay_menu, null)

        val header = root.findViewById<View>(R.id.menuHeader)
        val closeBtn = root.findViewById<ImageButton>(R.id.btnCloseMenu)
        headerTitleView = root.findViewById(R.id.tvHeaderTitle)
        sysStatusSummaryText = root.findViewById(R.id.tvSysStatusSummary)
        contentFrame = root.findViewById(R.id.contentFrame)
        statusPanelGroup = root.findViewById(R.id.panelStatus)
        menuRootGroup = root.findViewById(R.id.menuRoot)
        sidebarRailView = root.findViewById(R.id.sidebarRail)
        btnMasterStart = root.findViewById(R.id.btnMasterStart)
        layoutStartProgress = root.findViewById(R.id.layoutStartProgress)

        closeBtn.setOnClickListener { toggleMenu() }

        header.setOnTouchListener(object : View.OnTouchListener {
            private var startX = 0
            private var startY = 0
            private var touchX = 0f
            private var touchY = 0f

            override fun onTouch(v: View, event: MotionEvent): Boolean {
                when (event.actionMasked) {
                    MotionEvent.ACTION_DOWN -> {
                        startX = menuParams.x
                        startY = menuParams.y
                        touchX = event.rawX
                        touchY = event.rawY
                        return true
                    }
                    MotionEvent.ACTION_MOVE -> {
                        val dm = resources.displayMetrics
                        val maxX = (dm.widthPixels - menuParams.width).coerceAtLeast(0)
                        val maxY = (dm.heightPixels - menuParams.height).coerceAtLeast(0)
                        menuParams.x = (startX + (event.rawX - touchX).toInt()).coerceIn(0, maxX)
                        menuParams.y = (startY + (event.rawY - touchY).toInt()).coerceIn(0, maxY)
                        if (viewsAttached) wm.updateViewLayout(menuCardView, menuParams)
                        return true
                    }
                }
                return false
            }
        })

        tabViews = arrayOf(
            root.findViewById(R.id.tabStatus),
            root.findViewById(R.id.tabEsp),
            root.findViewById(R.id.tabAim),
            root.findViewById(R.id.tabSys)
        )
        tabIcons = arrayOf(
            root.findViewById(R.id.iconTabStatus),
            root.findViewById(R.id.iconTabEsp),
            root.findViewById(R.id.iconTabAim),
            root.findViewById(R.id.iconTabSys)
        )
        tabLabels = arrayOf(
            root.findViewById(R.id.labelTabStatus),
            root.findViewById(R.id.labelTabEsp),
            root.findViewById(R.id.labelTabAim),
            root.findViewById(R.id.labelTabSys)
        )
        panelViews = arrayOf(
            root.findViewById(R.id.panelStatus),
            root.findViewById(R.id.panelEsp),
            root.findViewById(R.id.panelAim),
            root.findViewById(R.id.panelSys)
        )

        tabViews.forEachIndexed { idx, tab ->
            tab.setOnClickListener { selectTab(idx) }
        }

        bindControls(root)
        selectTab(0)
        setupHeaderReflexAnimation()

        menuParams = WindowManager.LayoutParams(
            dp(320), dp(248),
            overlayType(),
            WindowManager.LayoutParams.FLAG_NOT_FOCUSABLE or secureFlag(),
            PixelFormat.TRANSLUCENT
        ).apply {
            title = "SystemDialog"
            gravity = Gravity.TOP or Gravity.START
            windowAnimations = android.R.style.Animation_Dialog
        }
        applyResponsiveMenuBounds(recenter = true)

        root.visibility = View.GONE
        menuCardView = root
        wm.addView(menuCardView, menuParams)
    }

    private fun setupHeaderReflexAnimation() {
        val tv = headerTitleView ?: return
        val cDeep = getColor(R.color.accent_purple_deep)
        val cBright = getColor(R.color.accent_purple_light)
        val cFlash = getColor(R.color.white)
        val colors = intArrayOf(cDeep, cBright, cFlash, cBright, cDeep)
        val positions = floatArrayOf(0f, 0.28f, 0.50f, 0.72f, 1f)
        val shader = LinearGradient(0f, 0f, 200f, 32f, colors, positions, Shader.TileMode.MIRROR)
        val matrix = Matrix()
        tv.paint.shader = shader

        headerAnimator = ValueAnimator.ofFloat(0f, 1f).apply {
            duration = 3000L
            repeatCount = ValueAnimator.INFINITE
            repeatMode = ValueAnimator.REVERSE
            interpolator = AccelerateDecelerateInterpolator()
            addUpdateListener { anim ->
                val f = anim.animatedValue as Float
                val w = (tv.width.takeIf { it > 0 } ?: 200).toFloat()
                val h = (tv.height.takeIf { it > 0 } ?: 32).toFloat()
                val dx = (f * 2f - 1f) * w
                val dy = kotlin.math.sin(f * Math.PI).toFloat() * (h * 0.65f)
                matrix.setTranslate(dx, dy)
                shader.setLocalMatrix(matrix)
                tv.invalidate()
            }
        }
    }

    private fun applyResponsiveMenuBounds(recenter: Boolean, animateResize: Boolean = false) {
        if (!::menuParams.isInitialized) return
        val dm = resources.displayMetrics
        val sw = dm.widthPixels
        val sh = dm.heightPixels
        val isLandscape = resources.configuration.orientation == Configuration.ORIENTATION_LANDSCAPE || sw >= sh

        val baseDim = minOf(sw, sh)
        val baseW = (baseDim * 0.76f).toInt().coerceIn(dp(240), dp(280))
        val baseH = (baseDim * 0.66f).toInt().coerceIn(dp(224), dp(268)).coerceAtMost(sh - dp(20))

        val targetW = if (isLandscape) {
            (baseW * 1.50f).toInt().coerceIn(dp(340), dp(410)).coerceAtMost(sw - dp(32))
        } else {
            baseW.coerceAtMost(sw - dp(20))
        }
        val targetH = baseH

        val maxX = (sw - targetW).coerceAtLeast(0)
        val maxY = (sh - targetH).coerceAtLeast(0)
        val targetX = if (recenter) {
            ((sw - targetW) / 2).coerceIn(0, maxX)
        } else {
            menuParams.x.coerceIn(0, maxX)
        }
        val targetY = if (recenter) {
            if (isLandscape) ((sh - targetH) / 2).coerceIn(0, maxY) else dp(72).coerceIn(0, maxY)
        } else {
            menuParams.y.coerceIn(0, maxY)
        }

        resizeAnimator?.cancel()
        if (animateResize && ::menuCardView.isInitialized && menuCardView.visibility == View.VISIBLE) {
            val startW = menuParams.width
            menuParams.height = targetH
            menuParams.x = targetX
            menuParams.y = targetY
            contentFrame?.let {
                TransitionManager.endTransitions(it)
                TransitionManager.beginDelayedTransition(it, Fade(Fade.IN).setDuration(220))
            }
            applyPanelOrientation(isLandscape)

            resizeAnimator = ValueAnimator.ofInt(startW, targetW).apply {
                duration = 240L
                interpolator = AnimationUtils.loadInterpolator(
                    this@FloatingMenuService, android.R.interpolator.fast_out_slow_in
                )
                addUpdateListener { anim ->
                    if (!viewsAttached) return@addUpdateListener
                    menuParams.width = anim.animatedValue as Int
                    val curMaxX = (sw - menuParams.width).coerceAtLeast(0)
                    menuParams.x = targetX.coerceIn(0, curMaxX)
                    try { wm.updateViewLayout(menuCardView, menuParams) } catch (_: Exception) {}
                }
                start()
            }
        } else {
            menuParams.width = targetW
            menuParams.height = targetH
            menuParams.x = targetX
            menuParams.y = targetY
            applyPanelOrientation(isLandscape)
            if (viewsAttached && ::menuCardView.isInitialized) {
                try { wm.updateViewLayout(menuCardView, menuParams) } catch (_: Exception) {}
            }
        }
    }

    private fun applyPanelOrientation(isLandscape: Boolean) {
        val root = if (::menuCardView.isInitialized) menuCardView else menuRootGroup ?: return
        applyTabOrientation(
            root, isLandscape,
            R.id.espSingleScroll, R.id.espSingleInner,
            R.id.espDualRow, R.id.espDualLeft, R.id.espDualRight,
            R.id.espSlidersList, R.id.espSwitchesList
        )
        applyTabOrientation(
            root, isLandscape,
            R.id.aimSingleScroll, R.id.aimSingleInner,
            R.id.aimDualRow, R.id.aimDualLeft, R.id.aimDualRight,
            R.id.aimSlidersList, R.id.aimSwitchesList
        )
        applyTabOrientation(
            root, isLandscape,
            R.id.sysSingleScroll, R.id.sysSingleInner,
            R.id.sysDualRow, R.id.sysDualLeft, R.id.sysDualRight,
            R.id.sysSlidersList, R.id.sysSwitchesList
        )
    }

    private fun applyTabOrientation(
        root: View,
        isLandscape: Boolean,
        singleScrollId: Int,
        singleInnerId: Int,
        dualRowId: Int,
        dualLeftId: Int,
        dualRightId: Int,
        slidersId: Int,
        switchesId: Int
    ) {
        val singleScroll = root.findViewById<View>(singleScrollId) ?: return
        val singleInner = root.findViewById<ViewGroup>(singleInnerId) ?: return
        val dualRow = root.findViewById<View>(dualRowId) ?: return
        val dualLeft = root.findViewById<ViewGroup>(dualLeftId) ?: return
        val dualRight = root.findViewById<ViewGroup>(dualRightId) ?: return
        val sliders = root.findViewById<View>(slidersId) ?: return
        val switches = root.findViewById<View>(switchesId) ?: return

        (sliders.parent as? ViewGroup)?.removeView(sliders)
        (switches.parent as? ViewGroup)?.removeView(switches)

        if (isLandscape) {
            singleScroll.visibility = View.GONE
            dualRow.visibility = View.VISIBLE
            dualLeft.addView(switches)
            dualRight.addView(sliders)
        } else {
            dualRow.visibility = View.GONE
            singleScroll.visibility = View.VISIBLE
            singleInner.addView(switches)
            singleInner.addView(sliders)
        }
    }

    private fun selectTab(idx: Int, animate: Boolean = true) {
        currentTab = idx
        if (animate) {
            contentFrame?.let {
                TransitionManager.endTransitions(it)
                TransitionManager.beginDelayedTransition(it, Fade(Fade.IN).setDuration(150))
            }
        }
        for (i in tabViews.indices) {
            val active = (i == idx)
            if (active) {
                tabViews[i].setBackgroundResource(R.drawable.bg_sidebar_item_active)
                tabIcons[i].setColorFilter(colorActiveAccent)
                tabLabels[i].setTextColor(colorActiveAccent)
                panelViews[i].visibility = View.VISIBLE
            } else {
                tabViews[i].background = null
                tabIcons[i].setColorFilter(colorInactiveText)
                tabLabels[i].setTextColor(colorInactiveText)
                panelViews[i].visibility = View.GONE
            }
        }
        if (idx == 3) refreshStatusText()
    }

    private fun bindControls(root: View) {
        // Master START button
        btnMasterStart?.setOnClickListener { startEngineFromMasterButton() }

        // ESP tab
        bindSwitch(root, R.id.swEspBox, ModConfig.espBox) { ModConfig.espBox = it; NativeEngine.syncConfig() }
        bindSwitch(root, R.id.swEspLine, ModConfig.espLine) { ModConfig.espLine = it; NativeEngine.syncConfig() }
        bindCycleButton(
            root, R.id.btnLineAnchor, getString(R.string.lbl_line_anchor),
            arrayOf(getString(R.string.anchor_top), getString(R.string.anchor_center), getString(R.string.anchor_bottom)),
            ModConfig.espLineMode
        ) {
            ModConfig.espLineMode = it
        }
        bindSwitch(root, R.id.swEspHealth, ModConfig.espHealth) { ModConfig.espHealth = it; NativeEngine.syncConfig() }
        bindSwitch(root, R.id.swEspDist, ModConfig.espDistance) { ModConfig.espDistance = it; NativeEngine.syncConfig() }
        bindSwitch(root, R.id.swEspName, ModConfig.espName) { ModConfig.espName = it; NativeEngine.syncConfig() }
        bindSwitch(root, R.id.swEspCount, ModConfig.espCount) { ModConfig.espCount = it; NativeEngine.syncConfig() }
        bindSwitch(root, R.id.swShowBots, ModConfig.espHideBots) { ModConfig.espHideBots = it }
        bindSeekBar(root, R.id.sbEspMaxDist, R.id.tvEspMaxDist, getString(R.string.lbl_esp_max_dist), "m", 50, 400, ModConfig.espMaxDist.toInt()) {
            ModConfig.espMaxDist = it.toFloat(); NativeEngine.syncConfig()
        }

        // AIM tab
        bindSwitch(root, R.id.swAimEnable, ModConfig.aimEnabled) { ModConfig.aimEnabled = it; NativeEngine.syncConfig() }
        bindSwitch(root, R.id.swAimSafeMode, ModConfig.aimSafeMode) { ModConfig.aimSafeMode = it; NativeEngine.syncConfig() }
        bindSwitch(root, R.id.swAimShowFov, ModConfig.aimShowFov) { ModConfig.aimShowFov = it }
        bindSeekBar(root, R.id.sbAimFov, R.id.tvAimFov, getString(R.string.lbl_aim_fov), "", 40, 360, ModConfig.aimFov.toInt()) {
            ModConfig.aimFov = it.toFloat(); NativeEngine.syncConfig()
        }
        bindSeekBar(root, R.id.sbAimSmooth, R.id.tvAimSmooth, getString(R.string.lbl_aim_smooth), "%", 10, 100, (ModConfig.aimSmooth * 100f).toInt()) {
            ModConfig.aimSmooth = it / 100f; NativeEngine.syncConfig()
        }
        bindCycleButton(
            root, R.id.btnAimTrigger, getString(R.string.lbl_aim_trigger),
            arrayOf(getString(R.string.trigger_always), getString(R.string.trigger_fire), getString(R.string.trigger_scope), getString(R.string.trigger_fire_scope)),
            ModConfig.aimTrigger
        ) {
            ModConfig.aimTrigger = it; NativeEngine.syncConfig()
        }
        bindCycleButton(
            root, R.id.btnAimBone, getString(R.string.lbl_aim_bone),
            arrayOf(getString(R.string.bone_head), getString(R.string.bone_neck), getString(R.string.bone_chest)),
            ModConfig.aimBone
        ) {
            ModConfig.aimBone = it; NativeEngine.syncConfig()
        }
        bindSwitch(root, R.id.swAimIgnoreKnocked, ModConfig.aimIgnoreKnocked) { ModConfig.aimIgnoreKnocked = it; NativeEngine.syncConfig() }
        bindSwitch(root, R.id.swAimIgnoreBots, ModConfig.aimIgnoreBots) { ModConfig.aimIgnoreBots = it; NativeEngine.syncConfig() }
        bindSeekBar(root, R.id.sbAimMaxDist, R.id.tvAimMaxDist, getString(R.string.lbl_aim_max_dist), "m", 50, 300, ModConfig.aimMaxDist.toInt()) {
            ModConfig.aimMaxDist = it.toFloat(); NativeEngine.syncConfig()
        }

        // SYS tab
        bindSwitch(root, R.id.swStreamerMode, ModConfig.streamerMode) { enable ->
            ModConfig.streamerMode = enable
            applyStreamerMode(enable)
        }
        bindSwitch(root, R.id.swLogShield, ModConfig.logShieldEnabled) { enable ->
            ModConfig.logShieldEnabled = enable
            Thread {
                ModConfig.logShieldActive = NativeEngine.applyLogShield(enable)
            }.start()
        }
        root.findViewById<Button>(R.id.btnExitOverlay).setOnClickListener { stopSelf() }
    }

    private fun startEngineFromMasterButton() {
        if (ModConfig.isExpired()) {
            ModConfig.redirectExpired(this)
            stopSelf()
            return
        }
        if (engineStarted || engineStarting) return
        engineStarting = true

        statusPanelGroup?.let {
            TransitionManager.beginDelayedTransition(it, Fade().setDuration(180))
        }
        btnMasterStart?.visibility = View.GONE
        layoutStartProgress?.visibility = View.VISIBLE

        Thread({
            var ok = false
            try {
                AutoLogger.ensureStarted()
                ok = NativeEngine.start(this@FloatingMenuService, espView)
                val kpmBits = NativeEngine.nativeTestKpm()
                val serviceAlive = NativeEngine.nativeIsServiceAlive()
                ModConfig.kpmActive = (kpmBits and 1) != 0 || serviceAlive
                ModConfig.physWalk = (kpmBits and 2) != 0 || serviceAlive
                if (ok) {
                    if (ModConfig.logShieldEnabled) {
                        Thread {
                            ModConfig.logShieldActive = NativeEngine.applyLogShield(true)
                        }.start()
                    }
                    Thread.sleep(300)
                }
            } catch (t: Throwable) {
                try { AutoLogger.log("MASTER_START_ERR ${t.javaClass.simpleName}: ${t.message}") } catch (_: Throwable) {}
            }

            uiHandler.post {
                engineStarting = false
                if (!viewsAttached) return@post
                if (ok) {
                    engineStarted = true
                    statusPanelGroup?.let { TransitionManager.endTransitions(it) }
                    contentFrame?.let { TransitionManager.endTransitions(it) }
                    menuRootGroup?.let {
                        TransitionManager.endTransitions(it)
                        TransitionManager.beginDelayedTransition(it, Fade(Fade.IN).setDuration(220))
                    }
                    layoutStartProgress?.visibility = View.GONE
                    tabViews[0].visibility = View.GONE
                    panelViews[0].visibility = View.GONE
                    sidebarRailView?.visibility = View.VISIBLE
                    tabViews[1].visibility = View.VISIBLE
                    tabViews[2].visibility = View.VISIBLE
                    tabViews[3].visibility = View.VISIBLE
                    selectTab(1, animate = false)
                    refreshStatusText()
                } else {
                    statusPanelGroup?.let {
                        TransitionManager.beginDelayedTransition(it, Fade().setDuration(180))
                    }
                    layoutStartProgress?.visibility = View.GONE
                    btnMasterStart?.visibility = View.VISIBLE
                    refreshStatusText()
                    Toast.makeText(this@FloatingMenuService, "Root permission required (SU DENIED)", Toast.LENGTH_LONG).show()
                }
            }
        }, "new-master-start").start()
    }

    private fun bindSwitch(root: View, id: Int, initial: Boolean, onChanged: (Boolean) -> Unit) {
        val sw = root.findViewById<Switch>(id)
        sw.switchMinWidth = dp(42)
        sw.thumbTextPadding = 0
        sw.showText = false
        sw.isChecked = initial
        sw.setOnCheckedChangeListener { _, isChecked ->
            onChanged(isChecked)
            ModConfig.save(this)
        }
    }

    private fun bindSeekBar(
        root: View,
        sbId: Int,
        tvId: Int,
        label: String,
        unit: String,
        min: Int,
        max: Int,
        initial: Int,
        onChange: (Int) -> Unit
    ) {
        val tv = root.findViewById<TextView>(tvId)
        val sb = root.findViewById<SeekBar>(sbId)
        val clamped = initial.coerceIn(min, max)
        tv.text = "$label: $clamped$unit"
        sb.max = max - min
        sb.progress = clamped - min
        sb.setOnSeekBarChangeListener(object : SeekBar.OnSeekBarChangeListener {
            override fun onProgressChanged(seekBar: SeekBar, progress: Int, fromUser: Boolean) {
                val v = min + progress
                tv.text = "$label: $v$unit"
                onChange(v)
            }
            override fun onStartTrackingTouch(seekBar: SeekBar) {}
            override fun onStopTrackingTouch(seekBar: SeekBar) {
                ModConfig.save(this@FloatingMenuService)
            }
        })
    }

    private fun bindCycleButton(
        root: View,
        btnId: Int,
        label: String,
        options: Array<String>,
        initialIdx: Int,
        onSelect: (Int) -> Unit
    ) {
        val btn = root.findViewById<Button>(btnId)
        var idx = initialIdx.coerceIn(0, options.lastIndex)
        btn.text = "$label: ${options[idx]}"
        btn.setOnClickListener {
            idx = (idx + 1) % options.size
            btn.text = "$label: ${options[idx]}"
            onSelect(idx)
            ModConfig.save(this)
        }
    }

    private fun applyStreamerMode(enable: Boolean) {
        if (!viewsAttached) return
        val updateFlag = { lp: WindowManager.LayoutParams, v: View ->
            if (enable) lp.flags = lp.flags or WindowManager.LayoutParams.FLAG_SECURE
            else lp.flags = lp.flags and WindowManager.LayoutParams.FLAG_SECURE.inv()
            try { wm.updateViewLayout(v, lp) } catch (_: Exception) {}
        }
        if (::espParams.isInitialized && ::espView.isInitialized) updateFlag(espParams, espView)
        if (::iconParams.isInitialized && ::floatIconView.isInitialized) updateFlag(iconParams, floatIconView)
        if (::menuParams.isInitialized && ::menuCardView.isInitialized) updateFlag(menuParams, menuCardView)
    }

    private fun toggleMenu() {
        val show = menuCardView.visibility != View.VISIBLE
        val dm = resources.displayMetrics
        if (show) {
            val maxX = (dm.widthPixels - menuParams.width).coerceAtLeast(0)
            val maxY = (dm.heightPixels - menuParams.height).coerceAtLeast(0)
            menuParams.x = iconParams.x.coerceIn(0, maxX)
            menuParams.y = iconParams.y.coerceIn(0, maxY)
            if (viewsAttached) try { wm.updateViewLayout(menuCardView, menuParams) } catch (_: Exception) {}

            floatIconView.visibility = View.GONE
            menuCardView.visibility = View.VISIBLE
            menuCardView.startAnimation(AnimationUtils.loadAnimation(this, android.R.anim.fade_in))
            if (headerAnimator?.isStarted != true) headerAnimator?.start()
            else headerAnimator?.resume()
            uiHandler.removeCallbacks(statusTicker)
            uiHandler.post(statusTicker)
        } else {
            uiHandler.removeCallbacks(statusTicker)
            headerAnimator?.pause()
            val maxX = (dm.widthPixels - iconParams.width).coerceAtLeast(0)
            val maxY = (dm.heightPixels - iconParams.height).coerceAtLeast(0)
            iconParams.x = menuParams.x.coerceIn(0, maxX)
            iconParams.y = menuParams.y.coerceIn(0, maxY)
            if (viewsAttached) try { wm.updateViewLayout(floatIconView, iconParams) } catch (_: Exception) {}

            menuCardView.visibility = View.GONE
            floatIconView.visibility = View.VISIBLE
            floatIconView.startAnimation(AnimationUtils.loadAnimation(this, android.R.anim.fade_in))
        }
    }

    private fun refreshStatusText() {
        if (ModConfig.isExpired()) {
            ModConfig.redirectExpired(this)
            stopSelf()
            return
        }
        val sysTv = sysStatusSummaryText ?: return
        NativeEngine.refreshTelemetryFromActiveSlot()
        sysTv.text = buildString {
            append(getString(R.string.lbl_st_brand)).append(' ').append(getString(R.string.brand_title)).append('\n')
            append(getString(R.string.lbl_st_expiry)).append(' ').append(ModConfig.getExpiryDisplay()).append('\n')
            append(getString(R.string.lbl_st_engine)).append(' ').append(if (ModConfig.kpmActive) getString(R.string.status_active) else getString(R.string.status_offline)).append('\n')
            append(getString(R.string.lbl_st_protection)).append(' ').append(if (ModConfig.physWalk) getString(R.string.status_enabled) else getString(R.string.status_unknown)).append('\n')
            append(getString(R.string.lbl_st_pid)).append(' ').append(if (ModConfig.gamePid > 0) ModConfig.gamePid else getString(R.string.status_waiting))
            if (ModConfig.gamePid > 0 && ModConfig.gameVariantTag.isNotEmpty()) append(" [").append(ModConfig.gameVariantTag).append(']')
            if (ModConfig.suDenied) append(" (GRANT SU!)")
            append('\n')
            append(getString(R.string.lbl_st_in_match)).append(' ').append(if (ModConfig.inMatch) getString(R.string.status_yes) else getString(R.string.status_lobby))
            append(" [").append(ModConfig.diagStage).append("]\n")
            append(getString(R.string.lbl_st_enemies)).append(' ').append(ModConfig.enemyCount).append(" (").append(ModConfig.loopMs).append("ms)\n")
            append(getString(R.string.lbl_st_shield)).append(' ').append(if (ModConfig.logShieldActive) getString(R.string.status_active) else getString(R.string.status_off))
        }
    }

    private fun removeViewSafe(v: View?) {
        if (v == null) return
        try {
            wm.removeViewImmediate(v)
        } catch (_: Exception) {
        }
    }

    private fun dp(v: Int): Int = Math.round(v * resources.displayMetrics.density)
}
