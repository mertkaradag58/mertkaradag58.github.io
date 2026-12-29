package com.mertkaradag.stepviewer.photocad

import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Paint
import android.graphics.Path
import kotlin.math.abs
import kotlin.math.cos
import kotlin.math.max
import kotlin.math.min
import kotlin.math.sin
import kotlin.math.sqrt

/**
 * Anlatım çizimleri için küçük 3B çizici: kutu ve silindirlerden oluşan parça, masa, para, gölge.
 * Parçalar arasında eksene dik bir ayırma düzlemi bulunduğundan sıralama kesindir (derinlik
 * tamponu gerekmez).
 */
class PartScene(private val solids: List<Solid>) {

    /** Delik gibi yüz üstüne çizilen koyu daire. */
    class Dot(val face: Int, val a: Float, val b: Float, val r: Float)

    /**
     * axis < 0: kutu lo..hi. axis 0/1/2: X/Y/Z eksenli silindir; lo..hi sınır kutusu.
     * Yüz numarası: 0 -X, 1 +X, 2 -Y, 3 +Y, 4 -Z, 5 +Z.
     */
    class Solid(val lo: FloatArray, val hi: FloatArray, val axis: Int = -1, val dots: List<Dot> = emptyList(), val color: Int = STEEL)

    /** Vurgulanan (kameraya bakması gereken) yüz; -1 yok. */
    var highlight = -1

    private val p = Paint(Paint.ANTI_ALIAS_FLAG)
    private val path = Path()
    private val lo = FloatArray(3) { k -> solids.minOf { it.lo[k] } }
    private val hi = FloatArray(3) { k -> solids.maxOf { it.hi[k] } }

    // Bakış: parça -> masa (3x3), masa -> ekran
    private val m = FloatArray(9)
    private val off = FloatArray(3)
    private var scale = 1f
    private var cx = 0f
    private var cy = 0f
    private var ca = 1f
    private var sa = 0f
    private var ce = 1f
    private var se = 0f

    /** Masa noktası -> ekran. */
    private fun sx(x: Float, y: Float) = cx + scale * (x * ca + y * sa)
    private fun sy(x: Float, y: Float, z: Float) = cy + scale * ((-x * sa + y * ca) * -se - z * ce)

    private fun world(x: Float, y: Float, z: Float, o: FloatArray) {
        for (i in 0..2) o[i] = m[3 * i] * x + m[3 * i + 1] * y + m[3 * i + 2] * z + off[i]
    }

    /**
     * @param pose parçayı masada döndüren 3x3 matris (satır satır)
     * @param azimuth / elevation bakış yönü (derece)
     * @param lift parçanın masadan yüksekliği (döndürürken)
     */
    fun draw(c: Canvas, w: Float, h: Float, pose: FloatArray, azimuth: Float, elevation: Float, unit: Float, lift: Float, table: Boolean, coin: Boolean, midY: Float = 0.62f) {
        val a = Math.toRadians(azimuth.toDouble()); val e = Math.toRadians(elevation.toDouble())
        ca = cos(a).toFloat(); sa = sin(a).toFloat(); ce = cos(e).toFloat(); se = sin(e).toFloat()
        scale = unit; cx = w / 2; cy = h * midY
        pose.copyInto(m)
        // Masaya oturt ve ortala
        off.fill(0f)
        val q = FloatArray(3)
        val mn = floatArrayOf(1e9f, 1e9f, 1e9f); val mx = floatArrayOf(-1e9f, -1e9f, -1e9f)
        for (i in 0..7) {
            world(if (i and 1 == 0) lo[0] else hi[0], if (i and 2 == 0) lo[1] else hi[1], if (i and 4 == 0) lo[2] else hi[2], q)
            for (k in 0..2) { mn[k] = min(mn[k], q[k]); mx[k] = max(mx[k], q[k]) }
        }
        off[0] = -(mn[0] + mx[0]) / 2; off[1] = -(mn[1] + mx[1]) / 2; off[2] = -mn[2] + lift
        if (table) drawTable(c)
        if (coin) drawCoin(c)
        if (table) drawShadow(c)
        // Bakış yönü parça ekseninde (izleyene doğru)
        val vx = sa * ce; val vy = -ca * ce; val vz = se
        val v = FloatArray(3) { m[it] * vx + m[3 + it] * vy + m[6 + it] * vz }
        for (s in ordered(v)) if (s.axis < 0) drawBox(c, s, v) else drawCylinder(c, s, v)
    }

    /** Arkadan öne sıra. */
    private fun ordered(v: FloatArray): List<Solid> {
        val left = solids.toMutableList(); val out = ArrayList<Solid>()
        while (left.isNotEmpty()) {
            val next = left.firstOrNull { s -> left.all { it === s || !inFront(s, it, v) } } ?: left.first()
            left.remove(next); out.add(next)
        }
        return out
    }

    /** a, b'nin önünde mi? */
    private fun inFront(a: Solid, b: Solid, v: FloatArray): Boolean {
        for (k in 0..2) {
            if (abs(v[k]) < 1e-3f) continue
            if (a.lo[k] >= b.hi[k] - 1e-4f) return v[k] > 0
            if (a.hi[k] <= b.lo[k] + 1e-4f) return v[k] < 0
        }
        return false
    }

    private fun light(nx: Float, ny: Float, nz: Float): Float {
        // Parça ekseninden masaya
        val x = m[0] * nx + m[1] * ny + m[2] * nz
        val y = m[3] * nx + m[4] * ny + m[5] * nz
        val z = m[6] * nx + m[7] * ny + m[8] * nz
        return (0.62f + 0.36f * max(0f, z) + 0.12f * -x - 0.10f * y).coerceIn(0.35f, 1.12f)
    }

    private fun shade(color: Int, k: Float): Int {
        fun ch(v: Int) = (v * k).toInt().coerceIn(0, 255)
        return Color.rgb(ch(Color.red(color)), ch(Color.green(color)), ch(Color.blue(color)))
    }

    private fun poly(c: Canvas, pts: FloatArray, n: Int, color: Int, edge: Boolean) {
        path.rewind()
        val q = FloatArray(3)
        for (i in 0 until n) {
            world(pts[3 * i], pts[3 * i + 1], pts[3 * i + 2], q)
            val x = sx(q[0], q[1]); val y = sy(q[0], q[1], q[2])
            if (i == 0) path.moveTo(x, y) else path.lineTo(x, y)
        }
        path.close()
        p.pathEffect = null
        p.style = Paint.Style.FILL; p.color = color
        c.drawPath(path, p)
        // Kenar yumuşatmanın bıraktığı ince aralığı kapatır
        p.style = Paint.Style.STROKE; p.strokeJoin = Paint.Join.ROUND
        p.strokeWidth = if (edge) max(1f, scale * 0.9f) else 1f
        p.color = if (edge) 0x55101828 else color
        c.drawPath(path, p)
    }

    private fun faceColor(s: Solid, face: Int, n: FloatArray) =
        shade(if (face == highlight) ORANGE else s.color, light(n[0], n[1], n[2]))

    private fun drawBox(c: Canvas, s: Solid, v: FloatArray) {
        for (f in 0..5) {
            val k = f / 2; val up = f % 2 == 1
            val n = FloatArray(3); n[k] = if (up) 1f else -1f
            if (n[k] * v[k] <= 0) continue
            val a = (k + 1) % 3; val b = (k + 2) % 3
            val pts = FloatArray(12)
            val ab = arrayOf(s.lo[a] to s.lo[b], s.hi[a] to s.lo[b], s.hi[a] to s.hi[b], s.lo[a] to s.hi[b])
            for (i in 0..3) { pts[3 * i + k] = if (up) s.hi[k] else s.lo[k]; pts[3 * i + a] = ab[i].first; pts[3 * i + b] = ab[i].second }
            poly(c, pts, 4, faceColor(s, f, n), true)
            drawDots(c, s, f, k, a, b, if (up) s.hi[k] else s.lo[k])
        }
    }

    private fun drawDots(c: Canvas, s: Solid, f: Int, k: Int, a: Int, b: Int, at: Float) {
        for (d in s.dots) {
            if (d.face != f) continue
            val m = 28; val pts = FloatArray(3 * m)
            for (i in 0 until m) {
                val t = 2 * Math.PI * i / m
                pts[3 * i + k] = at; pts[3 * i + a] = d.a + d.r * cos(t).toFloat(); pts[3 * i + b] = d.b + d.r * sin(t).toFloat()
            }
            poly(c, pts, m, 0xFF1B212B.toInt(), false)
        }
    }

    private fun drawCylinder(c: Canvas, s: Solid, v: FloatArray) {
        val k = s.axis; val a = (k + 1) % 3; val b = (k + 2) % 3
        val r = (s.hi[a] - s.lo[a]) / 2; val ma = (s.hi[a] + s.lo[a]) / 2; val mb = (s.hi[b] + s.lo[b]) / 2
        val m = 48
        val n = FloatArray(3)
        for (i in 0 until m) {
            val t0 = 2 * Math.PI * i / m; val t1 = 2 * Math.PI * (i + 1) / m; val tm = (t0 + t1) / 2
            n.fill(0f); n[a] = cos(tm).toFloat(); n[b] = sin(tm).toFloat()
            if (n[0] * v[0] + n[1] * v[1] + n[2] * v[2] <= 0) continue
            val pts = FloatArray(12)
            fun put(q: Int, t: Double, z: Float) { pts[3 * q + k] = z; pts[3 * q + a] = ma + r * cos(t).toFloat(); pts[3 * q + b] = mb + r * sin(t).toFloat() }
            put(0, t0, s.lo[k]); put(1, t1, s.lo[k]); put(2, t1, s.hi[k]); put(3, t0, s.hi[k])
            poly(c, pts, 4, shade(if (highlight == SIDE) ORANGE else s.color, light(n[0], n[1], n[2])), false)
        }
        for (up in 0..1) {
            n.fill(0f); n[k] = if (up == 1) 1f else -1f
            if (n[k] * v[k] <= 0) continue
            val at = if (up == 1) s.hi[k] else s.lo[k]
            val pts = FloatArray(3 * m)
            for (i in 0 until m) {
                val t = 2 * Math.PI * i / m
                pts[3 * i + k] = at; pts[3 * i + a] = ma + r * cos(t).toFloat(); pts[3 * i + b] = mb + r * sin(t).toFloat()
            }
            poly(c, pts, m, faceColor(s, 2 * k + up, n), true)
            drawDots(c, s, 2 * k + up, k, a, b, at)
        }
    }

    private fun flat(c: Canvas, x: Float, y: Float, r: Float, z: Float, color: Int) {
        path.rewind()
        for (i in 0 until 40) {
            val t = 2 * Math.PI * i / 40
            val px = x + r * cos(t).toFloat(); val py = y + r * sin(t).toFloat()
            if (i == 0) path.moveTo(sx(px, py), sy(px, py, z)) else path.lineTo(sx(px, py), sy(px, py, z))
        }
        path.close()
        p.style = Paint.Style.FILL; p.color = color; p.pathEffect = null
        c.drawPath(path, p)
    }

    private fun drawTable(c: Canvas) {
        path.rewind()
        val hx = 92f; val hy = 66f
        path.moveTo(sx(-hx, -hy), sy(-hx, -hy, 0f)); path.lineTo(sx(hx, -hy), sy(hx, -hy, 0f))
        path.lineTo(sx(hx, hy), sy(hx, hy, 0f)); path.lineTo(sx(-hx, hy), sy(-hx, hy, 0f)); path.close()
        p.pathEffect = null; p.style = Paint.Style.FILL; p.color = 0xFFF4EFE6.toInt(); c.drawPath(path, p)
        p.style = Paint.Style.STROKE; p.strokeWidth = max(1f, scale); p.color = 0xFFD9CFBD.toInt(); c.drawPath(path, p)
    }

    private fun drawCoin(c: Canvas) {
        val x = -70f; val y = 44f
        flat(c, x + 2.5f, y - 2.5f, 12.5f, 0f, 0x33000000)
        flat(c, x, y, 12.5f, 0f, 0xFF8A8F97.toInt())
        flat(c, x, y, 12.5f, 1.8f, 0xFFC3C8CF.toInt())
        flat(c, x, y, 8.4f, 1.8f, 0xFFDCC57E.toInt())
    }

    private fun drawShadow(c: Canvas) {
        // Köşelerin masadaki izdüşümü (hafif sağa-öne kaymış)
        val q = FloatArray(3)
        for (s in solids) {
            val xs = ArrayList<FloatArray>()
            for (i in 0..7) {
                world(if (i and 1 == 0) s.lo[0] else s.hi[0], if (i and 2 == 0) s.lo[1] else s.hi[1], if (i and 4 == 0) s.lo[2] else s.hi[2], q)
                xs.add(floatArrayOf(q[0] + q[2] * 0.28f, q[1] - q[2] * 0.16f))
            }
            val hull = hull(xs)
            path.rewind()
            hull.forEachIndexed { i, z -> if (i == 0) path.moveTo(sx(z[0], z[1]), sy(z[0], z[1], 0f)) else path.lineTo(sx(z[0], z[1]), sy(z[0], z[1], 0f)) }
            path.close()
            p.style = Paint.Style.FILL; p.color = 0x1F000000; p.pathEffect = null
            c.drawPath(path, p)
        }
    }

    private fun hull(pts: List<FloatArray>): List<FloatArray> {
        val s = pts.sortedWith(compareBy({ it[0] }, { it[1] }))
        fun cross(o: FloatArray, a: FloatArray, b: FloatArray) = (a[0] - o[0]) * (b[1] - o[1]) - (a[1] - o[1]) * (b[0] - o[0])
        fun half(list: List<FloatArray>): MutableList<FloatArray> {
            val h = ArrayList<FloatArray>()
            for (q in list) {
                while (h.size >= 2 && cross(h[h.size - 2], h[h.size - 1], q) <= 0) h.removeAt(h.size - 1)
                h.add(q)
            }
            h.removeAt(h.size - 1)
            return h
        }
        return half(s) + half(s.reversed())
    }

    companion object {
        const val STEEL = 0xFF8E99A8.toInt()
        const val ORANGE = 0xFFF5822A.toInt()
        /** Silindirin yan yüzeyi vurgulu. */
        const val SIDE = 6

        val IDENTITY = floatArrayOf(1f, 0f, 0f, 0f, 1f, 0f, 0f, 0f, 1f)

        /** Masadaki X (0) ya da Y (1) ekseni çevresinde dönüş. */
        fun rotation(axis: Int, deg: Float): FloatArray {
            val t = Math.toRadians(deg.toDouble()); val c = cos(t).toFloat(); val s = sin(t).toFloat()
            return if (axis == 0) floatArrayOf(1f, 0f, 0f, 0f, c, -s, 0f, s, c) else floatArrayOf(c, 0f, s, 0f, 1f, 0f, -s, 0f, c)
        }

        fun times(a: FloatArray, b: FloatArray) = FloatArray(9) { i ->
            val r = i / 3; val c = i % 3
            a[3 * r] * b[c] + a[3 * r + 1] * b[3 + c] + a[3 * r + 2] * b[6 + c]
        }

        /** Taban + arka duvar + destek: her yönden farklı görünen kademeli parça. */
        fun bracket() = PartScene(listOf(
            Solid(floatArrayOf(-40f, -26f, 0f), floatArrayOf(40f, 14f, 12f),
                dots = listOf(Dot(5, -24f, -8f, 5.5f), Dot(5, 24f, -8f, 5.5f))),
            Solid(floatArrayOf(-40f, 14f, 0f), floatArrayOf(8f, 26f, 44f), dots = listOf(Dot(2, 29f, -16f, 8f))),
            Solid(floatArrayOf(8f, 14f, 0f), floatArrayOf(40f, 26f, 12f)),
        ))

        /** Kademeli mil. */
        fun shaft() = PartScene(listOf(
            cyl(-52f, -20f, 11f, listOf(Dot(0, 0f, 0f, 3f))), cyl(-20f, 14f, 17f), cyl(14f, 26f, 23f), cyl(26f, 52f, 13f, listOf(Dot(1, 0f, 0f, 3f))),
        ))

        /** Göbekli flanş (kartlarda). */
        fun plate() = PartScene(listOf(
            Solid(floatArrayOf(-50f, -34f, 0f), floatArrayOf(50f, 34f, 9f), dots = listOf(
                Dot(5, 0f, 0f, 14f), Dot(5, -38f, -23f, 5f), Dot(5, 38f, -23f, 5f), Dot(5, 38f, 23f, 5f), Dot(5, -38f, 23f, 5f))),
        ))

        private fun cyl(x0: Float, x1: Float, r: Float, dots: List<Dot> = emptyList()) =
            Solid(floatArrayOf(x0, -r, -r), floatArrayOf(x1, r, r), 0, dots)

        /** Yumuşak başlayıp duran 0..1. */
        fun ease(t: Float): Float { val x = t.coerceIn(0f, 1f); return x * x * (3 - 2 * x) }

        fun length(x: Float, y: Float) = sqrt(x * x + y * y)
    }
}
