package com.mertkaradag.stepviewer.photocad

import android.content.Context
import android.graphics.Canvas
import android.graphics.DashPathEffect
import android.graphics.Paint
import android.graphics.RectF
import android.view.View
import kotlin.math.hypot
import kotlin.math.min

/** Kamera önizlemesinin üstü: para dairesi, parça çerçevesi, su terazisi. Koordinatlar 0..1. */
class GuideOverlay(context: Context) : View(context) {
    /** Kılavuz daire: merkez genişlik / yükseklik oranı, yarıçap kısa kenar oranı. */
    var gx = 0.18f
    var gy = 0.16f
    var gr = 0.06f
        set(v) { field = v; invalidate() }

    var coinLabel = ""
        set(v) { field = v; invalidate() }
    /** Çok fotoğraflı çekimde hangi yüz: "2 / 3 · Ön yüz yukarıda". */
    var step = ""
        set(v) { field = v; invalidate() }
    /** Canlı bulunan para (yarıçap kısa kenar oranı); null: bulunamadı. */
    var found: FloatArray? = null
    var ready = false
    /** 0..1 otomatik çekim geri sayımı. */
    var progress = 0f
    /** Yukarı yönünün ekran bileşenleri (sinüs) ve eğim. */
    var tiltX = 0f
    var tiltY = 0f
    var tiltDeg = 0f
    var tiltKnown = false

    private val d = resources.displayMetrics.density
    private val green = 0xFF2FD27A.toInt()
    private val amber = 0xFFFFB020.toInt()

    private val halo = Paint(Paint.ANTI_ALIAS_FLAG).apply { style = Paint.Style.STROKE; strokeWidth = 6 * d; color = 0x66000000 }
    private val ring = Paint(Paint.ANTI_ALIAS_FLAG).apply { style = Paint.Style.STROKE; strokeWidth = 3 * d; color = -1 }
    private val dash = DashPathEffect(floatArrayOf(7 * d, 5 * d), 0f)
    private val thin = Paint(Paint.ANTI_ALIAS_FLAG).apply { style = Paint.Style.STROKE; strokeWidth = 1.5f * d; color = amber }
    private val frame = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.STROKE; strokeWidth = 2.5f * d; color = 0xCCFFFFFF.toInt(); strokeCap = Paint.Cap.ROUND
    }
    private val fill = Paint(Paint.ANTI_ALIAS_FLAG)
    private val text = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        color = -1; textSize = 13 * d; textAlign = Paint.Align.CENTER; setShadowLayer(3 * d, 0f, 0f, 0xCC000000.toInt())
    }

    override fun onDraw(c: Canvas) {
        val w = width.toFloat(); val h = height.toFloat(); val s = min(w, h)
        // Parçanın konacağı yer
        val l = 0.09f * w; val r = 0.91f * w; val t = 0.29f * h; val b = 0.94f * h; val k = 0.07f * s
        for ((x, sx) in listOf(l to 1f, r to -1f)) for ((y, sy) in listOf(t to 1f, b to -1f)) {
            c.drawLine(x, y, x + sx * k, y, frame)
            c.drawLine(x, y, x, y + sy * k, frame)
        }
        // Para dairesi
        val cx = gx * w; val cy = gy * h; val rr = gr * s
        c.drawCircle(cx, cy, rr, halo)
        ring.color = if (ready) green else -1
        ring.pathEffect = if (ready) null else dash
        c.drawCircle(cx, cy, rr, ring)
        if (ready && progress > 0) {
            ring.pathEffect = null
            ring.strokeWidth = 6 * d
            c.drawArc(RectF(cx - rr - 7 * d, cy - rr - 7 * d, cx + rr + 7 * d, cy + rr + 7 * d), -90f, 360f * progress, false, ring)
            ring.strokeWidth = 3 * d
        }
        c.drawText(coinLabel, cx, cy + rr + 24 * d, text)
        found?.let { f -> if (!ready) c.drawCircle(f[0] * w, f[1] * h, f[2] * s, thin) }
        if (step.isNotEmpty()) {
            val tw = text.measureText(step) + 28 * d; val ty = t + 22 * d
            fill.color = 0xCCE8650E.toInt()
            c.drawRoundRect(RectF(w / 2 - tw / 2, ty - 15 * d, w / 2 + tw / 2, ty + 15 * d), 15 * d, 15 * d, fill)
            c.drawText(step, w / 2, ty - (text.ascent() + text.descent()) / 2, text)
        }
        // Su terazisi
        if (tiltKnown) {
            val lx = w - 40 * d; val ly = 40 * d; val lr = 24 * d
            val ok = tiltDeg <= CoinCameraActivity.TILT_OK
            fill.color = 0x99121620.toInt()
            c.drawCircle(lx, ly, lr, fill)
            thin.color = if (ok) green else -1
            c.drawCircle(lx, ly, lr, thin)
            c.drawCircle(lx, ly, 9 * d, thin)
            thin.color = amber
            // 20 derecede kabarcık kenara değer
            var bx = tiltX / 0.34f; var by = -tiltY / 0.34f
            val q = hypot(bx, by)
            if (q > 1) { bx /= q; by /= q }
            fill.color = if (ok) green else amber
            c.drawCircle(lx + bx * (lr - 7 * d), ly + by * (lr - 7 * d), 6.5f * d, fill)
        }
    }
}
