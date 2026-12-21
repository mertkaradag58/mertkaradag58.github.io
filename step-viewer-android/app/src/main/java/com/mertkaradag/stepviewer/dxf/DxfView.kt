package com.mertkaradag.stepviewer.dxf

import android.content.Context
import android.graphics.Bitmap
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.graphics.Path
import android.graphics.Typeface
import android.view.GestureDetector
import android.view.MotionEvent
import android.view.ScaleGestureDetector
import android.view.View
import kotlin.math.abs
import kotlin.math.atan2
import kotlin.math.hypot
import kotlin.math.max
import kotlin.math.min

/**
 * DXF çizimini gösteren 2D görünüm: iki parmakla yakınlaştırma, tek parmakla kaydırma,
 * çift dokunuşla sığdırma, katman aç / kapa, koyu / açık arka plan ve uç / merkez noktalarına
 * yakalayan iki nokta arası ölçüm.
 */
class DxfView(context: Context) : View(context) {

    class Measure(val dist: Double, val dx: Double, val dy: Double, val angleDeg: Double)

    var drawing: DxfDrawing? = null
        private set
    var layerOn = BooleanArray(0)
    var dark = true
        set(v) { field = v; invalidate() }
    var measureMode = false
        set(v) {
            field = v
            if (!v) { p1 = null; p2 = null }
            invalidate()
        }
    var onMeasured: ((Measure?) -> Unit)? = null

    private val density = resources.displayMetrics.density

    // Ekran = (x * scale + tx, -y * scale + ty)
    private var scale = 1f
    private var tx = 0f
    private var ty = 0f
    private var fitted = false

    private var fillPaths: List<Path> = emptyList()

    private val linePaint = Paint().apply {
        style = Paint.Style.STROKE
        strokeCap = Paint.Cap.BUTT
        isAntiAlias = true
    }
    private val fillPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply { style = Paint.Style.FILL }
    private val textPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply { typeface = Typeface.SANS_SERIF }
    private val markPaint = Paint(Paint.ANTI_ALIAS_FLAG).apply {
        style = Paint.Style.STROKE
        strokeWidth = 2f * density
        color = 0xFFE8650E.toInt()
    }
    private val markFill = Paint(Paint.ANTI_ALIAS_FLAG).apply { color = 0xFFE8650E.toInt() }

    // Ölçüm noktaları (dünya, kaydırılmış koordinat)
    private var p1: FloatArray? = null
    private var p2: FloatArray? = null

    fun show(d: DxfDrawing) {
        drawing = d
        layerOn = BooleanArray(d.layers.size) { d.layers[it].initiallyVisible }
        fillPaths = d.fills.map { f ->
            Path().apply {
                fillType = Path.FillType.EVEN_ODD
                for (r in f.rings) {
                    if (r.size < 4) continue
                    moveTo(r[0], r[1])
                    var j = 2
                    while (j < r.size) { lineTo(r[j], r[j + 1]); j += 2 }
                    close()
                }
            }
        }
        fitted = false
        p1 = null; p2 = null
        if (width > 0) fit()
        invalidate()
    }

    fun setLayerVisible(i: Int, on: Boolean) {
        if (i in layerOn.indices) layerOn[i] = on
        invalidate()
    }

    fun fit() {
        val d = drawing ?: return
        if (width == 0 || height == 0) return
        val pad = 24 * density
        val w = max(d.width, 1e-6f)
        val h = max(d.height, 1e-6f)
        scale = min((width - 2 * pad) / w, (height - 2 * pad) / h).coerceAtLeast(1e-9f)
        tx = width / 2f - (d.minX + d.maxX) / 2f * scale
        ty = height / 2f + (d.minY + d.maxY) / 2f * scale
        fitted = true
        invalidate()
    }

    override fun onSizeChanged(w: Int, h: Int, oldw: Int, oldh: Int) {
        super.onSizeChanged(w, h, oldw, oldh)
        if (!fitted || oldw == 0) fit()
        else {
            // Döndürmede merkezi koru
            tx += (w - oldw) / 2f
            ty += (h - oldh) / 2f
        }
    }

    private fun shown(color: Int): Int {
        val r = Color.red(color); val g = Color.green(color); val b = Color.blue(color)
        val lum = (r * 299 + g * 587 + b * 114) / 1000
        return if (dark) {
            if (lum < 40) Color.WHITE else color or 0xFF000000.toInt()
        } else {
            when {
                r > 215 && g > 215 && b > 215 -> Color.BLACK
                lum > 170 -> Color.rgb(r * 6 / 10, g * 6 / 10, b * 6 / 10) // açık sarı / camgöbeği okunur kalsın
                else -> color or 0xFF000000.toInt()
            }
        }
    }

    val backgroundColor: Int get() = if (dark) 0xFF1B1D22.toInt() else Color.WHITE

    override fun onDraw(canvas: Canvas) {
        canvas.drawColor(backgroundColor)
        val d = drawing ?: return
        drawContent(canvas, d, width, height, scale, tx, ty)
        drawMeasure(canvas)
    }

    private fun drawContent(canvas: Canvas, d: DxfDrawing, w: Int, h: Int, s: Float, ox: Float, oy: Float) {
        // Görünen dünya dikdörtgeni
        val wx0 = (0 - ox) / s; val wx1 = (w - ox) / s
        val wy0 = (oy - h) / s; val wy1 = oy / s

        canvas.save()
        canvas.translate(ox, oy)
        canvas.scale(s, -s)
        for ((i, f) in d.fills.withIndex()) {
            if (!layerOn.getOrElse(f.layer) { true }) continue
            fillPaint.color = shown(f.color)
            canvas.drawPath(fillPaths[i], fillPaint)
        }
        linePaint.strokeWidth = 1.1f * density / s
        for (b in d.batches) {
            if (!layerOn.getOrElse(b.layer) { true }) continue
            if (b.maxX < wx0 || b.minX > wx1 || b.maxY < wy0 || b.minY > wy1) continue
            linePaint.color = shown(b.color)
            canvas.drawLines(b.segs, linePaint)
        }
        canvas.restore()

        // Yazılar ekran koordinatında (küçük yazı titremesin, okunmayacak kadar küçükleri atlanır)
        val minPx = 3.5f * density
        var drawn = 0
        for (t in d.texts) {
            if (!layerOn.getOrElse(t.layer) { true }) continue
            val hs = t.h * s
            if (hs < minPx) continue
            val sx = t.x * s + ox
            val sy = -t.y * s + oy
            val longest = t.lines.maxOf { it.length }
            val reach = hs * (longest + 2) * max(t.widthFactor, 0.5f) + t.lines.size * t.lineSpacing * s + hs
            if (sx + reach < 0 || sx - reach > w || sy + reach < 0 || sy - reach > h) continue
            if (++drawn > 4000) break
            textPaint.color = shown(t.color)
            textPaint.textSize = (hs / 0.72f).coerceAtMost(4000f)
            textPaint.textAlign = when (t.ha) { 1 -> Paint.Align.CENTER; 2 -> Paint.Align.RIGHT; else -> Paint.Align.LEFT }
            val sp = t.lineSpacing * s
            val n = t.lines.size
            val first = when (t.va) {
                3 -> hs
                2 -> hs / 2 - (n - 1) * sp / 2
                1 -> -(n - 1) * sp - hs * 0.25f
                else -> 0f
            }
            canvas.save()
            canvas.translate(sx, sy)
            if (t.rot != 0f) canvas.rotate(-t.rot)
            if (abs(t.widthFactor - 1f) > 0.01f) canvas.scale(t.widthFactor.coerceIn(0.1f, 10f), 1f)
            for (k in 0 until n) canvas.drawText(t.lines[k], 0f, first + k * sp, textPaint)
            canvas.restore()
        }
    }

    private fun drawMeasure(canvas: Canvas) {
        val a = p1 ?: return
        val ax = a[0] * scale + tx; val ay = -a[1] * scale + ty
        val r = 5 * density
        val b = p2
        if (b != null) {
            val bx = b[0] * scale + tx; val by = -b[1] * scale + ty
            canvas.drawLine(ax, ay, bx, by, markPaint)
            canvas.drawCircle(bx, by, r, markFill)
        }
        canvas.drawCircle(ax, ay, r, markFill)
    }

    // ------------------------------------------------------------------ Dokunma

    private val scaleDetector = ScaleGestureDetector(context, object : ScaleGestureDetector.SimpleOnScaleGestureListener() {
        override fun onScale(det: ScaleGestureDetector): Boolean {
            zoomAt(det.focusX, det.focusY, det.scaleFactor)
            return true
        }
    })

    private val gestures = GestureDetector(context, object : GestureDetector.SimpleOnGestureListener() {
        override fun onDown(e: MotionEvent) = true

        override fun onScroll(e1: MotionEvent?, e2: MotionEvent, dx: Float, dy: Float): Boolean {
            if (scaleDetector.isInProgress) return false
            tx -= dx; ty -= dy
            invalidate()
            return true
        }

        override fun onDoubleTap(e: MotionEvent): Boolean {
            if (measureMode) return false
            zoomAt(e.x, e.y, 2.5f)
            return true
        }

        override fun onSingleTapConfirmed(e: MotionEvent): Boolean {
            if (measureMode) pickPoint(e.x, e.y)
            return true
        }
    })

    private fun zoomAt(fx: Float, fy: Float, f: Float) {
        val ns = (scale * f).coerceIn(1e-9f, 1e9f)
        val k = ns / scale
        tx = fx - (fx - tx) * k
        ty = fy - (fy - ty) * k
        scale = ns
        invalidate()
    }

    fun zoomBy(f: Float) = zoomAt(width / 2f, height / 2f, f)

    override fun onTouchEvent(event: MotionEvent): Boolean {
        scaleDetector.onTouchEvent(event)
        gestures.onTouchEvent(event)
        return true
    }

    private fun pickPoint(sx: Float, sy: Float) {
        val d = drawing ?: return
        val wx = (sx - tx) / scale
        val wy = (ty - sy) / scale
        // En yakın yakalama noktası (ekranda 28 dp içinde)
        val lim = 28 * density / scale
        var best = lim * lim
        var bx = wx; var by = wy
        val sn = d.snaps
        var j = 0
        while (j < sn.size) {
            val ddx = sn[j] - wx; val ddy = sn[j + 1] - wy
            val q = ddx * ddx + ddy * ddy
            if (q < best) { best = q; bx = sn[j]; by = sn[j + 1] }
            j += 2
        }
        val pt = floatArrayOf(bx, by)
        if (p1 == null || p2 != null) {
            p1 = pt; p2 = null
            onMeasured?.invoke(null)
        } else {
            p2 = pt
            val a = p1!!
            val dx = (pt[0] - a[0]).toDouble(); val dy = (pt[1] - a[1]).toDouble()
            onMeasured?.invoke(Measure(hypot(dx, dy), dx, dy, Math.toDegrees(atan2(dy, dx))))
        }
        performHapticFeedback(android.view.HapticFeedbackConstants.KEYBOARD_TAP)
        invalidate()
    }

    fun clearMeasure() {
        p1 = null; p2 = null
        invalidate()
    }

    /** Şu anki görünümü (ölçü işaretleriyle) bitmap'e çizer. */
    fun snapshot(): Bitmap? {
        if (width == 0 || height == 0) return null
        return try {
            val bmp = Bitmap.createBitmap(width, height, Bitmap.Config.ARGB_8888)
            draw(Canvas(bmp))
            bmp
        } catch (_: OutOfMemoryError) {
            null
        }
    }

    /** Tüm çizimi [w]x[h] boyutunda bir bitmap'e sığdırarak çizer (küçük resim için). */
    fun renderFit(w: Int, h: Int): Bitmap? {
        val d = drawing ?: return null
        return try {
            val bmp = Bitmap.createBitmap(w, h, Bitmap.Config.ARGB_8888)
            val c = Canvas(bmp)
            c.drawColor(backgroundColor)
            val pad = w * 0.06f
            val s = min((w - 2 * pad) / max(d.width, 1e-6f), (h - 2 * pad) / max(d.height, 1e-6f))
            val ox = w / 2f - (d.minX + d.maxX) / 2f * s
            val oy = h / 2f + (d.minY + d.maxY) / 2f * s
            drawContent(c, d, w, h, s, ox, oy)
            bmp
        } catch (_: Throwable) {
            null
        }
    }
}
