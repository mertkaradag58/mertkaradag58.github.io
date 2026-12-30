package com.mertkaradag.stepviewer.photocad

import android.graphics.Bitmap
import org.json.JSONArray
import org.json.JSONObject
import java.io.File
import java.util.Locale
import kotlin.math.abs
import kotlin.math.atan
import kotlin.math.atan2
import kotlin.math.cos
import kotlin.math.hypot
import kotlin.math.max
import kotlin.math.roundToInt
import kotlin.math.sin

/** Deliğin (ya da kapalı iç konturun) modelde nasıl işleneceği. Ölçüler mm. */
class HoleSpec(
    var type: Int = THROUGH,
    /** 0: ölçülen çap kullanılır. */
    var diameter: Double = 0.0,
    var depth: Double = 0.0,
    var tip: Boolean = true,
    var boreD: Double = 0.0,
    var boreDepth: Double = 0.0,
    var sinkD: Double = 0.0,
    var sinkAngle: Double = 90.0,
    /** Diş anma çapı (M8 = 8). */
    var thread: Double = 0.0,
) {
    fun copy() = HoleSpec(type, diameter, depth, tip, boreD, boreDepth, sinkD, sinkAngle, thread)

    fun toJson() = JSONObject().apply {
        put("t", type); put("d", diameter); put("h", depth); put("tip", tip); put("bd", boreD); put("bh", boreDepth)
        put("sd", sinkD); put("sa", sinkAngle); put("m", thread)
    }

    companion object {
        const val THROUGH = 0
        const val BLIND = 1
        const val CBORE = 2
        const val CSINK = 3
        const val THREAD = 4
        const val IGNORE = 5

        fun fromJson(o: JSONObject) = HoleSpec(
            o.optInt("t"), o.optDouble("d", 0.0), o.optDouble("h", 0.0), o.optBoolean("tip", true), o.optDouble("bd", 0.0),
            o.optDouble("bh", 0.0), o.optDouble("sd", 0.0), o.optDouble("sa", 90.0), o.optDouble("m", 0.0),
        )

        /** ISO metrik kaba diş: anma çapı, kılavuz matkabı. */
        val THREADS = listOf(
            3.0 to 2.5, 4.0 to 3.3, 5.0 to 4.2, 6.0 to 5.0, 8.0 to 6.8, 10.0 to 8.5, 12.0 to 10.2, 14.0 to 12.0,
            16.0 to 14.0, 18.0 to 15.5, 20.0 to 17.5, 22.0 to 19.5, 24.0 to 21.0, 27.0 to 24.0, 30.0 to 26.5, 36.0 to 32.0,
        )

        fun drill(m: Double): Double = THREADS.firstOrNull { abs(it.first - m) < 0.01 }?.second ?: (m * 0.85)

        /** Ölçülen çapa en yakın diş (matkap ya da dış çapa göre). */
        fun nearestThread(d: Double): Double =
            THREADS.minByOrNull { minOf(abs(it.second - d), abs(it.first - d) * 1.4) }!!.first
    }
}

/** Kontur ögesi: daire ya da köşe + şişkinlik (bulge) listesi. mm, y aşağı. */
class FitShape(
    val src: Int, val inner: Boolean, val circle: Boolean,
    var cx: Double = 0.0, var cy: Double = 0.0, var r: Double = 0.0,
    val xs: DoubleArray = DoubleArray(0), val ys: DoubleArray = DoubleArray(0), val bs: DoubleArray = DoubleArray(0),
) {
    /** Şeklin fotoğraftaki izi (düzeltilmiş resim pikseli); null: tek eşlemle çizilir. */
    var image: FitShape? = null

    /** İzde her doğru parçasının ait olduğu kenar (yüksekliği değişen kenar birkaç parça çizilir). */
    var edges: IntArray? = null

    fun copy(): FitShape = FitShape(src, inner, circle, cx, cy, r, xs.copyOf(), ys.copyOf(), bs.copyOf()).also { it.image = image }

    /** Kontur boyunca noktalar; yaylar parçalanır. */
    fun sample(step: Int = 14): DoubleArray {
        val o = ArrayList<Double>()
        if (circle) {
            for (i in 0 until 72) { val a = i * Math.PI / 36; o.add(cx + r * cos(a)); o.add(cy + r * sin(a)) }
            return o.toDoubleArray()
        }
        val n = xs.size
        for (i in 0 until n) {
            val j = (i + 1) % n
            o.add(xs[i]); o.add(ys[i])
            val arc = arc(i) ?: continue
            val m = max(2, (step * abs(arc[4]) / (Math.PI / 2)).roundToInt())
            for (k in 1 until m) {
                val a = arc[3] + arc[4] * k / m
                o.add(arc[0] + arc[2] * cos(a)); o.add(arc[1] + arc[2] * sin(a))
            }
            if (j == 0) break
        }
        return o.toDoubleArray()
    }

    /** i. kenar yaysa: merkez x, y, yarıçap, başlangıç açısı, süpürme (rad); doğruysa null. */
    fun arc(i: Int): DoubleArray? {
        val b = bs[i]
        if (abs(b) < 1e-9) return null
        val j = (i + 1) % xs.size
        val dx = xs[j] - xs[i]; val dy = ys[j] - ys[i]
        val c = hypot(dx, dy)
        if (c < 1e-9) return null
        val th = 4 * atan(b)
        val rr = c / (2 * sin(th / 2)); val h = rr * cos(th / 2)
        val mx = (xs[i] + xs[j]) / 2 - h * dy / c; val my = (ys[i] + ys[j]) / 2 + h * dx / c
        return doubleArrayOf(mx, my, abs(rr), atan2(ys[i] - my, xs[i] - mx), th)
    }

    /** x0, y0, x1, y1 */
    fun bounds(): DoubleArray {
        if (circle) return doubleArrayOf(cx - r, cy - r, cx + r, cy + r)
        val p = sample(24)
        var x0 = 1e18; var y0 = 1e18; var x1 = -1e18; var y1 = -1e18
        var i = 0
        while (i < p.size) {
            x0 = minOf(x0, p[i]); x1 = max(x1, p[i]); y0 = minOf(y0, p[i + 1]); y1 = max(y1, p[i + 1]); i += 2
        }
        return doubleArrayOf(x0, y0, x1, y1)
    }

    fun contains(x: Double, y: Double): Boolean {
        if (circle) return hypot(x - cx, y - cy) <= r
        val p = sample()
        val n = p.size / 2
        var inside = false
        var j = n - 1
        for (i in 0 until n) {
            val xi = p[2 * i]; val yi = p[2 * i + 1]; val xj = p[2 * j]; val yj = p[2 * j + 1]
            if ((yi > y) != (yj > y) && x < (xj - xi) * (y - yi) / (yj - yi) + xi) inside = !inside
            j = i
        }
        return inside
    }
}

/**
 * Para ile ölçülmüş bir fotoğraf: çekim bilgisi, bulunan kontur, kullanıcının verdiği kalınlık,
 * kumpas ölçüsü ve delik tipleri. Proje klasöründe measure.json olarak saklanır.
 */
class Measurement(val project: PhotoCadProject, val dir: File = project.dir) {
    // Çekim
    var coinLabel = ""
    var coinCountry = ""
    var coinDiameter = 26.15
    var coinThickness = 1.9
    /** Paranın yeri: x / en, y / boy, yarıçap / kısa kenar. Yarıçap 0: büyüklüğü bilinmiyor. */
    var hint: DoubleArray? = null
    var up: DoubleArray? = null
    /** Odak / uzun kenar; 0: bilinmiyor. */
    var focal = 0.0

    // Kullanıcının seçtikleri
    var sensitivity = 0.5
    var detail = 0.5
    var roundStep = 0.0
    var tidy = true
    var thicknessSet = false

    /** Kumpas ölçüsü: hedef (W, H, ya da "E:kaynak:kenar", "D:kaynak") ve gerçek değer; 0 yok. */
    var calTarget = ""
    var calValue = 0.0
    val holes = HashMap<Int, HoleSpec>()

    /** Yalnız bir ölçüyü değiştiren düzeltmeler: hedef -> mm. */
    val edits = LinkedHashMap<String, Double>()
    /** Kullanıcının eklediği delikler: cx, cy (parça ortasına göre, mm), çap. */
    val added = ArrayList<DoubleArray>()

    // Hesap
    var meta: DoubleArray? = null
    var raw: DoubleArray? = null
    var shapes: List<FitShape> = emptyList()
    var noise = 0.0
    var width = 0.0
    var height = 0.0
    var rot = 0.0
    var scale = 1.0
    var equalHoles = 0
    var symmetric = 0
    var error = 0.0

    val calibrated: Boolean get() = calTarget.isNotEmpty() && calValue > 0
    /** Görünüşe dik toplam ölçü. Birden çok fotoğrafta öteki görünüşlerden gelir ([span]). */
    val thickness: Double get() = span ?: project.thickness
    var span: Double? = null
    /**
     * Birden çok fotoğrafta mm -> piksel eşlemi (a, b, c, d, e, f): px = a x + b y + c, py = d x + e y + f.
     * null: tek fotoğraf, eşlem çözümden gelir.
     */
    var affine: DoubleArray? = null
    /** Kumpasla verilmiş toplam ölçüler (birden çok fotoğrafta). */
    var fixed: Set<String> = emptySet()
    val photoFile: File get() = File(dir, "photo.jpg")
    val rectFile: File get() = File(dir, "rect.jpg")

    fun isCalibrated(target: String) = target in fixed || (calibrated && calTarget == target)

    fun setCoin(c: Coins.Choice) {
        coinCountry = c.country; coinLabel = c.coin.label
        coinDiameter = c.coin.diameter; coinThickness = c.coin.thickness
    }

    // -- Hesap -------------------------------------------------------------------------

    /** Fotoğrafı baştan çözer. Dönüş: VisionNative durum kodu ve düzeltilmiş resim. */
    fun analyze(photo: Bitmap): Pair<Int, Bitmap?> {
        val h = hint ?: return VisionNative.NO_COIN to null
        val s = minOf(photo.width, photo.height)
        val f = (if (focal > 0) focal else DEFAULT_FOCAL) * max(photo.width, photo.height)
        val u = up
        val p = doubleArrayOf(
            h[0] * photo.width, h[1] * photo.height, h[2] * s, coinDiameter, coinThickness, f,
            if (u != null) 1.0 else 0.0, u?.get(0) ?: 0.0, u?.get(1) ?: 0.0, u?.get(2) ?: 1.0, sensitivity,
        )
        val r = VisionNative.analyze(photo, p) ?: return VisionNative.NO_POSE to null
        val m = r[0] as? DoubleArray ?: return VisionNative.NO_COIN to null
        meta = m
        raw = r[2] as? DoubleArray
        clearChoices()
        return m[VisionNative.M_STATUS].toInt() to (r[1] as? Bitmap)
    }

    fun segment(rect: Bitmap, x: Double, y: Double): Boolean {
        val m = meta ?: return false
        val r = VisionNative.segment(rect, m, sensitivity, x, y) ?: return false
        raw = r
        clearChoices()
        return true
    }

    /** Kontur değişince kaynak sıraları da değişir: eski seçimler geçersiz. */
    private fun clearChoices() {
        holes.clear(); edits.clear(); added.clear()
        if (calTarget != "W" && calTarget != "H") { calTarget = ""; calValue = 0.0 }
    }

    private class Fit(val head: DoubleArray, val shapes: List<FitShape>)

    private fun fit(extra: Double, step: Double): Fit? {
        val m = meta ?: return null
        val o = doubleArrayOf(
            m[VisionNative.M_MM], m[VisionNative.M_HEIGHT], m[VisionNative.M_FOOT_X], m[VisionNative.M_FOOT_Y],
            thickness, extra, detail, step, if (tidy) 1.0 else 0.0,
        )
        val d = VisionNative.fit(raw ?: return null, o) ?: return null
        val list = ArrayList<FitShape>()
        var k = 8
        repeat(d[7].toInt()) {
            val src = d[k].toInt(); val inner = d[k + 1] > 0.5; val circle = d[k + 2] > 0.5
            k += 3
            if (circle) {
                list.add(FitShape(src, inner, true, d[k], d[k + 1], d[k + 2])); k += 3
            } else {
                val n = d[k++].toInt()
                val q = k
                list.add(FitShape(src, inner, false, xs = DoubleArray(n) { d[q + 3 * it] },
                    ys = DoubleArray(n) { d[q + 3 * it + 1] }, bs = DoubleArray(n) { d[q + 3 * it + 2] }))
                k += 3 * n
            }
        }
        return Fit(d, list)
    }

    /** Hedefin (W, H, E:, D:) verilen şekillerdeki değeri; bulunamazsa 0. */
    fun value(target: String, s: List<FitShape> = shapes): Double {
        if (s.isEmpty()) return 0.0
        val b = s[0].bounds()
        if (target == "W") return b[2] - b[0]
        if (target == "H") return b[3] - b[1]
        val p = target.split(':')
        val l = s.firstOrNull { it.src == p.getOrNull(1)?.toIntOrNull() } ?: return 0.0
        if (p[0] == "D") return if (l.circle) 2 * l.r else 0.0
        val i = p.getOrNull(2)?.toIntOrNull() ?: return 0.0
        if (l.circle || i >= l.xs.size) return 0.0
        l.arc(i)?.let { return it[2] }
        val j = (i + 1) % l.xs.size
        return hypot(l.xs[j] - l.xs[i], l.ys[j] - l.ys[i])
    }

    /** Kontur + kalınlık + kumpas ölçüsü + düzeltmeler -> çizim ögeleri. Arka planda çağrılır. */
    fun compute(): Boolean {
        val m = meta ?: return false
        var extra = 1.0
        var f = fit(1.0, 0.0) ?: return false
        if (calibrated) {
            val v = value(calTarget, f.shapes)
            if (v > 0) extra = (calValue / v).coerceIn(0.5, 2.0) else { calTarget = ""; calValue = 0.0 }
        }
        if (extra != 1.0 || roundStep > 0) f = fit(extra, roundStep) ?: return false
        val list = ArrayList(f.shapes.map { it.copy() })
        noise = f.head[0]; rot = f.head[3]; scale = f.head[4]
        equalHoles = f.head[5].toInt(); symmetric = f.head[6].toInt()
        for ((k, v) in edits) stretch(list, k, v)
        val b = list[0].bounds()
        added.forEachIndexed { i, a ->
            list.add(FitShape(ADDED + i, false, true, (b[0] + b[2]) / 2 + a[0], (b[1] + b[3]) / 2 + a[1], a[2] / 2))
        }
        shapes = list
        width = b[2] - b[0]; height = b[3] - b[1]
        // Hata tahmini: paranın parça ortasına uzaklığı masada mm olarak
        val mm = m[VisionNative.M_MM]
        val c = toPixel((b[0] + b[2]) / 2, (b[1] + b[3]) / 2)
        val dist = hypot(c[0] - m[VisionNative.M_RECT_COIN_X], c[1] - m[VisionNative.M_RECT_COIN_Y]) * mm
        error = VisionNative.estimate(m, max(width, height), dist, thickness, noise, calibrated)
        return width > 0 && height > 0
    }

    /** Bir ölçüyü yerel değiştirir: ölçünün ötesindeki her şey birlikte kayar. */
    private fun stretch(s: List<FitShape>, target: String, mm: Double) {
        val old = value(target, s)
        if (old <= 0 || mm <= 0) return
        val delta = mm - old
        val vertical: Boolean
        val edge: Double
        if (target == "W" || target == "H") {
            val b = s[0].bounds()
            vertical = target == "H"
            edge = if (vertical) (b[1] + b[3]) / 2 else (b[0] + b[2]) / 2
        } else {
            val p = target.split(':')
            val l = s.firstOrNull { it.src == p[1].toInt() } ?: return
            val i = p.getOrNull(2)?.toIntOrNull() ?: return
            val j = (i + 1) % l.xs.size
            val dx = abs(l.xs[j] - l.xs[i]); val dy = abs(l.ys[j] - l.ys[i])
            vertical = when { dy < 1e-3 * max(1.0, dx) -> false; dx < 1e-3 * max(1.0, dy) -> true; else -> return }
            edge = if (vertical) max(l.ys[i], l.ys[j]) - 1e-6 else max(l.xs[i], l.xs[j]) - 1e-6
        }
        for (l in s) {
            if (l.circle) {
                if (l === s[0]) l.r = mm / 2
                else if (vertical && l.cy >= edge) l.cy += delta
                else if (!vertical && l.cx >= edge) l.cx += delta
                continue
            }
            if (vertical) for (k in l.ys.indices) { if (l.ys[k] >= edge) l.ys[k] += delta }
            else for (k in l.xs.indices) if (l.xs[k] >= edge) l.xs[k] += delta
        }
    }

    /** mm -> düzeltilmiş resim pikseli (masa düzleminde; çizim resmin üstüne böyle oturur). */
    fun toPixel(x: Double, y: Double): DoubleArray {
        affine?.let { return doubleArrayOf(it[0] * x + it[1] * y + it[2], it[3] * x + it[4] * y + it[5]) }
        val m = meta!!
        val c = cos(rot); val s = sin(rot)
        return doubleArrayOf(m[VisionNative.M_FOOT_X] + (c * x - s * y) / scale, m[VisionNative.M_FOOT_Y] + (s * x + c * y) / scale)
    }

    fun toMm(px: Double, py: Double): DoubleArray {
        affine?.let {
            val det = it[0] * it[4] - it[1] * it[3]
            val u = px - it[2]; val v = py - it[5]
            return doubleArrayOf((it[4] * u - it[1] * v) / det, (it[0] * v - it[3] * u) / det)
        }
        val m = meta!!
        val c = cos(rot); val s = sin(rot)
        val x = (px - m[VisionNative.M_FOOT_X]) * scale; val y = (py - m[VisionNative.M_FOOT_Y]) * scale
        return doubleArrayOf(c * x + s * y, -s * x + c * y)
    }

    // -- Delikler ----------------------------------------------------------------------

    /** Şeklin geçerli işlenişi: iç halkalar kullanıcı seçene kadar yok sayılır. */
    fun spec(s: FitShape): HoleSpec = holes[s.src] ?: HoleSpec(if (s.inner) HoleSpec.IGNORE else HoleSpec.THROUGH)

    /** Modele işlenecek çap. */
    fun diameter(s: FitShape): Double {
        val h = spec(s)
        return when {
            h.type == HoleSpec.THREAD && h.thread > 0 -> HoleSpec.drill(h.thread)
            h.diameter > 0 -> h.diameter
            else -> 2 * s.r
        }
    }

    /** Deliğin çevresinde görünen eş merkezli halka (havşa izi) çapı; yoksa 0. */
    fun ringAround(s: FitShape): Double {
        if (!s.circle) return 0.0
        return shapes.filter { it.inner && it.circle && it.r > s.r * 1.08 && hypot(it.cx - s.cx, it.cy - s.cy) < 0.2 * it.r }
            .minByOrNull { it.r }?.let { 2 * it.r } ?: 0.0
    }

    /** Bu iç halka bir deliğin havşa izi mi? Öyleyse o delik. */
    fun holeInside(ring: FitShape): FitShape? = shapes.drop(1).firstOrNull {
        !it.inner && it.circle && it.r < ring.r / 1.08 && hypot(it.cx - ring.cx, it.cy - ring.cy) < 0.2 * ring.r
    }

    fun sameSize(s: FitShape): List<FitShape> =
        if (!s.circle) listOf(s) else shapes.drop(1).filter { it.circle && it.inner == s.inner && abs(it.r - s.r) < 0.02 * s.r + 0.03 }

    /** Eklenen deliği siler; sonrakilerin sıraları (ve seçimleri) bir geri kayar. */
    fun removeAdded(i: Int) {
        if (i !in added.indices) return
        added.removeAt(i)
        val old = HashMap(holes)
        holes.clear()
        for ((k, v) in old) when {
            k < ADDED + i -> holes[k] = v
            k > ADDED + i -> holes[k - 1] = v
        }
    }

    /** Katı ve DXF için: çizim dizisi (y yukarı) ve döngü başına 7 sayılık özellik dizisi. */
    fun encode(): Pair<DoubleArray, DoubleArray>? {
        if (shapes.isEmpty()) return null
        val use = shapes.filterIndexed { i, s -> i == 0 || spec(s).type != HoleSpec.IGNORE }
        val o = ArrayList<Double>(); val f = ArrayList<Double>()
        o.add(use.size.toDouble())
        // Parçanın sol alt köşesi sıfır noktası olsun
        val b = shapes[0].bounds()
        val x0 = b[0]; val y0 = b[3]
        use.forEachIndexed { i, s ->
            if (s.circle) {
                o.add(1.0); o.add(s.cx - x0); o.add(y0 - s.cy); o.add(if (i == 0) s.r else diameter(s) / 2)
            } else {
                o.add(2.0); o.add(s.xs.size.toDouble())
                for (k in s.xs.indices) { o.add(s.xs[k] - x0); o.add(y0 - s.ys[k]); o.add(-s.bs[k]) }
            }
            val v = DoubleArray(7)
            v[4] = 90.0
            if (i > 0) {
                val h = spec(s)
                val deep = h.depth > 0 && h.depth < thickness - 1e-6
                when (h.type) {
                    HoleSpec.BLIND -> { if (deep) v[0] = h.depth; if (s.circle && h.tip && deep) v[5] = 1.0 }
                    HoleSpec.CBORE -> { v[1] = h.boreD; v[2] = minOf(h.boreDepth, thickness * 0.95) }
                    HoleSpec.CSINK -> { v[3] = h.sinkD; v[4] = h.sinkAngle }
                    HoleSpec.THREAD -> { v[6] = h.thread; if (deep) { v[0] = h.depth; v[5] = 1.0 } }
                }
            }
            v.forEach { f.add(it) }
        }
        return o.toDoubleArray() to f.toDoubleArray()
    }

    /**
     * Teknik resme diş bilgisi: "çap:diş" listesi (diş 0 ise düz delik). Katıda yalnız matkap çapı
     * bulunduğundan M6 (Ø5) gibi ölçüler çizimde düz delikten ancak böyle ayrılır.
     */
    fun threadHints(): String {
        val m = LinkedHashMap<String, Double>()
        shapes.drop(1).filter { it.circle }.forEach { s ->
            val h = spec(s)
            if (h.type == HoleSpec.IGNORE) return@forEach
            val k = String.format(java.util.Locale.US, "%.3f", diameter(s))
            m[k] = maxOf(m[k] ?: 0.0, if (h.type == HoleSpec.THREAD) h.thread else 0.0)
        }
        return m.entries.joinToString(";") { it.key + ":" + it.value }
    }

    // -- Saklama -----------------------------------------------------------------------

    private fun arr(a: DoubleArray) = JSONArray().apply { a.forEach { put(it) } }
    private fun JSONObject.doubles(k: String): DoubleArray? =
        optJSONArray(k)?.let { a -> DoubleArray(a.length()) { a.optDouble(it, 0.0) } }

    /** Birden çok fotoğrafın ortak çözümünden gelen şekiller; kullanıcının eklediği delikler katılır. */
    fun adopt(list: List<FitShape>, w: Double, h: Double, depth: Double, map: DoubleArray, err: Double) {
        val all = ArrayList(list)
        added.forEachIndexed { i, a -> all.add(FitShape(ADDED + i, false, true, w / 2 + a[0], h / 2 + a[1], a[2] / 2)) }
        shapes = all
        width = w; height = h; span = depth; affine = map; error = err
        scale = 1 / hypot(map[0], map[3]).coerceAtLeast(1e-9)
    }

    fun save() {
        project.save()
        dir.mkdirs()
        val o = JSONObject().apply {
            put("coin", coinLabel); put("country", coinCountry); put("coinD", coinDiameter); put("coinT", coinThickness)
            hint?.let { put("hint", arr(it)) }
            up?.let { put("up", arr(it)) }
            put("focal", focal); put("sens", sensitivity); put("detail", detail); put("round", roundStep); put("tidy", tidy)
            put("thicknessSet", thicknessSet); put("calTarget", calTarget); put("calValue", calValue)
            put("holes", JSONObject().apply { holes.forEach { (k, v) -> put(k.toString(), v.toJson()) } })
            put("edits", JSONArray().apply { edits.forEach { (k, v) -> put(JSONObject().put("k", k).put("v", v)) } })
            put("added", JSONArray().apply { added.forEach { put(arr(it)) } })
            meta?.let { put("meta", arr(it)) }
            raw?.let { r -> put("raw", JSONArray().apply { r.forEach { put((it * 1000).roundToInt() / 1000.0) } }) }
        }
        val tmp = File(dir, "measure.json.tmp")
        tmp.writeText(o.toString())
        tmp.renameTo(File(dir, "measure.json"))
    }

    companion object {
        const val ADDED = 1000
        const val DEFAULT_FOCAL = 0.78

        fun load(project: PhotoCadProject, dir: File = project.dir): Measurement? = try {
            val o = JSONObject(File(dir, "measure.json").readText())
            Measurement(project, dir).apply {
                coinLabel = o.optString("coin"); coinCountry = o.optString("country")
                coinDiameter = o.optDouble("coinD", 26.15); coinThickness = o.optDouble("coinT", 1.9)
                hint = o.doubles("hint"); up = o.doubles("up"); focal = o.optDouble("focal", 0.0)
                sensitivity = o.optDouble("sens", 0.5); detail = o.optDouble("detail", 0.5)
                roundStep = o.optDouble("round", 0.0); tidy = o.optBoolean("tidy", true)
                thicknessSet = o.optBoolean("thicknessSet")
                calTarget = o.optString("calTarget"); calValue = o.optDouble("calValue", 0.0)
                o.optJSONObject("holes")?.let { h -> for (k in h.keys()) holes[k.toInt()] = HoleSpec.fromJson(h.getJSONObject(k)) }
                o.optJSONArray("edits")?.let { a ->
                    for (i in 0 until a.length()) a.getJSONObject(i).let { edits[it.getString("k")] = it.getDouble("v") }
                }
                o.optJSONArray("added")?.let { a ->
                    for (i in 0 until a.length()) a.getJSONArray(i).let { q -> added.add(DoubleArray(3) { q.getDouble(it) }) }
                }
                meta = o.doubles("meta"); raw = o.doubles("raw")
            }
        } catch (_: Exception) {
            null
        }

        fun fmt(v: Double): String = String.format(Locale.getDefault(), "%.1f", v)

        /** Diş adı: M8; kesirli: M2,5 */
        fun threadName(m: Double): String =
            "M" + if (m == Math.rint(m)) m.toInt().toString() else String.format(Locale.getDefault(), "%.1f", m)
    }
}
