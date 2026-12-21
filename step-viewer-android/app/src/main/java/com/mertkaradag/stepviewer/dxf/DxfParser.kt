package com.mertkaradag.stepviewer.dxf

import java.io.BufferedReader
import java.io.File
import java.io.IOException
import java.io.InputStreamReader
import java.nio.charset.Charset
import java.nio.charset.CodingErrorAction
import java.nio.charset.StandardCharsets
import kotlin.math.PI
import kotlin.math.abs
import kotlin.math.atan
import kotlin.math.atan2
import kotlin.math.ceil
import kotlin.math.cos
import kotlin.math.floor
import kotlin.math.hypot
import kotlin.math.max
import kotlin.math.min
import kotlin.math.sin
import kotlin.math.sqrt
import kotlin.math.tan

/**
 * ASCII DXF okuyucu (Android'e bağımlı değil, JVM'de test edilebilir).
 *
 * Model alanını (boşsa kâğıt alanını) 2D çizgi parçalarına, dolgulara ve yazılara çevirir:
 * LINE, (LW)POLYLINE (yay / bulge dahil), CIRCLE, ARC, ELLIPSE, SPLINE, TEXT, MTEXT, INSERT
 * (iç içe bloklar, dizi, ATTRIB), DIMENSION (ölçü bloğu), HATCH (dolu + desen çizgileri),
 * SOLID, TRACE, 3DFACE, LEADER, POLYFACE / POLYMESH. Koordinatlar ilk noktaya göre kaydırılır
 * ([originX], [originY]) ki büyük harita koordinatları float hassasiyetini bozmasın.
 */
class DxfDrawing(
    val layers: List<DxfLayer>,
    val batches: List<DxfBatch>,
    val fills: List<DxfFill>,
    val texts: List<DxfText>,
    /** Yakalama noktaları (uç, merkez, köşe), kaydırılmış koordinatta x,y çiftleri. */
    val snaps: FloatArray,
    val originX: Double,
    val originY: Double,
    val minX: Float, val minY: Float, val maxX: Float, val maxY: Float,
    val insUnits: Int,
    val version: String,
    val entityCount: Int,
    val segmentCount: Int,
    val paperSpace: Boolean,
    val truncated: Boolean,
    val skipped: Map<String, Int>,
) {
    val isEmpty: Boolean get() = segmentCount == 0 && fills.isEmpty() && texts.isEmpty()
    val width: Float get() = maxX - minX
    val height: Float get() = maxY - minY
}

class DxfLayer(val name: String, val color: Int, val initiallyVisible: Boolean)

/** Aynı katman ve renkteki çizgi parçaları (x1,y1,x2,y2) ve sınır kutusu. */
class DxfBatch(val layer: Int, val color: Int, val segs: FloatArray, val minX: Float, val minY: Float, val maxX: Float, val maxY: Float)

/** Dolu alan: bir veya daha fazla kapalı halka (çift-tek kuralı). */
class DxfFill(val layer: Int, val color: Int, val rings: List<FloatArray>)

/**
 * Yazı. [h] büyük harf yüksekliği (çizim birimi), [rot] derece (saat yönü tersi).
 * [ha] 0 sol / 1 orta / 2 sağ; [va] 0 taban çizgisi / 1 alt / 2 orta / 3 üst.
 * Birden çok satır (MTEXT) [lines] içinde, satır aralığı [lineSpacing].
 */
class DxfText(
    val layer: Int, val color: Int, val x: Float, val y: Float, val h: Float, val rot: Float,
    val ha: Int, val va: Int, val widthFactor: Float, val lines: List<String>, val lineSpacing: Float,
)

object DxfParser {

    /** Çok büyük dosyalarda bellek sınırı (çizgi parçası). */
    var maxSegments = 3_000_000

    @Throws(IOException::class)
    fun parse(file: File): DxfDrawing {
        val head = ByteArray(minOf(file.length(), 4L shl 20).toInt())
        file.inputStream().use { s ->
            var off = 0
            while (off < head.size) {
                val n = s.read(head, off, head.size - off)
                if (n < 0) break
                off += n
            }
        }
        if (String(head, 0, minOf(22, head.size), StandardCharsets.ISO_8859_1).startsWith("AutoCAD Binary DXF")) {
            throw IOException("dxf_binary")
        }
        val latin = String(head, StandardCharsets.ISO_8859_1)
        if (!latin.contains("SECTION")) throw IOException("dxf_invalid")
        val ver = headerValue(latin, "\$ACADVER") ?: ""
        val cp = headerValue(latin, "\$DWGCODEPAGE") ?: ""
        val charset = pickCharset(file, ver, cp)
        val reader = BufferedReader(InputStreamReader(file.inputStream(), charset.newDecoder()
            .onMalformedInput(CodingErrorAction.REPLACE).onUnmappableCharacter(CodingErrorAction.REPLACE)), 1 shl 16)
        return reader.use { Parser(it, ver).run() }
    }

    private fun headerValue(text: String, name: String): String? {
        val i = text.indexOf(name)
        if (i < 0) return null
        // $NAME \n code \n value
        val lines = text.substring(i, minOf(text.length, i + 200)).split('\n')
        return lines.getOrNull(2)?.trim()
    }

    private fun pickCharset(file: File, ver: String, cp: String): Charset {
        val num = ver.removePrefix("AC").toIntOrNull() ?: 0
        if (num >= 1021) return StandardCharsets.UTF_8
        // Eski sürüm: önce geçerli UTF-8 mi bak (bazı programlar yine de UTF-8 yazar), değilse kod sayfası.
        if (looksLikeUtf8(file)) return StandardCharsets.UTF_8
        val win = Regex("(?i)ANSI_(\\d+)").find(cp)?.groupValues?.get(1)
        val name = when {
            win != null -> "windows-$win"
            cp.equals("DOS857", true) -> "IBM857"
            cp.startsWith("DOS", true) -> "IBM" + cp.substring(3)
            else -> "windows-1252"
        }
        // Türkçe Windows'ta kaydedilip ANSI_1252 diye işaretlenmiş dosyalar: ı ş ğ İ Ş Ğ baytları
        // 1252'de ý þ ð Ý Þ Ð olur ve Batı dillerinde nadirdir.
        if (name == "windows-1252" && looksTurkish(file)) return Charset.forName("windows-1254")
        return try {
            Charset.forName(name)
        } catch (_: Exception) {
            Charset.forName("windows-1252")
        }
    }

    private fun looksTurkish(file: File): Boolean = try {
        var tr = 0
        file.inputStream().buffered().use { s ->
            while (true) {
                val b = s.read()
                if (b < 0) break
                when (b) { 0xFD, 0xFE, 0xF0, 0xDD, 0xDE, 0xD0 -> tr++ }
            }
        }
        tr > 0
    } catch (_: Exception) {
        false
    }

    private fun looksLikeUtf8(file: File): Boolean {
        val dec = StandardCharsets.UTF_8.newDecoder()
            .onMalformedInput(CodingErrorAction.REPORT).onUnmappableCharacter(CodingErrorAction.REPORT)
        return try {
            file.inputStream().use { s ->
                val bytes = s.readBytes()
                var high = false
                for (b in bytes) if (b < 0) { high = true; break }
                if (!high) return false
                dec.decode(java.nio.ByteBuffer.wrap(bytes))
                true
            }
        } catch (_: Exception) {
            false
        }
    }

    // ------------------------------------------------------------------ ACI renkleri

    private val ACI: IntArray = IntArray(256).also { t ->
        val base = intArrayOf(
            0x000000, 0xFF0000, 0xFFFF00, 0x00FF00, 0x00FFFF, 0x0000FF, 0xFF00FF, 0xFFFFFF, 0x808080, 0xC0C0C0,
        )
        for (i in 0..9) t[i] = base[i]
        val vals = intArrayOf(255, 204, 153, 127, 76)
        for (i in 10..249) {
            val hue = (i / 10 - 1) * 15.0
            val v = vals[(i % 10) / 2] / 255.0
            val s = if (i % 2 == 0) 1.0 else 0.5
            t[i] = hsv(hue, s, v)
        }
        val greys = intArrayOf(0x333333, 0x505050, 0x696969, 0x828282, 0xBEBEBE, 0xFFFFFF)
        for (i in 250..255) t[i] = greys[i - 250]
    }

    private fun hsv(h: Double, s: Double, v: Double): Int {
        val c = v * s
        val hp = (h % 360.0) / 60.0
        val x = c * (1 - abs(hp % 2 - 1))
        val (r, g, b) = when {
            hp < 1 -> Triple(c, x, 0.0)
            hp < 2 -> Triple(x, c, 0.0)
            hp < 3 -> Triple(0.0, c, x)
            hp < 4 -> Triple(0.0, x, c)
            hp < 5 -> Triple(x, 0.0, c)
            else -> Triple(c, 0.0, x)
        }
        val m = v - c
        fun ch(d: Double) = ((d + m) * 255 + 0.5).toInt().coerceIn(0, 255)
        return (ch(r) shl 16) or (ch(g) shl 8) or ch(b)
    }

    fun aciColor(i: Int): Int = 0xFF000000.toInt() or ACI[abs(i).coerceIn(0, 255)]

    // ------------------------------------------------------------------ Yazı biçim kodları

    /** TEXT içindeki %%c, %%d, %%p ve \U+XXXX kodları. */
    fun decodeText(s: String): String {
        if (s.indexOf('%') < 0 && s.indexOf('\\') < 0) return s
        val sb = StringBuilder(s.length)
        var i = 0
        while (i < s.length) {
            val c = s[i]
            if (c == '%' && i + 2 < s.length && s[i + 1] == '%') {
                when (val k = s[i + 2].lowercaseChar()) {
                    'c' -> { sb.append('Ø'); i += 3 }
                    'd' -> { sb.append('°'); i += 3 }
                    'p' -> { sb.append('±'); i += 3 }
                    'u', 'o', 'k' -> i += 3
                    '%' -> { sb.append('%'); i += 3 }
                    else -> if (k.isDigit()) {
                        var j = i + 2
                        while (j < s.length && j < i + 5 && s[j].isDigit()) j++
                        sb.append(s.substring(i + 2, j).toInt().toChar())
                        i = j
                    } else {
                        sb.append(c); i++
                    }
                }
                continue
            }
            if (c == '\\' && i + 6 < s.length + 1 && s.startsWith("\\U+", i) && i + 7 <= s.length) {
                val cp = s.substring(i + 3, i + 7).toIntOrNull(16)
                if (cp != null) {
                    sb.append(cp.toChar()); i += 7; continue
                }
            }
            sb.append(c)
            i++
        }
        return sb.toString()
    }

    /** MTEXT biçim kodlarını temizler, satırlara böler. */
    fun mtextLines(raw: String): List<String> {
        val sb = StringBuilder(raw.length)
        var i = 0
        val s = raw
        while (i < s.length) {
            val c = s[i]
            if (c == '\\' && i + 1 < s.length) {
                val k = s[i + 1]
                when (k) {
                    'P' -> { sb.append('\n'); i += 2 }
                    'X' -> { sb.append('\n'); i += 2 }
                    '~' -> { sb.append(' '); i += 2 }
                    '\\', '{', '}' -> { sb.append(k); i += 2 }
                    'U' -> {
                        val cp = if (i + 7 <= s.length && s[i + 2] == '+') s.substring(i + 3, i + 7).toIntOrNull(16) else null
                        if (cp != null) { sb.append(cp.toChar()); i += 7 } else i += 2
                    }
                    'S' -> {
                        val end = s.indexOf(';', i + 2).let { if (it < 0) s.length else it }
                        val body = s.substring(i + 2, end)
                        val parts = body.split('^', '/', '#')
                        sb.append(parts.joinToString("/") { it.trim() })
                        i = end + 1
                    }
                    'A', 'C', 'c', 'F', 'f', 'H', 'h', 'Q', 'q', 'T', 't', 'W', 'w', 'p' -> {
                        val end = s.indexOf(';', i + 2)
                        i = if (end < 0) s.length else end + 1
                    }
                    'L', 'l', 'O', 'o', 'K', 'k', 'N' -> i += 2
                    else -> { i += 2 }
                }
                continue
            }
            if (c == '{' || c == '}') { i++; continue }
            if (c == '^' && i + 1 < s.length && s[i + 1] == 'I') { sb.append(' '); i += 2; continue }
            sb.append(c)
            i++
        }
        return decodeText(sb.toString()).split('\n')
    }

    // ------------------------------------------------------------------ Grup kodu okuyucu

    /** Bir varlığın tüm grup kodları (sırasıyla). */
    class Ent(val type: String) {
        var codes = IntArray(16)
        val vals = ArrayList<String>(16)
        val n: Int get() = vals.size
        var children: ArrayList<Ent>? = null

        fun add(code: Int, v: String) {
            if (vals.size == codes.size) codes = codes.copyOf(codes.size * 2)
            codes[vals.size] = code
            vals.add(v)
        }

        fun idx(code: Int): Int {
            for (k in 0 until n) if (codes[k] == code) return k
            return -1
        }

        fun s(code: Int, def: String = ""): String = idx(code).let { if (it < 0) def else vals[it] }
        fun d(code: Int, def: Double = 0.0): Double = idx(code).let { if (it < 0) def else vals[it].trim().toDoubleOrNull() ?: def }
        fun i(code: Int, def: Int = 0): Int = idx(code).let {
            if (it < 0) def else vals[it].trim().let { v -> v.toIntOrNull() ?: v.toDoubleOrNull()?.toInt() ?: def }
        }
        fun has(code: Int) = idx(code) >= 0
        fun dv(k: Int) = vals[k].trim().toDoubleOrNull() ?: 0.0
    }

    private class Block(val name: String, val baseX: Double, val baseY: Double, val ents: List<Ent>)

    /** 2D afin dönüşüm: x' = a x + c y + e, y' = b x + d y + f. */
    private class M(val a: Double, val b: Double, val c: Double, val d: Double, val e: Double, val f: Double) {
        fun x(px: Double, py: Double) = a * px + c * py + e
        fun y(px: Double, py: Double) = b * px + d * py + f
        fun mul(o: M) = M( // this * o
            a * o.a + c * o.b, b * o.a + d * o.b,
            a * o.c + c * o.d, b * o.c + d * o.d,
            a * o.e + c * o.f + e, b * o.e + d * o.f + f,
        )
        val det get() = a * d - b * c

        companion object {
            val I = M(1.0, 0.0, 0.0, 1.0, 0.0, 0.0)
            fun t(x: Double, y: Double) = M(1.0, 0.0, 0.0, 1.0, x, y)
            fun r(deg: Double): M {
                val r = deg * PI / 180
                val cs = cos(r); val sn = sin(r)
                return M(cs, sn, -sn, cs, 0.0, 0.0)
            }
            fun s(x: Double, y: Double) = M(x, 0.0, 0.0, y, 0.0, 0.0)

            /** OCS -> WCS (keyfi eksen algoritması), z yükseklikle; sonuç XY'ye izdüşürülür. */
            fun ocs(nx: Double, ny: Double, nz: Double, elev: Double = 0.0): M {
                if (abs(nx) < 1e-12 && abs(ny) < 1e-12 && nz > 0) return I
                val len = sqrt(nx * nx + ny * ny + nz * nz).takeIf { it > 1e-12 } ?: return I
                val zx = nx / len; val zy = ny / len; val zz = nz / len
                val lim = 1.0 / 64
                // Ax = (Wy veya Wz) x N
                val (ax0, ay0, az0) = if (abs(zx) < lim && abs(zy) < lim) {
                    Triple(zz, 0.0, -zx) // Wy x N = (0,1,0)x(zx,zy,zz)
                } else {
                    Triple(-zy, zx, 0.0) // Wz x N
                }
                val al = sqrt(ax0 * ax0 + ay0 * ay0 + az0 * az0)
                val axx = ax0 / al; val axy = ay0 / al; val axz = az0 / al
                // Ay = N x Ax
                val ayx = zy * axz - zz * axy
                val ayy = zz * axx - zx * axz
                return M(axx, axy, ayx, ayy, elev * zx, elev * zy)
            }
        }
    }

    // ------------------------------------------------------------------ Asıl okuyucu

    private class Parser(private val r: BufferedReader, private val version: String) {
        private var code = 0
        private var value = ""
        private var peeked = false
        private var eof = false

        private val layerNames = ArrayList<String>()
        private val layerIndex = HashMap<String, Int>()
        private val layerColor = ArrayList<Int>()
        private val layerVisible = ArrayList<Boolean>()
        private val blocks = HashMap<String, Block>()
        private var insUnits = 0

        private val model = Out()
        private val paper = Out()
        private var entityCount = 0
        private val skipped = HashMap<String, Int>()

        private var hasOrigin = false
        private var ox = 0.0
        private var oy = 0.0

        private fun next(): Boolean {
            if (peeked) { peeked = false; return !eof }
            val c = r.readLine() ?: run { eof = true; return false }
            val v = r.readLine() ?: run { eof = true; return false }
            code = c.trim().toIntOrNull() ?: run {
                // Bozuk satır: atla
                -1
            }
            value = v
            return true
        }

        private fun pushBack() { peeked = true }

        fun run(): DxfDrawing {
            while (next()) {
                if (code == 0 && value.trim() == "SECTION") {
                    if (!next()) break
                    when (value.trim()) {
                        "HEADER" -> readHeader()
                        "TABLES" -> readTables()
                        "BLOCKS" -> readBlocks()
                        "ENTITIES" -> readEntities()
                        else -> skipSection()
                    }
                } else if (code == 0 && value.trim() == "EOF") break
            }
            return finish()
        }

        private fun skipSection() {
            while (next()) if (code == 0 && value.trim() == "ENDSEC") return
        }

        private val ext = DoubleArray(4) { Double.NaN }

        private fun readHeader() {
            readHeaderPairs()
            val w = ext[2] - ext[0]; val h = ext[3] - ext[1]
            if (w.isFinite() && h.isFinite() && w > 0 && h > 0 && w < 1e12 && h < 1e12) chordTol = hypot(w, h) * 2e-5
        }

        private fun readHeaderPairs() {
            var cur = ""
            while (next()) {
                if (code == 0 && value.trim() == "ENDSEC") return
                if (code == 9) cur = value.trim()
                else if (cur == "\$INSUNITS" && code == 70) insUnits = value.trim().toIntOrNull() ?: 0
                else if (cur == "\$EXTMIN" || cur == "\$EXTMAX") {
                    val v = value.trim().toDoubleOrNull()
                    if (v != null && (code == 10 || code == 20)) ext[(if (cur == "\$EXTMAX") 2 else 0) + (code / 10 - 1)] = v
                }
            }
        }

        private fun readTables() {
            while (next()) {
                if (code != 0) continue
                when (value.trim()) {
                    "ENDSEC" -> return
                    "LAYER" -> {
                        val e = readEntBody("LAYER")
                        val name = e.s(2)
                        if (name.isNotEmpty() && name !in layerIndex) {
                            val aci = e.i(62, 7)
                            val tc = if (e.has(420)) (0xFF000000.toInt() or (e.i(420) and 0xFFFFFF)) else aciColor(if (aci == 0) 7 else aci)
                            val frozen = e.i(70) and 1 != 0
                            addLayer(name, tc, aci >= 0 && !frozen)
                        }
                    }
                }
            }
        }

        private fun addLayer(name: String, color: Int, visible: Boolean): Int {
            val i = layerNames.size
            layerNames += name
            layerIndex[name] = i
            layerColor += color
            layerVisible += visible
            return i
        }

        private fun layerOf(name: String): Int =
            layerIndex[name] ?: layerIndex.entries.firstOrNull { it.key.equals(name, true) }?.value
            ?: addLayer(name, aciColor(7), true)

        /** Sonraki 0 koduna kadar okur (0 kodu geri bırakılır). */
        private fun readEntBody(type: String): Ent {
            val e = Ent(type)
            while (next()) {
                if (code == 0) { pushBack(); break }
                e.add(code, value)
            }
            return e
        }

        /** Bir varlık okur; POLYLINE / INSERT'in VERTEX / ATTRIB alt varlıklarını da toplar. */
        private fun readEntity(type: String): Ent {
            val e = readEntBody(type)
            val takesChildren = type == "POLYLINE" || (type == "INSERT" && e.i(66) == 1)
            if (takesChildren) {
                val kids = ArrayList<Ent>()
                while (next()) {
                    if (code != 0) continue
                    val t = value.trim()
                    if (t == "SEQEND") { readEntBody(t); break }
                    if (t == "VERTEX" || t == "ATTRIB") kids += readEntBody(t)
                    else { pushBack(); break }
                }
                e.children = kids
            }
            return e
        }

        private fun readBlocks() {
            while (next()) {
                if (code != 0) continue
                when (value.trim()) {
                    "ENDSEC" -> return
                    "BLOCK" -> {
                        val head = readEntBody("BLOCK")
                        val ents = ArrayList<Ent>()
                        while (next()) {
                            if (code != 0) continue
                            val t = value.trim()
                            if (t == "ENDBLK") { readEntBody(t); break }
                            if (t == "ENDSEC") { pushBack(); break }
                            ents += readEntity(t)
                        }
                        val name = head.s(2)
                        if (name.isNotEmpty()) blocks[name.uppercase()] = Block(name, head.d(10), head.d(20), ents)
                    }
                }
            }
        }

        private fun readEntities() {
            while (next()) {
                if (code != 0) continue
                val t = value.trim()
                if (t == "ENDSEC") return
                val e = readEntity(t)
                entityCount++
                val out = if (e.i(67) == 1) paper else model
                draw(e, M.I, out, null, null, 0)
            }
        }

        // -------------------------------------------------------------- Çıktı

        class Out {
            val batches = HashMap<Long, FB>()
            val fills = ArrayList<DxfFill>()
            val texts = ArrayList<DxfText>()
            val snaps = FB()
            var segs = 0
            var truncated = false
        }

        class FB {
            var a = FloatArray(64)
            var n = 0
            fun add(v: Float) {
                if (n == a.size) a = a.copyOf(a.size * 2)
                a[n++] = v
            }
            fun toArray() = a.copyOf(n)
        }

        private fun px(x: Double, y: Double): Float {
            if (!hasOrigin) { hasOrigin = true; ox = x; oy = y }
            return (x - ox).toFloat()
        }
        private fun py(y: Double): Float = (y - oy).toFloat()

        /** Bir katman / renk / dönüşüm bağlamında nokta dizisini çizgi parçalarına ekler. */
        private inner class Pen(val out: Out, val layer: Int, val color: Int, val m: M) {
            private val fb: FB = out.batches.getOrPut((layer.toLong() shl 32) or (color.toLong() and 0xFFFFFFFFL)) { FB() }
            private var lx = 0f
            private var ly = 0f
            private var started = false

            fun moveTo(x: Double, y: Double) {
                val wx = m.x(x, y); val wy = m.y(x, y)
                lx = px(wx, wy); ly = py(wy)
                started = true
            }

            fun lineTo(x: Double, y: Double) {
                val wx = m.x(x, y); val wy = m.y(x, y)
                val nx = px(wx, wy); val ny = py(wy)
                if (started) {
                    if (out.segs < maxSegments) {
                        fb.add(lx); fb.add(ly); fb.add(nx); fb.add(ny)
                        out.segs++
                    } else out.truncated = true
                }
                lx = nx; ly = ny; started = true
            }

            fun snap(x: Double, y: Double) {
                if (out.snaps.n > 4_000_000) return
                val wx = m.x(x, y); val wy = m.y(x, y)
                out.snaps.add(px(wx, wy)); out.snaps.add(py(wy))
            }

            fun line(x1: Double, y1: Double, x2: Double, y2: Double) {
                moveTo(x1, y1); lineTo(x2, y2)
            }
        }

        private fun resolve(e: Ent, parentLayer: Int?, parentColor: Int?): Pair<Int, Int> {
            val lname = e.s(8, "0")
            val layer = if (parentLayer != null && lname == "0") parentLayer else layerOf(lname)
            val color = when {
                e.has(420) -> 0xFF000000.toInt() or (e.i(420) and 0xFFFFFF)
                else -> when (val aci = e.i(62, 256)) {
                    256 -> layerColor[layer]
                    0 -> parentColor ?: aciColor(7)
                    else -> aciColor(aci)
                }
            }
            return layer to color
        }

        private fun ocsOf(e: Ent, elev: Double = 0.0): M =
            M.ocs(e.d(210, 0.0), e.d(220, 0.0), e.d(230, 1.0), elev)

        /** Yay parçalama toleransı (çizim birimi), başlıktaki sınırlardan; 0 ise sabit bölme. */
        private var chordTol = 0.0

        private fun segCount(sweep: Double, r: Double = 0.0): Int {
            if (chordTol > 0 && r > 0) {
                val c = 1 - chordTol / r
                val step = if (c <= -1 || c >= 1) PI / 4 else kotlin.math.acos(c) * 2
                return ceil(abs(sweep) / step.coerceAtLeast(2 * PI / 256)).toInt().coerceIn(4, 256)
            }
            return ceil(abs(sweep) / (2 * PI) * 72).toInt().coerceIn(4, 256)
        }

        private fun arc(p: Pen, cx: Double, cy: Double, r: Double, a0: Double, sweep: Double) {
            val n = segCount(sweep, r * sqrt(abs(p.m.det)))
            for (k in 0..n) {
                val a = a0 + sweep * k / n
                val x = cx + r * cos(a); val y = cy + r * sin(a)
                if (k == 0) p.moveTo(x, y) else p.lineTo(x, y)
            }
        }

        /** Bulge'lı iki nokta arası (p1 zaten çizildi), p2'ye kadar. */
        private fun bulgeTo(p: Pen, x1: Double, y1: Double, x2: Double, y2: Double, b: Double) {
            if (abs(b) < 1e-9) { p.lineTo(x2, y2); return }
            val th = 4 * atan(b)
            val dx = x2 - x1; val dy = y2 - y1
            val chord = hypot(dx, dy)
            if (chord < 1e-12) return
            val k = (chord / 2) / tan(th / 2)
            val cx = (x1 + x2) / 2 - dy / chord * k
            val cy = (y1 + y2) / 2 + dx / chord * k
            val r = hypot(x1 - cx, y1 - cy)
            val a0 = atan2(y1 - cy, x1 - cx)
            val n = segCount(th, r * sqrt(abs(p.m.det)))
            for (i in 1..n) {
                val a = a0 + th * i / n
                p.lineTo(cx + r * cos(a), cy + r * sin(a))
            }
        }

        private fun count(type: String) { skipped[type] = (skipped[type] ?: 0) + 1 }

        private fun draw(e: Ent, m: M, out: Out, parentLayer: Int?, parentColor: Int?, depth: Int) {
            if (e.i(60) == 1) return // görünmez
            val (layer, color) = resolve(e, parentLayer, parentColor)
            when (e.type) {
                "LINE" -> {
                    val p = Pen(out, layer, color, m)
                    p.line(e.d(10), e.d(20), e.d(11), e.d(21))
                    p.snap(e.d(10), e.d(20)); p.snap(e.d(11), e.d(21))
                    p.snap((e.d(10) + e.d(11)) / 2, (e.d(20) + e.d(21)) / 2)
                }
                "LWPOLYLINE" -> {
                    val p = Pen(out, layer, color, m.mul(ocsOf(e, e.d(38))))
                    val xs = ArrayList<Double>(); val ys = ArrayList<Double>(); val bs = ArrayList<Double>()
                    for (k in 0 until e.n) when (e.codes[k]) {
                        10 -> { xs += e.dv(k); ys += 0.0; bs += 0.0 }
                        20 -> if (ys.isNotEmpty()) ys[ys.size - 1] = e.dv(k)
                        42 -> if (bs.isNotEmpty()) bs[bs.size - 1] = e.dv(k)
                    }
                    poly(p, xs, ys, bs, e.i(70) and 1 != 0)
                }
                "POLYLINE" -> polyline(e, m, out, layer, color)
                "CIRCLE" -> {
                    val p = Pen(out, layer, color, m.mul(ocsOf(e, e.d(30))))
                    val cx = e.d(10); val cy = e.d(20); val r = e.d(40)
                    arc(p, cx, cy, r, 0.0, 2 * PI)
                    p.snap(cx, cy)
                    p.snap(cx + r, cy); p.snap(cx - r, cy); p.snap(cx, cy + r); p.snap(cx, cy - r)
                }
                "ARC" -> {
                    val p = Pen(out, layer, color, m.mul(ocsOf(e, e.d(30))))
                    val cx = e.d(10); val cy = e.d(20); val r = e.d(40)
                    val a0 = e.d(50) * PI / 180
                    var a1 = e.d(51) * PI / 180
                    while (a1 <= a0) a1 += 2 * PI
                    arc(p, cx, cy, r, a0, a1 - a0)
                    p.snap(cx, cy)
                    p.snap(cx + r * cos(a0), cy + r * sin(a0)); p.snap(cx + r * cos(a1), cy + r * sin(a1))
                }
                "ELLIPSE" -> {
                    val p = Pen(out, layer, color, m)
                    val cx = e.d(10); val cy = e.d(20)
                    val mx = e.d(11); val my = e.d(21)
                    val ratio = e.d(40, 1.0)
                    val flip = e.d(230, 1.0) < 0
                    val nx = if (flip) my * ratio else -my * ratio
                    val ny = if (flip) -mx * ratio else mx * ratio
                    val t0 = e.d(41, 0.0)
                    var t1 = e.d(42, 2 * PI)
                    while (t1 <= t0 + 1e-9) t1 += 2 * PI
                    val n = segCount(t1 - t0, hypot(mx, my) * sqrt(abs(m.det)))
                    for (k in 0..n) {
                        val t = t0 + (t1 - t0) * k / n
                        val x = cx + mx * cos(t) + nx * sin(t)
                        val y = cy + my * cos(t) + ny * sin(t)
                        if (k == 0) p.moveTo(x, y) else p.lineTo(x, y)
                    }
                    p.snap(cx, cy)
                }
                "SPLINE" -> spline(e, Pen(out, layer, color, m))
                "TEXT", "ATTRIB" -> {
                    if (e.type == "ATTRIB" && e.i(70) and 1 != 0) return
                    text(e, m, out, layer, color)
                }
                "MTEXT" -> mtext(e, m, out, layer, color)
                "INSERT" -> insert(e, m, out, layer, color, depth)
                "DIMENSION" -> {
                    val b = blocks[e.s(2).uppercase()]
                    if (b != null && depth < 16) {
                        for (c in b.ents) draw(c, m, out, layer, color, depth + 1)
                    } else {
                        val p = Pen(out, layer, color, m)
                        if (e.has(13) && e.has(14)) p.line(e.d(13), e.d(23), e.d(14), e.d(24))
                        val t = e.s(1).takeIf { it.isNotEmpty() && it != "<>" }
                            ?: String.format(java.util.Locale.ROOT, "%.2f", e.d(42))
                        addText(out, layer, color, m, e.d(11), e.d(21), 2.5, 0.0, 1, 2, 1f, listOf(decodeText(t.replace("<>", "")).ifEmpty { t }), 0.0)
                    }
                }
                "SOLID", "TRACE" -> {
                    val mm = m.mul(ocsOf(e, e.d(30)))
                    val pts = doubleArrayOf(e.d(10), e.d(20), e.d(11), e.d(21), e.d(13, e.d(12)), e.d(23, e.d(22)), e.d(12), e.d(22))
                    fillRing(out, layer, color, mm, pts)
                }
                "3DFACE" -> {
                    val p = Pen(out, layer, color, m)
                    p.moveTo(e.d(10), e.d(20)); p.lineTo(e.d(11), e.d(21)); p.lineTo(e.d(12), e.d(22))
                    p.lineTo(e.d(13, e.d(12)), e.d(23, e.d(22))); p.lineTo(e.d(10), e.d(20))
                }
                "LEADER" -> {
                    val p = Pen(out, layer, color, m)
                    var first = true
                    for (k in 0 until e.n) when (e.codes[k]) {
                        10 -> { val x = e.dv(k); val y = if (k + 1 < e.n && e.codes[k + 1] == 20) e.dv(k + 1) else 0.0
                            if (first) p.moveTo(x, y) else p.lineTo(x, y); first = false }
                    }
                }
                "HATCH" -> hatch(e, m, out, layer, color)
                "POINT", "ATTDEF", "VIEWPORT", "SEQEND", "VERTEX" -> {}
                else -> count(e.type)
            }
        }

        private fun poly(p: Pen, xs: List<Double>, ys: List<Double>, bs: List<Double>, closed: Boolean) {
            if (xs.isEmpty()) return
            p.moveTo(xs[0], ys[0])
            for (k in xs.indices) p.snap(xs[k], ys[k])
            for (k in 1 until xs.size) bulgeTo(p, xs[k - 1], ys[k - 1], xs[k], ys[k], bs[k - 1])
            if (closed && xs.size > 2) bulgeTo(p, xs.last(), ys.last(), xs[0], ys[0], bs.last())
        }

        private fun polyline(e: Ent, m: M, out: Out, layer: Int, color: Int) {
            val flags = e.i(70)
            val verts = e.children ?: return
            if (flags and 64 != 0) { // polyface
                val p = Pen(out, layer, color, m)
                val pts = verts.filter { it.i(70) and 64 != 0 || (it.i(70) and 128 == 0) }
                for (f in verts) {
                    val vf = f.i(70)
                    if (vf and 128 == 0 || vf and 64 != 0) continue
                    val idx = intArrayOf(f.i(71), f.i(72), f.i(73), f.i(74)).filter { it != 0 }
                    for (k in idx.indices) {
                        val a = idx[k]; val b = idx[(k + 1) % idx.size]
                        if (a < 0) continue
                        val va = pts.getOrNull(abs(a) - 1) ?: continue
                        val vb = pts.getOrNull(abs(b) - 1) ?: continue
                        p.line(va.d(10), va.d(20), vb.d(10), vb.d(20))
                    }
                }
                return
            }
            if (flags and 16 != 0) { // çokgen ağ
                val p = Pen(out, layer, color, m)
                val mc = e.i(71); val nc = e.i(72)
                if (mc * nc != verts.size || mc < 1 || nc < 1) return
                fun v(i: Int, j: Int) = verts[i * nc + j]
                for (i in 0 until mc) for (j in 0 until nc) {
                    if (j + 1 < nc || flags and 32 != 0) { val a = v(i, j); val b = v(i, (j + 1) % nc); p.line(a.d(10), a.d(20), b.d(10), b.d(20)) }
                    if (i + 1 < mc || flags and 1 != 0) { val a = v(i, j); val b = v((i + 1) % mc, j); p.line(a.d(10), a.d(20), b.d(10), b.d(20)) }
                }
                return
            }
            val is3d = flags and 8 != 0
            val p = Pen(out, layer, color, if (is3d) m else m.mul(ocsOf(e, e.d(30))))
            val vs = verts.filter { it.i(70) and 16 == 0 } // spline denetim noktalarını atla
            poly(p, vs.map { it.d(10) }, vs.map { it.d(20) }, vs.map { if (is3d) 0.0 else it.d(42) }, flags and 1 != 0)
        }

        private fun spline(e: Ent, p: Pen) {
            val deg = e.i(71, 3)
            val knots = ArrayList<Double>(); val w = ArrayList<Double>()
            val cx = ArrayList<Double>(); val cy = ArrayList<Double>()
            val fx = ArrayList<Double>(); val fy = ArrayList<Double>()
            for (k in 0 until e.n) when (e.codes[k]) {
                40 -> knots += e.dv(k)
                41 -> w += e.dv(k)
                10 -> { cx += e.dv(k); cy += 0.0 }
                20 -> if (cy.isNotEmpty()) cy[cy.size - 1] = e.dv(k)
                11 -> { fx += e.dv(k); fy += 0.0 }
                21 -> if (fy.isNotEmpty()) fy[fy.size - 1] = e.dv(k)
            }
            val n = cx.size
            if (n >= 2 && knots.size == n + deg + 1 && deg >= 1) {
                val ws = if (w.size == n) w else List(n) { 1.0 }
                val t0 = knots[deg]; val t1 = knots[n]
                val steps = (n * 10).coerceIn(16, 2000)
                for (s in 0..steps) {
                    val t = if (s == steps) t1 else t0 + (t1 - t0) * s / steps
                    val (x, y) = deBoor(deg, knots, cx, cy, ws, t)
                    if (s == 0) p.moveTo(x, y) else p.lineTo(x, y)
                }
                p.snap(cx.first(), cy.first())
                if (e.i(70) and 1 == 0) {
                    val (x, y) = deBoor(deg, knots, cx, cy, ws, t1); p.snap(x, y)
                }
            } else if (fx.size >= 2) {
                // Yalnız uydurma noktaları: noktalardan geçen Catmull-Rom eğrisi
                val closed = e.i(70) and 1 != 0
                val m = fx.size
                fun gx(i: Int) = if (closed) fx[(i + m) % m] else fx[i.coerceIn(0, m - 1)]
                fun gy(i: Int) = if (closed) fy[(i + m) % m] else fy[i.coerceIn(0, m - 1)]
                p.moveTo(fx[0], fy[0])
                p.snap(fx[0], fy[0])
                val last = if (closed) m else m - 1
                for (i in 0 until last) {
                    for (s in 1..12) {
                        val t = s / 12.0
                        val t2 = t * t; val t3 = t2 * t
                        fun cr(p0: Double, p1: Double, p2: Double, p3: Double) =
                            0.5 * (2 * p1 + (-p0 + p2) * t + (2 * p0 - 5 * p1 + 4 * p2 - p3) * t2 + (-p0 + 3 * p1 - 3 * p2 + p3) * t3)
                        p.lineTo(cr(gx(i - 1), gx(i), gx(i + 1), gx(i + 2)), cr(gy(i - 1), gy(i), gy(i + 1), gy(i + 2)))
                    }
                }
                p.snap(fx.last(), fy.last())
            } else if (n >= 2) {
                p.moveTo(cx[0], cy[0])
                for (k in 1 until n) p.lineTo(cx[k], cy[k])
            }
        }

        private fun deBoor(p: Int, u: List<Double>, cx: List<Double>, cy: List<Double>, w: List<Double>, t: Double): Pair<Double, Double> {
            val n = cx.size
            var k = p
            while (k < n - 1 && t >= u[k + 1]) k++
            val dx = DoubleArray(p + 1); val dy = DoubleArray(p + 1); val dw = DoubleArray(p + 1)
            for (j in 0..p) {
                val i = (j + k - p).coerceIn(0, n - 1)
                dw[j] = w[i]; dx[j] = cx[i] * w[i]; dy[j] = cy[i] * w[i]
            }
            for (r in 1..p) for (j in p downTo r) {
                val i = j + k - p
                val den = u[(i + p - r + 1).coerceAtMost(u.size - 1)] - u[i.coerceIn(0, u.size - 1)]
                val a = if (abs(den) < 1e-14) 0.0 else (t - u[i.coerceIn(0, u.size - 1)]) / den
                dx[j] = (1 - a) * dx[j - 1] + a * dx[j]
                dy[j] = (1 - a) * dy[j - 1] + a * dy[j]
                dw[j] = (1 - a) * dw[j - 1] + a * dw[j]
            }
            val ww = if (abs(dw[p]) < 1e-14) 1.0 else dw[p]
            return dx[p] / ww to dy[p] / ww
        }

        private fun addText(
            out: Out, layer: Int, color: Int, m: M, x: Double, y: Double, h: Double, rotDeg: Double,
            ha: Int, va: Int, wf: Float, lines: List<String>, spacing: Double,
        ) {
            if (lines.all { it.isBlank() } || h <= 0) return
            val wx = m.x(x, y); val wy = m.y(x, y)
            // Dönüşümden sonra yazı yönü ve ölçeği
            val r = rotDeg * PI / 180
            val ux = cos(r); val uy = sin(r)
            val vx = -sin(r); val vy = cos(r)
            val tux = m.a * ux + m.c * uy; val tuy = m.b * ux + m.d * uy
            val tvx = m.a * vx + m.c * vy; val tvy = m.b * vx + m.d * vy
            val sv = hypot(tvx, tvy).takeIf { it > 1e-12 } ?: 1.0
            val su = hypot(tux, tuy).takeIf { it > 1e-12 } ?: 1.0
            var ang = atan2(tuy, tux) * 180 / PI
            var hh = ha
            // Ayna dönüşümünde yazıyı okunur bırak
            if (m.det < 0) { ang += 180; hh = 2 - ha }
            out.texts += DxfText(
                layer, color, px(wx, wy), py(wy), (h * sv).toFloat(), ang.toFloat(), hh, va,
                (wf * su / sv).toFloat(), lines, (spacing * sv).toFloat(),
            )
        }

        private fun text(e: Ent, m: M, out: Out, layer: Int, color: Int) {
            val mm = m.mul(ocsOf(e, e.d(30)))
            val ha0 = e.i(72); val va0 = e.i(if (e.type == "ATTRIB") 74 else 73)
            val useAlign = (ha0 != 0 || va0 != 0) && e.has(11)
            var x = e.d(10); var y = e.d(20)
            var ha = 0; var va = 0
            if (useAlign) {
                when (ha0) {
                    1 -> ha = 1
                    2 -> ha = 2
                    4 -> {
                        ha = 1
                        va = 2
                    }
                    else -> {} // 3 hizalı / 5 sığdır: başlangıç noktasından
                }
                if (ha0 != 3 && ha0 != 5) { x = e.d(11); y = e.d(21) }
                if (ha0 != 4) va = va0.coerceIn(0, 3)
            }
            val s = decodeText(e.s(1))
            addText(out, layer, color, mm, x, y, e.d(40, 2.5), e.d(50), ha, va, e.d(41, 1.0).toFloat(), listOf(s), 0.0)
        }

        private fun mtext(e: Ent, m: M, out: Out, layer: Int, color: Int) {
            val sb = StringBuilder()
            for (k in 0 until e.n) if (e.codes[k] == 3) sb.append(e.vals[k])
            sb.append(e.s(1))
            val lines = mtextLines(sb.toString())
            val h = e.d(40, 2.5)
            val att = e.i(71, 1).coerceIn(1, 9)
            val ha = (att - 1) % 3
            val va = when ((att - 1) / 3) { 0 -> 3; 1 -> 2; else -> 1 }
            // Yön: 11/21 doğrultu vektörü (WCS) ya da 50 açısı
            val rot = if (e.has(11)) atan2(e.d(21), e.d(11)) * 180 / PI else e.d(50)
            val spacing = h * 5.0 / 3.0 * e.d(44, 1.0)
            val mm = if (e.has(11)) m else m.mul(ocsOf(e))
            addText(out, layer, color, mm, e.d(10), e.d(20), h, rot, ha, va, 1f, lines, spacing)
        }

        private fun insert(e: Ent, m: M, out: Out, layer: Int, color: Int, depth: Int) {
            val b = blocks[e.s(2).uppercase()]
            if (b != null && depth < 16) {
                val sx = e.d(41, 1.0); val sy = e.d(42, 1.0)
                val cols = e.i(70, 1).coerceIn(1, 500); val rows = e.i(71, 1).coerceIn(1, 500)
                val cs = e.d(44); val rs = e.d(45)
                val rot = e.d(50)
                val base = m.mul(ocsOf(e, e.d(30)))
                for (ri in 0 until rows) for (ci in 0 until cols) {
                    val local = M.t(e.d(10), e.d(20)).mul(M.r(rot)).mul(M.t(ci * cs, ri * rs))
                        .mul(M.s(sx, sy)).mul(M.t(-b.baseX, -b.baseY))
                    val mm = base.mul(local)
                    for (c in b.ents) {
                        if (out.truncated) return
                        draw(c, mm, out, layer, color, depth + 1)
                    }
                }
            }
            // Öznitelikler (WCS / OCS'de kendi konumları)
            e.children?.forEach { a -> draw(a, m, out, layer, color, depth + 1) }
        }

        private fun fillRing(out: Out, layer: Int, color: Int, m: M, pts: DoubleArray) {
            val ring = FloatArray(pts.size)
            var k = 0
            while (k < pts.size) {
                val wx = m.x(pts[k], pts[k + 1]); val wy = m.y(pts[k], pts[k + 1])
                ring[k] = px(wx, wy); ring[k + 1] = py(wy)
                k += 2
            }
            out.fills += DxfFill(layer, color, listOf(ring))
        }

        // -------------------------------------------------------------- HATCH

        private fun hatch(e: Ent, m: M, out: Out, layer: Int, color: Int) {
            val mm = m.mul(ocsOf(e, e.d(30)))
            val solid = e.i(70) == 1
            val rings = ArrayList<DoubleArray>()
            var k = e.idx(91)
            if (k < 0) return
            val nPaths = e.vals[k].trim().toIntOrNull() ?: 0
            k++
            fun at(c: Int): Boolean = k < e.n && e.codes[k] == c
            fun num(): Double = e.dv(k).also { k++ }
            fun int(): Int = (e.vals[k].trim().toIntOrNull() ?: 0).also { k++ }
            fun skipTo(c: Int) { while (k < e.n && e.codes[k] != c) k++ }
            for (pi in 0 until nPaths) {
                skipTo(92)
                if (k >= e.n) break
                val type = int()
                val pts = ArrayList<Double>()
                if (type and 2 != 0) {
                    val hasBulge = if (at(72)) int() != 0 else false
                    if (at(73)) int()
                    val nv = if (at(93)) int() else 0
                    val xs = ArrayList<Double>(); val ys = ArrayList<Double>(); val bs = ArrayList<Double>()
                    for (v in 0 until nv) {
                        while (k < e.n && e.codes[k] != 10) k++
                        if (k >= e.n) break
                        val x = num(); val y = if (at(20)) num() else 0.0
                        val b = if (hasBulge && at(42)) num() else 0.0
                        xs += x; ys += y; bs += b
                    }
                    for (v in xs.indices) {
                        val x1 = xs[v]; val y1 = ys[v]
                        val x2 = xs[(v + 1) % xs.size]; val y2 = ys[(v + 1) % ys.size]
                        pts += x1; pts += y1
                        bulgePts(pts, x1, y1, x2, y2, bs[v])
                    }
                } else {
                    val ne = if (at(93)) int() else 0
                    for (ed in 0 until ne) {
                        while (k < e.n && e.codes[k] != 72) k++
                        if (k >= e.n) break
                        when (int()) {
                            1 -> { // çizgi
                                val x1 = num(); val y1 = num(); val x2 = num(); val y2 = num()
                                pts += x1; pts += y1; pts += x2; pts += y2
                            }
                            2 -> { // yay
                                val cx = num(); val cy = num(); val r = num()
                                val (a0, sw) = edgeSweep(num() * PI / 180, num() * PI / 180, if (at(73)) int() != 0 else true)
                                val n = segCount(sw)
                                for (s in 0..n) {
                                    val a = a0 + sw * s / n
                                    pts += cx + r * cos(a); pts += cy + r * sin(a)
                                }
                            }
                            3 -> { // elips
                                val cx = num(); val cy = num(); val mx = num(); val my = num()
                                val ratio = num()
                                val (t0, sw) = edgeSweep(num() * PI / 180, num() * PI / 180, if (at(73)) int() != 0 else true)
                                val n = segCount(sw)
                                for (s in 0..n) {
                                    val t = t0 + sw * s / n
                                    pts += cx + mx * cos(t) - my * ratio * sin(t)
                                    pts += cy + my * cos(t) + mx * ratio * sin(t)
                                }
                            }
                            4 -> { // spline: denetim noktalarından yaklaşık
                                val deg = int(); if (at(73)) int(); if (at(74)) int()
                                val nk = int(); val nc = int()
                                val kn = ArrayList<Double>(); repeat(nk) { if (at(40)) kn += num() }
                                val sx = ArrayList<Double>(); val sy = ArrayList<Double>(); val sw = ArrayList<Double>()
                                repeat(nc) {
                                    if (at(10)) { sx += num(); sy += if (at(20)) num() else 0.0 }
                                    if (at(42)) sw += num()
                                }
                                if (sx.size >= 2 && kn.size == sx.size + deg + 1) {
                                    val ws = if (sw.size == sx.size) sw else List(sx.size) { 1.0 }
                                    val steps = (sx.size * 8).coerceIn(16, 800)
                                    for (s in 0..steps) {
                                        val t = kn[deg] + (kn[sx.size] - kn[deg]) * s / steps
                                        val (x, y) = deBoor(deg, kn, sx, sy, ws, t)
                                        pts += x; pts += y
                                    }
                                } else for (j in sx.indices) { pts += sx[j]; pts += sy[j] }
                            }
                        }
                    }
                }
                if (pts.size >= 6) rings += pts.toDoubleArray()
            }
            if (rings.isEmpty()) return
            if (solid) {
                val fr = rings.map { r ->
                    val f = FloatArray(r.size)
                    var j = 0
                    while (j < r.size) {
                        val wx = mm.x(r[j], r[j + 1]); val wy = mm.y(r[j], r[j + 1])
                        f[j] = px(wx, wy); f[j + 1] = py(wy); j += 2
                    }
                    f
                }
                out.fills += DxfFill(layer, color, fr)
                return
            }
            // Desen çizgileri
            skipTo(78)
            if (k >= e.n) return
            val nLines = int()
            val p = Pen(out, layer, color, mm)
            var budget = 200_000
            for (li in 0 until nLines) {
                skipTo(53)
                if (k >= e.n) break
                val ang = num() * PI / 180
                val bx = if (at(43)) num() else 0.0; val by = if (at(44)) num() else 0.0
                val offx = if (at(45)) num() else 0.0; val offy = if (at(46)) num() else 0.0
                val nd = if (at(79)) int() else 0
                val dashes = DoubleArray(nd) { if (at(49)) num() else 0.0 }
                budget -= patternLines(p, rings, ang, bx, by, offx, offy, dashes, budget)
                if (budget <= 0) break
            }
        }

        /** Tarama sınırı yay kenarı: saat yönündeyse açılar ters işaretli saklanır. Başlangıç ve tarama açısı. */
        private fun edgeSweep(s0: Double, e0: Double, ccw: Boolean): Pair<Double, Double> {
            if (ccw) {
                var e = e0
                while (e <= s0) e += 2 * PI
                return s0 to (e - s0)
            }
            val a0 = -s0
            var a1 = -e0
            while (a1 >= a0) a1 -= 2 * PI
            return a0 to (a1 - a0)
        }

        private fun bulgePts(pts: ArrayList<Double>, x1: Double, y1: Double, x2: Double, y2: Double, b: Double) {
            if (abs(b) < 1e-9) return
            val th = 4 * atan(b)
            val dx = x2 - x1; val dy = y2 - y1
            val chord = hypot(dx, dy)
            if (chord < 1e-12) return
            val kk = (chord / 2) / tan(th / 2)
            val cx = (x1 + x2) / 2 - dy / chord * kk
            val cy = (y1 + y2) / 2 + dx / chord * kk
            val r = hypot(x1 - cx, y1 - cy)
            val a0 = atan2(y1 - cy, x1 - cx)
            val n = segCount(th)
            for (i in 1 until n) {
                val a = a0 + th * i / n
                pts += cx + r * cos(a); pts += cy + r * sin(a)
            }
        }

        /** Bir desen çizgi ailesini sınır halkalarıyla kırpar (çift-tek). Üretilen parça sayısını döndürür. */
        private fun patternLines(
            p: Pen, rings: List<DoubleArray>, ang: Double, bx: Double, by: Double,
            offx: Double, offy: Double, dashes: DoubleArray, budget: Int,
        ): Int {
            val ux = cos(ang); val uy = sin(ang)
            val nx = -uy; val ny = ux
            val spacing = offx * nx + offy * ny
            if (abs(spacing) < 1e-9) return 0
            var nmin = Double.MAX_VALUE; var nmax = -Double.MAX_VALUE
            for (r in rings) {
                var j = 0
                while (j < r.size) { val d = r[j] * nx + r[j + 1] * ny; nmin = min(nmin, d); nmax = max(nmax, d); j += 2 }
            }
            val base = bx * nx + by * ny
            var k0 = ceil((nmin - base) / spacing).toLong()
            var k1 = floor((nmax - base) / spacing).toLong()
            if (k0 > k1) { val t = k0; k0 = k1; k1 = t }
            if (k1 - k0 > 5000) return 0 // çok sık desen: atla
            var produced = 0
            val ts = ArrayList<Double>()
            val total = dashes.sumOf { abs(it) }
            for (kk in k0..k1) {
                val qx = bx + kk * offx; val qy = by + kk * offy
                ts.clear()
                for (r in rings) {
                    val cnt = r.size / 2
                    for (j in 0 until cnt) {
                        val ax = r[2 * j]; val ay = r[2 * j + 1]
                        val j2 = (j + 1) % cnt
                        val cx = r[2 * j2]; val cy = r[2 * j2 + 1]
                        val da = (ax - qx) * nx + (ay - qy) * ny
                        val db = (cx - qx) * nx + (cy - qy) * ny
                        if ((da > 0) != (db > 0)) {
                            val f = da / (da - db)
                            val ix = ax + (cx - ax) * f; val iy = ay + (cy - ay) * f
                            ts += (ix - qx) * ux + (iy - qy) * uy
                        }
                    }
                }
                if (ts.size < 2) continue
                ts.sort()
                var j = 0
                while (j + 1 < ts.size) {
                    val t0 = ts[j]; val t1 = ts[j + 1]
                    if (dashes.isEmpty() || total < 1e-9) {
                        p.line(qx + ux * t0, qy + uy * t0, qx + ux * t1, qy + uy * t1); produced++
                    } else {
                        var t = floor(t0 / total) * total
                        var di = 0
                        var guard = 0
                        while (t < t1 && guard++ < 10000) {
                            val d = dashes[di]
                            val len = abs(d)
                            val s0 = max(t, t0); val s1 = min(t + len, t1)
                            if (d >= 0 && s1 >= s0) {
                                val e1 = if (d == 0.0) s0 + 1e-6 else s1
                                if (s1 > s0 || d == 0.0) {
                                    p.line(qx + ux * s0, qy + uy * s0, qx + ux * e1, qy + uy * e1); produced++
                                }
                            }
                            t += len
                            di = (di + 1) % dashes.size
                        }
                    }
                    if (produced > budget) return produced
                    j += 2
                }
            }
            return produced
        }

        // -------------------------------------------------------------- Sonuç

        private fun finish(): DxfDrawing {
            val usePaper = model.segs == 0 && model.fills.isEmpty() && model.texts.isEmpty() &&
                (paper.segs > 0 || paper.fills.isNotEmpty() || paper.texts.isNotEmpty())
            val o = if (usePaper) paper else model
            val batches = ArrayList<DxfBatch>()
            var mnx = Float.MAX_VALUE; var mny = Float.MAX_VALUE; var mxx = -Float.MAX_VALUE; var mxy = -Float.MAX_VALUE
            // Her parti en fazla 16384 parça: hem ekran dışı ayıklama hem çizim sınırı için
            val chunk = 16384 * 4
            for ((key, fb) in o.batches) {
                if (fb.n == 0) continue
                val layer = (key shr 32).toInt(); val color = key.toInt()
                var s = 0
                while (s < fb.n) {
                    val e = min(fb.n, s + chunk)
                    val arr = fb.a.copyOfRange(s, e)
                    var bx0 = Float.MAX_VALUE; var by0 = Float.MAX_VALUE; var bx1 = -Float.MAX_VALUE; var by1 = -Float.MAX_VALUE
                    var j = 0
                    while (j < arr.size) {
                        val x = arr[j]; val y = arr[j + 1]
                        if (x < bx0) bx0 = x; if (x > bx1) bx1 = x
                        if (y < by0) by0 = y; if (y > by1) by1 = y
                        j += 2
                    }
                    batches += DxfBatch(layer, color, arr, bx0, by0, bx1, by1)
                    s = e
                }
            }
            // Sınırlar: aykırı uzak noktalar (ör. 0,0'da unutulmuş tek çizgi) görünümü bozmasın diye
            // yalnızca görünür katmanlardaki içerikten ve yüzdeliklerle.
            val xs = FB(); val ys = FB()
            for (b in batches) if (layerVisible.getOrElse(b.layer) { true }) {
                val step = max(1, b.segs.size / 4 / 2000) * 4
                var j = 0
                while (j < b.segs.size) { xs.add(b.segs[j]); ys.add(b.segs[j + 1]); xs.add(b.segs[j + 2]); ys.add(b.segs[j + 3]); j += step }
            }
            for (f in o.fills) for (r in f.rings) { var j = 0; while (j < r.size) { xs.add(r[j]); ys.add(r[j + 1]); j += 2 } }
            for (t in o.texts) { xs.add(t.x); ys.add(t.y) }
            if (xs.n > 0) {
                val ax = xs.toArray().also { it.sort() }
                val ay = ys.toArray().also { it.sort() }
                val all = ax.size < 50
                mnx = if (all) ax.first() else ax[(ax.size * 0.002).toInt()]
                mxx = if (all) ax.last() else ax[(ax.size * 0.998).toInt().coerceAtMost(ax.size - 1)]
                mny = if (all) ay.first() else ay[(ay.size * 0.002).toInt()]
                mxy = if (all) ay.last() else ay[(ay.size * 0.998).toInt().coerceAtMost(ay.size - 1)]
                // Yüzdelik kesmenin gerçek kenarı kırpmaması için: tam sınır, kesik sınırın 3 katından
                // küçükse tam sınırı kullan.
                val fw = ax.last() - ax.first(); val fh = ay.last() - ay.first()
                val pw = mxx - mnx; val ph = mxy - mny
                if (fw <= max(pw, 1e-6f) * 3 && fh <= max(ph, 1e-6f) * 3) {
                    mnx = ax.first(); mxx = ax.last(); mny = ay.first(); mxy = ay.last()
                }
            } else {
                mnx = 0f; mny = 0f; mxx = 1f; mxy = 1f
            }
            val layers = layerNames.indices.map { DxfLayer(layerNames[it], layerColor[it], layerVisible[it]) }
            return DxfDrawing(
                layers, batches, o.fills, o.texts, o.snaps.toArray(), ox, oy, mnx, mny, mxx, mxy,
                insUnits, version, entityCount, o.segs, usePaper, o.truncated, skipped,
            )
        }
    }
}
