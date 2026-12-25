package com.google.android.helper.services.render

import com.google.android.helper.services.NativeEngine
import com.google.android.helper.services.R
import com.google.android.helper.services.config.ModConfig

import android.content.Context
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.graphics.RectF
import android.graphics.Typeface
import android.view.View
import kotlin.math.abs
import kotlin.math.max
import kotlin.math.min

class EspOverlayView(context: Context) : View(context) {

    private val colorFov = context.getColor(R.color.esp_fov)
    private val colorLine = context.getColor(R.color.esp_line)
    private val colorKnocked = context.getColor(R.color.esp_enemy_knocked)
    private val colorBot = context.getColor(R.color.esp_enemy_bot)
    private val colorVisible = context.getColor(R.color.esp_enemy_visible)
    private val colorOccluded = context.getColor(R.color.esp_enemy_occluded)
    private val colorDangerStroke = context.getColor(R.color.esp_count_danger_stroke)
    private val colorDangerText = context.getColor(R.color.esp_count_danger_text)
    private val colorSafeStroke = context.getColor(R.color.esp_count_safe_stroke)
    private val colorSafeText = context.getColor(R.color.esp_count_safe_text)

    private val boxPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.STROKE
        strokeWidth = 2.6f
    }
    private val linePaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.STROKE
        strokeWidth = 2.0f
    }
    private val fovPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.STROKE
        strokeWidth = 2.0f
        color = colorFov
    }
    private val hpBgPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.FILL
        color = context.getColor(R.color.esp_hp_bg)
    }
    private val hpFillPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.FILL
    }
    private val textPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        color = context.getColor(R.color.esp_text)
        textSize = 26f
        textAlign = Paint.Align.CENTER
        typeface = Typeface.create(Typeface.SANS_SERIF, Typeface.BOLD)
    }
    private val textStroke = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        color = context.getColor(R.color.esp_text_stroke)
        textSize = 26f
        textAlign = Paint.Align.CENTER
        typeface = Typeface.create(Typeface.SANS_SERIF, Typeface.BOLD)
        style = Paint.Style.STROKE
        strokeWidth = 4.5f
    }
    private val pillBgPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.FILL
        color = context.getColor(R.color.esp_pill_bg)
    }
    private val pillStroke = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.STROKE
        strokeWidth = 2.2f
    }
    private val countText = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        textSize = 30f
        textAlign = Paint.Align.CENTER
        typeface = Typeface.create(Typeface.SANS_SERIF, Typeface.BOLD)
    }

    private val pillRect = RectF()
    private val headXY = FloatArray(2)
    private val toeXY = FloatArray(2)
    private val vm = FloatArray(16)

    @Volatile var lastDrawnCount = 0
    @Volatile var lastSize = "0x0"

    // Called from C++ engine threads via Pure JNI
    @Suppress("unused")
    fun onEngineTick() {
        postInvalidateOnAnimation()
    }

    override fun onSizeChanged(w: Int, h: Int, oldw: Int, oldh: Int) {
        super.onSizeChanged(w, h, oldw, oldh)
        if (w > 0 && h > 0) {
            NativeEngine.nativeSetScreenSize(w, h)
        }
    }

    override fun onDraw(canvas: Canvas) {
        super.onDraw(canvas)
        val w = width
        val h = height
        if (w <= 0 || h <= 0) return
        lastSize = "${w}x${h}"

        val cx = w * 0.5f
        val cy = h * 0.5f

        if (ModConfig.aimEnabled && ModConfig.aimShowFov) {
            fovPaint.color = colorFov
            canvas.drawCircle(cx, cy, ModConfig.aimFov, fovPaint)
        }

        val bb = NativeEngine.getActiveFrameBuffer() ?: return
        val inMatch = bb.get(6) != 0.toByte()
        if (!inMatch) return

        val vmBuf = NativeEngine.getActiveVmBuffer()
        if (vmBuf != null) {
            var sum = 0f
            for (i in 0 until 16) {
                val v = vmBuf.getFloat(i * 4)
                vm[i] = v
                sum += abs(v)
            }
            if (sum < 0.01f) {
                for (i in 0 until 16) vm[i] = bb.getFloat(56 + i * 4)
            }
        } else {
            for (i in 0 until 16) vm[i] = bb.getFloat(56 + i * 4)
        }

        val enemyCount = (bb.getShort(10).toInt() and 0xFFFF).coerceAtMost(NativeEngine.MAX_ENEMIES)
        var drawnEnemies = 0

        for (i in 0 until enemyCount) {
            val base = NativeEngine.HEADER_SIZE + i * NativeEngine.ENEMY_STRIDE
            val headX = bb.getFloat(base)
            val headY = bb.getFloat(base + 4)
            val headZ = bb.getFloat(base + 8)
            val toeX = bb.getFloat(base + 12)
            val toeY = bb.getFloat(base + 16)
            val toeZ = bb.getFloat(base + 20)
            val dist = bb.getFloat(base + 24)
            if (dist > ModConfig.espMaxDist) continue

            val hp = bb.getInt(base + 28)
            val maxHp = bb.getInt(base + 32)
            val isBot = bb.get(base + 36) != 0.toByte()
            val isKnocked = bb.get(base + 37) != 0.toByte()
            val isVisible = bb.get(base + 38) != 0.toByte()
            val hpValid = bb.get(base + 39) != 0.toByte()

            if (ModConfig.espHideBots && isBot) continue
            if (!isVisible) continue

            val headOk = QuaternionMath.worldToScreen(vm, headX, headY + 0.18f, headZ, w, h, headXY)
            if (!headOk) continue

            val toeOk = QuaternionMath.worldToScreen(vm, toeX, toeY - 0.08f, toeZ, w, h, toeXY)
            if (!toeOk) {
                if (headXY[0] < 0f || headXY[0] > w.toFloat() || headXY[1] < 0f || headXY[1] > h.toFloat()) {
                    continue
                }
                val clipW = (vm[3] * headX + vm[7] * (headY + 0.18f) + vm[11] * headZ + vm[15]).coerceAtLeast(0.1f)
                val estH = ((h * 0.5f) * abs(vm[5]) * 1.8f / clipW).coerceIn(16f, h.toFloat())
                toeXY[0] = headXY[0]
                toeXY[1] = headXY[1] + estH
            }

            val topY = min(headXY[1], toeXY[1])
            val botY = max(headXY[1], toeXY[1])
            val boxH = max(14f, botY - topY)
            val boxW = boxH * 0.52f
            val centerX = (headXY[0] + toeXY[0]) * 0.5f
            val left = centerX - boxW * 0.5f
            val right = centerX + boxW * 0.5f

            if (right < 0f || left > w.toFloat() || botY < 0f || topY > h.toFloat()) {
                continue
            }
            drawnEnemies++

            val primaryColor = when {
                isKnocked -> colorKnocked
                isBot -> colorBot
                isVisible -> colorVisible
                else -> colorOccluded
            }

            if (ModConfig.espLine) {
                linePaint.color = colorLine
                val startY: Float
                val endY: Float
                when (ModConfig.espLineMode) {
                    1 -> { startY = cy; endY = topY }
                    2 -> { startY = h.toFloat(); endY = botY }
                    else -> { startY = 0f; endY = topY }
                }
                canvas.drawLine(cx, startY, centerX, endY, linePaint)
            }

            if (ModConfig.espBox) {
                boxPaint.color = primaryColor
                canvas.drawRect(left, topY, right, botY, boxPaint)
            }

            if (ModConfig.espHealth && hpValid && maxHp > 0) {
                val frac = (hp.toFloat() / maxHp.toFloat()).coerceIn(0f, 1f)
                val barW = 6f
                val barLeft = left - barW - 5f
                val barRight = left - 5f
                canvas.drawRect(barLeft - 1f, topY - 1f, barRight + 1f, botY + 1f, hpBgPaint)

                val r = (255 * (1f - frac)).toInt()
                val g = (255 * frac).toInt()
                hpFillPaint.color = Color.rgb(r, g, 40)
                val fillTop = botY - boxH * frac
                canvas.drawRect(barLeft, fillTop, barRight, botY, hpFillPaint)
            }

            if (ModConfig.espName || ModConfig.espDistance) {
                val eName = if (ModConfig.espName) NativeEngine.readAsciiName(bb, base + 40, 32) else ""
                val label = buildString {
                    if (ModConfig.espName) {
                        if (isBot) append("[BOT] ")
                        append(if (eName.isEmpty()) "Enemy" else eName)
                    }
                    if (ModConfig.espDistance) {
                        if (isNotEmpty()) append(' ')
                        append(dist.toInt()).append('m')
                    }
                }
                val ty = topY - 10f
                canvas.drawText(label, centerX, ty, textStroke)
                canvas.drawText(label, centerX, ty, textPaint)
            }
        }
        lastDrawnCount = drawnEnemies

        if (ModConfig.espCount) {
            val badge = if (drawnEnemies > 0) "ENEMIES: $drawnEnemies" else "CLEAR"
            val pw = 220f
            val ph = 50f
            val py = 28f
            pillRect.set(cx - pw * 0.5f, py, cx + pw * 0.5f, py + ph)
            pillStroke.color = if (drawnEnemies > 0) colorDangerStroke else colorSafeStroke
            countText.color = if (drawnEnemies > 0) colorDangerText else colorSafeText
            canvas.drawRoundRect(pillRect, 25f, 25f, pillBgPaint)
            canvas.drawRoundRect(pillRect, 25f, 25f, pillStroke)
            canvas.drawText(badge, cx, py + 34f, countText)
        }
    }
}
