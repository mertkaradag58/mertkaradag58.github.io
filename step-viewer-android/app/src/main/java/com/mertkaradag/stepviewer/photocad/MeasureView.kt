package com.mertkaradag.stepviewer.photocad

import android.annotation.SuppressLint
import android.content.Context
import android.graphics.Bitmap
import android.graphics.Canvas
import android.graphics.DashPathEffect
import android.graphics.Matrix
import android.graphics.Paint
import android.graphics.Path
import android.graphics.RectF
import android.view.GestureDetector
import android.view.MotionEvent
import android.view.ScaleGestureDetector
import android.view.View
import kotlin.math.abs
import kotlin.math.atan2
import kotlin.math.hypot
import kotlin.math.max
import kotlin.math.min
import kotlin.math.roundToInt

/** Tepeden düzeltilmiş fotoğraf + bulunan kontur + ölçüler. Dokun: ölçü / delik; iki parmak: yakınlaştır. */
class MeasureView(context: Context) : View(context) {

    enum class Mode { EDIT, PICK_COIN, PICK_PART }

    interface Listener {
        fun onPick(x: Float, y: Float)
        fun onDimension(target: String)
        fun onHole(shape: FitShape)
    }

    var listener: Listener? = null
    var bitmap: Bitmap? = null
        set(v) { field = v; fitted = false; invalidate() }
    var data: Measurement? = null
        set(v) { field = v; changed() }
    /** Yalnız bulunan dış çizgiyi göster (çekim onayı); ölçü ve dokunma yok. */
    var outlineOnly = false
        set(v) { field = v; invalidate() }
    var mode = Mode.EDIT
        set(v) { field = v; invalidate() }
    /** Vurgulanan dikdörtgenler (x0, y0, x1, y1; mm): seçimi sorulan çıkıntılar. */
    var marks: List<DoubleArray> = emptyList()
        set(v) { field = v; invalidate() }

    private val d = resources.displayMetrics.density
    private val m = Matrix()
    private val inv = Matrix()
    private var fitted = false

    private val accent = 0xFFFF7A1A.toInt()
    private val blue = 0xFF1E9BFF.toInt()
    private val amber = 0xFFFFC23D.toInt()
    private val bmpPaint = Paint(Paint.FILTER_BITMAP_FLAG)
    private val veil = Paint().apply { color = 0x4DFFFFFF }
    private val halo = Paint(Paint.ANTI_ALIAS_FLAG).apply { style = Paint.Style.STROKE; strokeWidth = 5 * d; color = 0xB3FFFFFF.toInt(); strokeJoin = Paint.Join.ROUND }
    private val line = Paint(Paint.ANTI_ALIAS_FLAG).apply { style = Paint.Style.STROKE; strokeWidth = 2.5f * d; color = accent; strokeJoin = Paint.Join.ROUND }
    private val face = Paint(Paint.ANTI_ALIAS_FLAG).apply { color = 0x33FF7A1A }
    private val dimHalo = Paint(Paint.ANTI_ALIAS_FLAG).apply { style = Paint.Style.STROKE; strokeWidth = 3.5f * d; color = 0xB3FFFFFF.toInt() }
    private val dim = Paint(Paint.ANTI_ALIAS_FLAG).apply { style = Paint.Style.STROKE; strokeWidth = 1.25f * d; color = 0xFF1D2433.toInt() }
    private val dimFill = Paint(Paint.ANTI_ALIAS_FLAG).apply { color = 0xFF1D2433.toInt() }
    private val dash = DashPathEffect(floatArrayOf(6 * d, 4 * d), 0f)
    private val text = Paint(Paint.ANTI_ALIAS_FLAG).apply { color = -1; textSize = 13 * d; textAlign = Paint.Align.CENTER }
    private val tagPaint = Paint(Paint.ANTI_ALIAS_FLAG)

    private class Tag(val rect: RectF, val target: String?, val shape: FitShape?)
    private val tags = ArrayList<Tag>()

    fun changed() { invalidate() }

    /** Parça varsa parçayı, yoksa bütün resmi ekrana sığdırır. */
    fun fit() {
        if (width == 0 || height == 0) return
        val b = bitmap ?: return
        var r = RectF(0f, 0f, b.width.toFloat(), b.height.toFloat())
        val md = data
        m.reset()
        if (mode == Mode.EDIT && md != null && md.shapes.isNotEmpty()) {
            // Görünüş düz dursun: fotoğraf yan ya da ters çekilmiş olabilir
            md.affine?.let { m.postRotate(-Math.toDegrees(atan2(it[3], it[0])).toFloat()) }
            val q = RectF(1e9f, 1e9f, -1e9f, -1e9f)
            val p = points(md.shapes[0])
            var i = 0
            while (i < p.size) {
                val z = floatArrayOf(p[i], p[i + 1])
                q.left = min(q.left, z[0]); q.right = max(q.right, z[0])
                q.top = min(q.top, z[1]); q.bottom = max(q.bottom, z[1])
                i += 2
            }
            r = q
        }
        val pad = (if (mode == Mode.EDIT) 64 else 8) * d
        val s = min((width - 2 * pad) / max(1f, r.width()), (height - 2 * pad) / max(1f, r.height()))
        m.postScale(s, s)
        m.postTranslate(width / 2f - r.centerX() * s, height / 2f - r.centerY() * s)
        fitted = true
        invalidate()
    }

    override fun onSizeChanged(w: Int, h: Int, oldw: Int, oldh: Int) {
        super.onSizeChanged(w, h, oldw, oldh)
        fitted = false
    }

    private fun scr(x: Double, y: Double): FloatArray {
        val p = data!!.toPixel(x, y)
        return floatArrayOf(p[0].toFloat(), p[1].toFloat()).also { m.mapPoints(it) }
    }

    /** Şeklin ekrandaki noktaları: fotoğraftaki izi biliniyorsa ondan. */
    private fun points(s: FitShape): FloatArray {
        val image = s.image
        val p = (image ?: s).sample()
        val o = FloatArray(p.size) { p[it].toFloat() }
        if (image == null) for (i in p.indices step 2) data!!.toPixel(p[i], p[i + 1]).let { o[i] = it[0].toFloat(); o[i + 1] = it[1].toFloat() }
        m.mapPoints(o)
        return o
    }

    private fun path(s: FitShape): Path {
        val p = points(s)
        val o = Path()
        for (i in p.indices step 2) if (i == 0) o.moveTo(p[0], p[1]) else o.lineTo(p[i], p[i + 1])
        o.close()
        return o
    }

    /** Aynı merkezli, [r] yarıçaplı daire (havşa, diş). */
    private fun ringOf(s: FitShape, r: Double) = FitShape(-1, false, true, s.cx, s.cy, r).also { q ->
        s.image?.let { q.image = FitShape(-1, false, true, it.cx, it.cy, it.r * r / max(1e-9, s.r)) }
    }

    /** Şeklin ekrandaki kutusu. */
    private fun box(s: FitShape): RectF {
        val b = (s.image ?: s).bounds()
        val p = floatArrayOf(b[0].toFloat(), b[1].toFloat(), b[2].toFloat(), b[1].toFloat(), b[2].toFloat(), b[3].toFloat(), b[0].toFloat(), b[3].toFloat())
        if (s.image == null) for (i in 0 until 4) data!!.toPixel(b[if (i == 0 || i == 3) 0 else 2], b[if (i < 2) 1 else 3])
            .let { p[2 * i] = it[0].toFloat(); p[2 * i + 1] = it[1].toFloat() }
        m.mapPoints(p)
        return RectF(minOf(p[0], p[2], minOf(p[4], p[6])), minOf(p[1], p[3], minOf(p[5], p[7])),
            maxOf(p[0], p[2], maxOf(p[4], p[6])), maxOf(p[1], p[3], maxOf(p[5], p[7])))
    }

    override fun onDraw(c: Canvas) {
        c.drawColor(0xFFE9EDF2.toInt())
        if (!fitted) fit()
        tags.clear()
        bitmap?.let { c.drawBitmap(it, m, bmpPaint) }
        val md = data ?: return
        if (mode != Mode.EDIT || md.shapes.isEmpty()) return
        c.drawRect(0f, 0f, width.toFloat(), height.toFloat(), veil)
        val shapes = md.shapes
        val outer = path(shapes[0])
        // Dolgu: delikler boş kalır
        val area = Path(outer).apply { fillType = Path.FillType.EVEN_ODD }
        for (s in shapes.drop(1)) if (md.spec(s).type != HoleSpec.IGNORE) area.addPath(path(s))
        c.drawPath(area, face)
        c.drawPath(outer, halo)
        line.color = accent; line.pathEffect = null
        c.drawPath(outer, line)
        if (outlineOnly) return
        for (s in shapes.drop(1)) {
            val h = md.spec(s)
            val p = path(s)
            if (h.type == HoleSpec.IGNORE) {
                if (s.inner && md.holeInside(s)?.let { md.spec(it).type != HoleSpec.THROUGH } == true) continue
                line.color = amber; line.pathEffect = dash
                c.drawPath(p, line)
                line.pathEffect = null
                continue
            }
            c.drawPath(p, halo)
            line.color = blue
            c.drawPath(p, line)
            // Havşa / diş halkası
            val ring = when (h.type) { HoleSpec.CBORE -> h.boreD; HoleSpec.CSINK -> h.sinkD; HoleSpec.THREAD -> h.thread; else -> 0.0 }
            if (s.circle && ring > 0) {
                val q = path(ringOf(s, ring / 2))
                line.pathEffect = if (h.type == HoleSpec.THREAD) dash else null
                line.strokeWidth = 1.5f * d
                c.drawPath(q, line)
                line.strokeWidth = 2.5f * d; line.pathEffect = null
            }
        }
        for (k in marks) {
            val p = path(FitShape(-1, false, false, xs = doubleArrayOf(k[0], k[2], k[2], k[0]), ys = doubleArrayOf(k[1], k[1], k[3], k[3]), bs = DoubleArray(4)))
            c.drawPath(p, halo)
            line.color = amber; line.pathEffect = dash
            c.drawPath(p, line)
            line.pathEffect = null
        }
        drawOverall(c, md)
        drawHoleTags(c, md)
    }

    /** Toplam en (altta) ve boy (solda). */
    private fun drawOverall(c: Canvas, md: Measurement) {
        val b = md.shapes[0].bounds()
        val gap = 30 * d * md.scale / px()
        dimension(c, b[0], b[3], b[2], b[3], 0.0, gap, md.width, "W", md)
        dimension(c, b[0], b[1], b[0], b[3], -gap, 0.0, md.height, "H", md)
    }

    /** Ekran pikseli / resim pikseli */
    private fun px(): Double {
        val v = floatArrayOf(1f, 0f); m.mapVectors(v)
        return hypot(v[0], v[1]).toDouble()
    }

    private fun dimension(c: Canvas, x0: Double, y0: Double, x1: Double, y1: Double, ox: Double, oy: Double, value: Double, target: String, md: Measurement) {
        val a = scr(x0, y0); val b = scr(x1, y1); val p = scr(x0 + ox, y0 + oy); val q = scr(x1 + ox, y1 + oy)
        for (paint in arrayOf(dimHalo, dim)) {
            c.drawLine(a[0], a[1], p[0], p[1], paint)
            c.drawLine(b[0], b[1], q[0], q[1], paint)
            c.drawLine(p[0], p[1], q[0], q[1], paint)
        }
        arrow(c, p, q); arrow(c, q, p)
        val on = md.isCalibrated(target)
        drawTag(c, Measurement.fmt(value), (p[0] + q[0]) / 2, (p[1] + q[1]) / 2, if (on) 0xFF2FAE62.toInt() else 0xFF1D2433.toInt(), target, null)
    }

    private fun arrow(c: Canvas, tip: FloatArray, from: FloatArray) {
        val dx = from[0] - tip[0]; val dy = from[1] - tip[1]
        val l = hypot(dx, dy)
        if (l < 1) return
        val ux = dx / l; val uy = dy / l; val s = 8 * d; val w = 2.6f * d
        c.drawPath(Path().apply {
            moveTo(tip[0], tip[1])
            lineTo(tip[0] + ux * s - uy * w, tip[1] + uy * s + ux * w)
            lineTo(tip[0] + ux * s + uy * w, tip[1] + uy * s - ux * w)
            close()
        }, dimFill)
    }

    private fun drawTag(c: Canvas, s: String, x: Float, y: Float, color: Int, target: String?, shape: FitShape?) {
        val w = text.measureText(s) + 16 * d; val h = 24 * d
        val cx = x.coerceIn(w / 2 + 2 * d, max(w / 2 + 2 * d, width - w / 2 - 2 * d))
        val cy = y.coerceIn(h / 2 + 2 * d, max(h / 2 + 2 * d, height - h / 2 - 2 * d))
        val r = RectF(cx - w / 2, cy - h / 2, cx + w / 2, cy + h / 2)
        tagPaint.color = color
        c.drawRoundRect(r, h / 2, h / 2, tagPaint)
        c.drawText(s, cx, cy - (text.ascent() + text.descent()) / 2, text)
        tags.add(Tag(r, target, shape))
    }

    /** Aynı tip ve çaptaki delikler tek etikette toplanır: 4×Ø9,0 */
    private fun drawHoleTags(c: Canvas, md: Measurement) {
        val groups = LinkedHashMap<String, MutableList<FitShape>>()
        for (s in md.shapes.drop(1)) {
            val h = md.spec(s)
            if (h.type == HoleSpec.IGNORE) {
                if (s.inner && md.holeInside(s) == null) groups.getOrPut("?" + (s.r * 10).roundToInt()) { ArrayList() }.add(s)
                continue
            }
            groups.getOrPut(label(md, s)) { ArrayList() }.add(s)
        }
        for ((k, list) in groups) {
            val s = list.minByOrNull { it.bounds()[1] * 10 + it.bounds()[0] }!!
            val b = box(s)
            val name = if (k.startsWith("?")) "?" else k
            val big = b.width() > text.measureText(name) + 40 * d && s.circle
            drawTag(c, if (list.size > 1 && name != "?") "${list.size}×$name" else name, b.centerX(), if (big) b.centerY() else b.top - 16 * d,
                if (name == "?") 0xFFB27A00.toInt() else 0xFF1467B3.toInt(), null, s)
        }
    }

    private fun label(md: Measurement, s: FitShape): String {
        val h = md.spec(s)
        val deep = if (h.depth > 0 && h.depth < md.thickness) " ↧" + Measurement.fmt(h.depth) else ""
        if (!s.circle) {
            val b = s.bounds()
            return Measurement.fmt(b[2] - b[0]) + "×" + Measurement.fmt(b[3] - b[1]) + if (h.type == HoleSpec.BLIND) deep else ""
        }
        val dia = "Ø" + Measurement.fmt(md.diameter(s))
        return when (h.type) {
            HoleSpec.BLIND -> dia + deep
            HoleSpec.CBORE -> dia + " / Ø" + Measurement.fmt(h.boreD) + " ↧" + Measurement.fmt(h.boreDepth)
            HoleSpec.CSINK -> dia + " / Ø" + Measurement.fmt(h.sinkD) + "×" + h.sinkAngle.roundToInt() + "°"
            HoleSpec.THREAD -> Measurement.threadName(h.thread) + deep
            else -> dia
        }
    }

    // -- Dokunma ------------------------------------------------------------------------

    private val scaler = ScaleGestureDetector(context, object : ScaleGestureDetector.SimpleOnScaleGestureListener() {
        override fun onScale(g: ScaleGestureDetector): Boolean {
            m.postScale(g.scaleFactor, g.scaleFactor, g.focusX, g.focusY)
            invalidate()
            return true
        }
    })
    private val gestures = GestureDetector(context, object : GestureDetector.SimpleOnGestureListener() {
        override fun onDown(e: MotionEvent) = true
        override fun onScroll(e1: MotionEvent?, e2: MotionEvent, dx: Float, dy: Float): Boolean {
            m.postTranslate(-dx, -dy); invalidate(); return true
        }
        override fun onSingleTapUp(e: MotionEvent): Boolean {
            if (mode != Mode.EDIT) tap(e.x, e.y)
            return true
        }
        override fun onSingleTapConfirmed(e: MotionEvent): Boolean {
            if (mode == Mode.EDIT) tap(e.x, e.y)
            return true
        }
        override fun onDoubleTap(e: MotionEvent): Boolean {
            if (mode == Mode.EDIT) fit()
            return true
        }
    })

    @SuppressLint("ClickableViewAccessibility")
    override fun onTouchEvent(e: MotionEvent): Boolean {
        scaler.onTouchEvent(e)
        gestures.onTouchEvent(e)
        return true
    }

    /** Ekranın ortasının parça üzerindeki yeri (mm). */
    fun centerMm(): DoubleArray? {
        val md = data ?: return null
        m.invert(inv)
        val p = floatArrayOf(width / 2f, height / 2f); inv.mapPoints(p)
        return md.toMm(p[0].toDouble(), p[1].toDouble())
    }

    private fun tap(x: Float, y: Float) {
        m.invert(inv)
        val p = floatArrayOf(x, y); inv.mapPoints(p)
        val b = bitmap
        if (mode != Mode.EDIT) {
            if (b != null && p[0] >= 0 && p[1] >= 0 && p[0] < b.width && p[1] < b.height) listener?.onPick(p[0], p[1])
            return
        }
        val md = data ?: return
        if (md.shapes.isEmpty() || outlineOnly) return
        tags.lastOrNull { RectF(it.rect).apply { inset(-8 * d, -10 * d) }.contains(x, y) }?.let { t ->
            if (t.target != null) listener?.onDimension(t.target) else t.shape?.let { listener?.onHole(it) }
            return
        }
        // Fotoğraftaki izi bilinen şekil pikselde, ötekiler milimetrede denenir
        val mm = md.toMm(p[0].toDouble(), p[1].toDouble())
        val raw = doubleArrayOf(p[0].toDouble(), p[1].toDouble())
        // Delikler: içi ya da yakını; iç içe olanlarda küçük olan
        md.shapes.drop(1).filter { s ->
            val z = s.image ?: s
            val q = if (s.image != null) raw else mm
            val slack = 16 * d / px() * if (s.image != null) 1.0 else md.scale
            if (z.circle) hypot(q[0] - z.cx, q[1] - z.cy) < max(z.r, slack) else z.contains(q[0], q[1])
        }.minByOrNull { val z = it.bounds(); (z[2] - z[0]) * (z[3] - z[1]) }?.let { listener?.onHole(it); return }
        // Dış kenarlar
        val o = md.shapes[0].image ?: md.shapes[0]
        val q = if (md.shapes[0].image != null) raw else mm
        val slack = 16 * d / px() * if (md.shapes[0].image != null) 1.0 else md.scale
        if (o.circle) {
            if (abs(hypot(q[0] - o.cx, q[1] - o.cy) - o.r) < slack) listener?.onDimension("W")
            return
        }
        var best = -1; var bd = slack
        for (i in o.xs.indices) {
            val a = o.arc(i)
            val j = (i + 1) % o.xs.size
            val dist = if (a != null) {
                val mx = (o.xs[i] + o.xs[j]) / 2; val my = (o.ys[i] + o.ys[j]) / 2
                if (hypot(q[0] - mx, q[1] - my) < a[2] * 1.2) abs(hypot(q[0] - a[0], q[1] - a[1]) - a[2]) else 1e9
            } else segDist(q[0], q[1], o.xs[i], o.ys[i], o.xs[j], o.ys[j])
            if (dist < bd) { bd = dist; best = i }
        }
        if (best >= 0) listener?.onDimension("E:${md.shapes[0].src}:${o.edges?.getOrNull(best) ?: best}")
    }

    private fun segDist(x: Double, y: Double, x0: Double, y0: Double, x1: Double, y1: Double): Double {
        val dx = x1 - x0; val dy = y1 - y0
        val l = dx * dx + dy * dy
        val t = if (l > 0) (((x - x0) * dx + (y - y0) * dy) / l).coerceIn(0.0, 1.0) else 0.0
        return hypot(x - x0 - t * dx, y - y0 - t * dy)
    }
}
