package com.mertkaradag.stepviewer.photocad

import org.json.JSONArray
import org.json.JSONObject
import java.io.File
import java.io.IOException
import kotlin.math.abs
import kotlin.math.max

/**
 * Birden çok para fotoğrafından tek parça. Kademeli parçada 0: üst, 1: ön, 2: sol yan yüz;
 * döner parçada 1: yandan, 0: uçtan. Her fotoğraf proje klasöründe kendi alt klasöründedir
 * (v0, v1, v2); ortak ayarlar multi.json'da saklanır.
 *
 * Eksenler: 0 en (X), 1 derinlik (Y), 2 yükseklik (Z); döner parçada 0 boy, 1 çap.
 */
class MultiMeasure(val project: PhotoCadProject) {
    /** Görünüşlerin kesişiminde kalan, şekli fotoğraflardan kesinleşmeyen çıkıntı. */
    class Block(val v: DoubleArray, val seen: Boolean, val ask: Boolean, val state: Int) {
        val view get() = v[0].toInt()
    }

    val turned: Boolean get() = project.mode == PhotoCadNative.MODE_TURNED
    /** Çekim sırası. */
    val order: IntArray get() = if (turned) intArrayOf(1, 0) else intArrayOf(0, 1, 2)

    val shots = arrayOfNulls<Measurement>(3)
    val skipped = BooleanArray(3)
    /** Kullanıcının kenar çizgisini onayladığı fotoğraflar. */
    val approved = BooleanArray(3)

    var roundStep = 0.0
    var tidy = true
    val caliper = DoubleArray(3)
    /** Yalnız bir ölçüyü değiştirenler: eksen, from, to, değer. */
    val edits = ArrayList<DoubleArray>()
    /** Çıkıntı seçimleri: görünüş, u, v, yükseklik, durum (0 köşeli, 1 yuvarlak, 2 yok). */
    val choices = ArrayList<DoubleArray>()

    /** Fotoğraflardan birlikte bulunan eğimler (durum + 3 x 3); fotoğraf değişmedikçe yeniden aranmaz. */
    private val tilts = DoubleArray(10)

    // Sonuç
    var ok = false
    val size = DoubleArray(3)
    val error = DoubleArray(3)
    val diff = DoubleArray(3)
    val mismatch = BooleanArray(3)
    var fit = 0.0
    var inconsistency = 0.0
    var hull = 0.0
    var tilt = 0.0
    var notRound = false
    var profile = DoubleArray(0)
    var blocks: List<Block> = emptyList()
    val back = BooleanArray(3)

    val calibrated: Boolean get() = caliper.any { it > 0 }
    val worstError: Double get() = error.maxOrNull() ?: 0.0

    /** Sıradaki eksik fotoğraf; hepsi tamamsa -1. */
    fun missing(): Int = order.firstOrNull { !skipped[it] && !(approved[it] && shots[it]?.raw != null) } ?: -1

    /** Görünüşün yatay (0) ve dikey (1) kenarının ekseni. */
    fun axis(view: Int, k: Int): Int = when {
        turned -> if (view == 1 && k == 0) 0 else 1
        view == 0 -> k
        view == 1 -> if (k == 0) 0 else 2
        else -> if (k == 0) 1 else 2
    }

    private fun depth(view: Int): Double = when {
        turned -> if (view == 0) size[0] else size[1]
        else -> size[2 - view]
    }

    /** Arka planda çağrılır. false: fotoğraflardan ortak parça çıkmadı. */
    fun compute(): Boolean {
        ok = false
        val raws = arrayOfNulls<DoubleArray>(3)
        val metas = arrayOfNulls<DoubleArray>(3)
        for (v in 0..2) shots[v]?.takeIf { !skipped[v] && approved[v] }?.let { raws[v] = it.raw; metas[v] = it.meta }
        val o = ArrayList<Double>()
        o.add(if (tidy) 1.0 else 0.0); o.add(roundStep)
        caliper.forEach { o.add(it) }
        for (v in 0..2) o.add(shots[v]?.detail ?: 0.5)
        o.add(edits.size.toDouble()); edits.forEach { e -> e.forEach { o.add(it) } }
        o.add(choices.size.toDouble()); choices.forEach { c -> c.forEach { o.add(it) } }
        o.add(tilts[0]); for (i in 1..9) o.add(tilts[i])
        val d = VisionNative.fuse(turned, raws, metas, o.toDoubleArray()) ?: return false
        var k = 0
        fun next() = d[k++]
        for (i in 0..2) size[i] = next()
        for (i in 0..2) error[i] = next()
        for (i in 0..2) diff[i] = next()
        for (i in 0..2) mismatch[i] = next() > 0.5
        fit = next(); inconsistency = next(); hull = next(); tilt = next()
        next() // uç ters: görünüşün karşı yüz bayrağında da var
        notRound = next() > 0.5
        val np = next().toInt()
        profile = DoubleArray(3 * np) { next() }
        blocks = List(next().toInt()) {
            val v = DoubleArray(7) { next() }
            Block(v, next() > 0.5, next() > 0.5, next().toInt())
        }
        for (v in 0..2) {
            val present = next() > 0.5
            next() // kaç çeyrek dönüş: piksel eşleminde zaten var
            back[v] = next() > 0.5
            val noise = next()
            val px = DoubleArray(6) { next() }
            val n = next().toInt()
            // Çekirdek v yukarı, ekran y aşağı kullanır: y = yükseklik - v
            val w = if (turned && v == 0) size[1] else size[axis(v, 0)]
            val h = size[axis(v, 1)]
            val list = ArrayList<FitShape>()
            repeat(n) {
                val src = next().toInt(); val inner = next() > 0.5; val boss = next() > 0.5
                val s = if (next() > 0.5) {
                    val cx = next(); val cy = next(); val r = next()
                    FitShape(src, inner, true, cx, h - cy, r)
                } else {
                    val m = next().toInt()
                    val xs = DoubleArray(m); val ys = DoubleArray(m); val bs = DoubleArray(m)
                    for (i in 0 until m) { xs[i] = next(); ys[i] = h - next(); bs[i] = -next() }
                    FitShape(src, inner, false, xs = xs, ys = ys, bs = bs)
                }
                if (next() > 0.5) s.image = if (s.circle) FitShape(src, inner, true, next(), next(), next()) else {
                    val m = next().toInt()
                    val x = DoubleArray(m); val y = DoubleArray(m); val e = IntArray(m)
                    for (i in 0 until m) { x[i] = next(); y[i] = next(); e[i] = next().toInt() }
                    FitShape(src, inner, false, xs = x, ys = y, bs = DoubleArray(m)).also { it.edges = e }
                }
                if (!boss) list.add(s)
            }
            val shot = shots[v] ?: continue
            if (!present || list.isEmpty()) continue
            shot.noise = noise
            val map = doubleArrayOf(px[0], -px[1], px[2] + px[1] * h, px[3], -px[4], px[5] + px[4] * h)
            shot.adopt(list, w, h, depth(v), map, max(error[axis(v, 0)], error[axis(v, 1)]))
            shot.fixed = setOfNotNull("W".takeIf { caliper[axis(v, 0)] > 0 }, "H".takeIf { caliper[axis(v, 1)] > 0 })
        }
        for (i in tilts.indices) tilts[i] = next()
        ok = size.all { it > 0 }
        return ok
    }

    /** Dokunulan yatay / dikey kenarın ekseni ve iki ucu (mm); eğik kenarda ve yayda null. */
    fun span(view: Int, target: String): DoubleArray? {
        val s = shots[view] ?: return null
        val p = target.split(':')
        val l = s.shapes.firstOrNull { it.src == p.getOrNull(1)?.toIntOrNull() } ?: return null
        val i = p.getOrNull(2)?.toIntOrNull() ?: return null
        if (l.circle || i >= l.xs.size || abs(l.bs[i]) > 1e-9) return null
        val j = (i + 1) % l.xs.size
        val dx = abs(l.xs[j] - l.xs[i]); val dy = abs(l.ys[j] - l.ys[i])
        return when {
            dy < 0.02 && dx > 0.05 -> {
                val a = minOf(l.xs[i], l.xs[j]); val b = max(l.xs[i], l.xs[j])
                // Sol yan görünüşte yatay eksen arkadan öne: u = D - Y
                if (!turned && view == 2) doubleArrayOf(1.0, size[1] - b, size[1] - a) else doubleArrayOf(axis(view, 0).toDouble(), a, b)
            }
            dx < 0.02 && dy > 0.05 && !(turned && view == 1) ->
                doubleArrayOf(axis(view, 1).toDouble(), s.height - max(l.ys[i], l.ys[j]), s.height - minOf(l.ys[i], l.ys[j]))
            else -> null
        }
    }

    /** Döner parçada dokunulan yatay kenarın çapı; yoksa 0. */
    fun diameterAt(target: String): Double {
        val s = shots[1] ?: return 0.0
        val p = target.split(':')
        val l = s.shapes.firstOrNull() ?: return 0.0
        val i = p.getOrNull(2)?.toIntOrNull() ?: return 0.0
        if (!turned || l.circle || i >= l.xs.size || abs(l.bs[i]) > 1e-9) return 0.0
        val j = (i + 1) % l.xs.size
        return if (abs(l.ys[i] - l.ys[j]) < 0.02) 2 * abs(l.ys[i] - s.height / 2) else 0.0
    }

    fun setEdit(axis: Int, from: Double, to: Double, value: Double) {
        edits.add(doubleArrayOf(axis.toDouble(), from, to, value))
    }

    fun choose(b: Block, state: Int) {
        val u = (b.v[1] + b.v[3]) / 2; val v = (b.v[2] + b.v[4]) / 2; val h = (b.v[5] + b.v[6]) / 2
        choices.removeAll { it[0] == b.v[0] && abs(it[1] - u) < 2 && abs(it[2] - v) < 2 && abs(it[3] - h) < 2 }
        choices.add(doubleArrayOf(b.v[0], u, v, h, state.toDouble()))
    }

    /** Fotoğraf değişti: yerlerine göre tanınan seçimler geçersiz; kumpas ölçüsü parçaya aittir, kalır. */
    fun forget() { edits.clear(); choices.clear(); tilts.fill(0.0); ok = false }

    /** Eksenin göründüğü (çekilmiş) fotoğraflar. */
    fun viewsOf(axis: Int): List<Int> = order.filter { v -> !skipped[v] && shots[v]?.affine != null && (axis(v, 0) == axis || axis(v, 1) == axis) }

    /** Çıkıntının kendi görünüşündeki dikdörtgeni (x0, y0, x1, y1; mm, y aşağı). */
    fun rectOf(b: Block): DoubleArray {
        val h = shots[b.view]?.height ?: 0.0
        return doubleArrayOf(b.v[1], h - b.v[4], b.v[3], h - b.v[2])
    }

    @Throws(IOException::class)
    fun build(out: File): DoubleArray {
        val sketches = arrayOfNulls<DoubleArray>(3)
        val features = arrayOfNulls<DoubleArray>(3)
        for (v in 0..2) {
            if (skipped[v]) continue
            val (s, f) = shots[v]?.takeIf { it.affine != null }?.encode() ?: continue
            sketches[v] = s; features[v] = f
        }
        val p = ArrayList<Double>()
        back.forEach { p.add(if (it) 1.0 else 0.0) }
        size.forEach { p.add(it) }
        p.add(hull)
        p.add((profile.size / 3).toDouble()); profile.forEach { p.add(it) }
        p.add(blocks.size.toDouble())
        for (b in blocks) { b.v.forEach { p.add(it) }; p.add(b.state.toDouble()) }
        return PhotoCadNative.buildViews(sketches, features, p.toDoubleArray(), out.absolutePath, project.name)
    }

    /** Bütün görünüşlerdeki dişler (bkz. [Measurement.threadHints]). */
    fun threadHints(): String = (0..2).filter { !skipped[it] }.mapNotNull { shots[it]?.takeIf { s -> s.shapes.size > 1 }?.threadHints() }
        .filter { it.isNotEmpty() }.joinToString(";")

    // -- Saklama ----------------------------------------------------------------------------

    private fun arr(a: DoubleArray) = JSONArray().apply { a.forEach { put(it) } }
    private fun flags(a: BooleanArray) = JSONArray().apply { a.forEach { put(it) } }

    fun save() {
        project.save()
        for (s in shots) s?.save()
        val o = JSONObject().apply {
            put("round", roundStep); put("tidy", tidy); put("caliper", arr(caliper))
            put("skipped", flags(skipped)); put("approved", flags(approved))
            put("edits", JSONArray().apply { edits.forEach { put(arr(it)) } })
            put("choices", JSONArray().apply { choices.forEach { put(arr(it)) } })
            put("tilts", arr(tilts))
        }
        val tmp = File(project.dir, "multi.json.tmp")
        tmp.writeText(o.toString())
        tmp.renameTo(File(project.dir, "multi.json"))
    }

    companion object {
        fun dir(project: PhotoCadProject, view: Int) = File(project.dir, "v$view")

        fun load(project: PhotoCadProject): MultiMeasure = MultiMeasure(project).apply {
            for (v in 0..2) if (File(dir(project, v), "measure.json").exists()) shots[v] = Measurement.load(project, dir(project, v))
            try {
                val f = File(project.dir, "multi.json")
                if (!f.exists()) return@apply
                val o = JSONObject(f.readText())
                roundStep = o.optDouble("round", 0.0); tidy = o.optBoolean("tidy", true)
                o.optJSONArray("caliper")?.let { a -> for (i in 0..2) caliper[i] = a.optDouble(i, 0.0) }
                o.optJSONArray("skipped")?.let { a -> for (i in 0..2) skipped[i] = a.optBoolean(i) }
                o.optJSONArray("approved")?.let { a -> for (i in 0..2) approved[i] = a.optBoolean(i) }
                fun list(k: String, n: Int, to: ArrayList<DoubleArray>) {
                    val a = o.optJSONArray(k) ?: return
                    for (i in 0 until a.length()) a.getJSONArray(i).let { q -> if (q.length() == n) to.add(DoubleArray(n) { q.getDouble(it) }) }
                }
                o.optJSONArray("tilts")?.let { a -> if (a.length() == tilts.size) for (i in tilts.indices) tilts[i] = a.optDouble(i, 0.0) }
                list("edits", 4, edits); list("choices", 5, choices)
            } catch (_: Exception) {
            }
        }
    }
}
