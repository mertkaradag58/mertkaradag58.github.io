package com.mertkaradag.stepviewer

import android.graphics.Canvas
import android.graphics.Color
import android.graphics.DashPathEffect
import android.graphics.Paint
import android.graphics.Path
import android.graphics.Typeface
import java.io.OutputStream
import java.util.Locale

/**
 * Yerel kütüphanenin ürettiği teknik resim sayfası (bkz. drawing_sheet.h): kâğıt koordinatında
 * (mm, sol üst başlangıç, y aşağı) çizim listesi. Canvas, çok sayfalı PDF ve DXF'e çevrilir.
 */
class DrawingSheet(
    val ops: FloatArray,
    val strings: List<String>,
    val paperW: Float,
    val paperH: Float,
    val paper: Int,
    val scale: Double,
    val sectionShown: Boolean,
    val orientationUsed: Int,
    val scaleText: String,
    val dims: List<Dim> = emptyList(),
) {
    /** Dokunulabilir ölçü: [key] ile tolerans eklenir ("tol:key"), kutu kâğıt mm'sinde. */
    class Dim(val key: String, val text: String, val l: Float, val t: Float, val r: Float, val b: Float)

    /** Kâğıttaki noktaya en yakın ölçü ([slack] mm içinde) ya da null. */
    fun dimAt(x: Float, y: Float, slack: Float): Dim? {
        var best: Dim? = null
        var bd = slack
        for (d in dims) {
            val dx = maxOf(d.l - x, 0f, x - d.r)
            val dy = maxOf(d.t - y, 0f, y - d.b)
            val q = kotlin.math.hypot(dx, dy)
            if (q < bd || (q == 0f && best == null)) {
                bd = q
                best = d
            }
        }
        return best
    }

    val paperName: String get() = PAPERS.getOrElse(paper) { "A4" }

    companion object {
        val PAPERS = arrayOf("A4", "A3", "A2", "A1", "A0")

        const val OP_POLYLINE = 1
        const val OP_FILL = 2
        const val OP_CIRCLE = 3
        const val OP_TEXT = 4

        const val STYLE_VISIBLE = 0
        const val STYLE_THIN = 1
        const val STYLE_HIDDEN = 2
        const val STYLE_CENTER = 3
        const val STYLE_THICK = 4
        const val STYLE_CUT = 5

        /** Arka planda çağrılmalı. */
        fun load(
            partIds: IntArray?,
            local: Boolean,
            items: IntArray?,
            opts: IntArray,
            texts: Map<String, String>,
            bom: List<List<String>>?,
        ): DrawingSheet? {
            val sb = StringBuilder()
            for ((k, v) in texts) {
                sb.append(k).append('\t').append(clean(v)).append('\n')
            }
            val bomBytes = bom?.joinToString("\n") { row -> row.joinToString("\t") { clean(it) } }
                ?.toByteArray(Charsets.UTF_8)
            val r = StepNative.drawingSheet(partIds, local, items, opts, sb.toString().toByteArray(Charsets.UTF_8), bomBytes)
                ?: return null
            val ops = r[0] as FloatArray
            val strings = String(r[1] as ByteArray, Charsets.UTF_8).split('\u0001')
            val info = r[2] as DoubleArray
            val scaleText = String(r[3] as ByteArray, Charsets.UTF_8)
            val rects = r[5] as FloatArray
            val dims = String(r[4] as ByteArray, Charsets.UTF_8).split('\n').mapIndexedNotNull { i, line ->
                val tab = line.indexOf('\t')
                if (tab <= 0 || rects.size < 4 * i + 4) null
                else Dim(line.substring(0, tab), line.substring(tab + 1), rects[4 * i], rects[4 * i + 1], rects[4 * i + 2], rects[4 * i + 3])
            }
            return DrawingSheet(
                ops, strings, info[0].toFloat(), info[1].toFloat(), info[2].toInt(), info[3],
                info[4] > 0.5, info[5].toInt(), scaleText, dims,
            )
        }

        private fun clean(s: String) = s.replace('\t', ' ').replace('\n', ' ').replace('\r', ' ').replace('\u0001', ' ')
    }

    // ------------------------------------------------------------------ Canvas

    /** Önceden hazırlanmış yollar: etkileşimli görünümde her karede yeniden kurulmasın. */
    class Cache(sheet: DrawingSheet) {
        val paths = Array(6) { Path() }
        val fill = Path()
        val texts = ArrayList<TextItem>()

        init {
            val o = sheet.ops
            var i = 0
            while (i < o.size) {
                when (o[i].toInt()) {
                    OP_POLYLINE -> {
                        val st = o[i + 1].toInt().coerceIn(0, 5)
                        val n = o[i + 2].toInt()
                        val p = paths[st]
                        p.moveTo(o[i + 3], o[i + 4])
                        for (k in 1 until n) p.lineTo(o[i + 3 + 2 * k], o[i + 4 + 2 * k])
                        i += 3 + 2 * n
                    }
                    OP_FILL -> {
                        val n = o[i + 1].toInt()
                        fill.moveTo(o[i + 2], o[i + 3])
                        for (k in 1 until n) fill.lineTo(o[i + 2 + 2 * k], o[i + 3 + 2 * k])
                        fill.close()
                        i += 2 + 2 * n
                    }
                    OP_CIRCLE -> {
                        val st = o[i + 1].toInt().coerceIn(0, 5)
                        paths[st].addCircle(o[i + 2], o[i + 3], o[i + 4], Path.Direction.CW)
                        i += 5
                    }
                    OP_TEXT -> {
                        texts += TextItem(
                            o[i + 1], o[i + 2], o[i + 3], o[i + 4], o[i + 5].toInt(), o[i + 6].toInt(),
                            o[i + 7] > 0.5f, o[i + 8], sheet.strings.getOrElse(o[i + 9].toInt()) { "" },
                        )
                        i += 10
                    }
                    else -> i = o.size
                }
            }
        }
    }

    class TextItem(
        val x: Float, val y: Float, val h: Float, val angle: Float,
        val ha: Int, val va: Int, val bold: Boolean, val maxW: Float, val text: String,
    )

    private object Paints {
        val stroke = Array(6) { st ->
            Paint(Paint.ANTI_ALIAS_FLAG).apply {
                color = Color.BLACK
                style = Paint.Style.STROKE
                strokeCap = Paint.Cap.ROUND
                strokeJoin = Paint.Join.ROUND
                strokeWidth = when (st) {
                    STYLE_VISIBLE -> 0.5f
                    STYLE_HIDDEN -> 0.35f
                    STYLE_THICK -> 0.7f
                    else -> 0.25f
                }
                when (st) {
                    STYLE_HIDDEN -> pathEffect = DashPathEffect(floatArrayOf(3f, 1.5f), 0f)
                    STYLE_CENTER, STYLE_CUT -> {
                        strokeCap = Paint.Cap.BUTT
                        pathEffect = DashPathEffect(floatArrayOf(12f, 1.5f, 1f, 1.5f), 0f)
                    }
                }
            }
        }
        val fill = Paint(Paint.ANTI_ALIAS_FLAG).apply { color = Color.BLACK; style = Paint.Style.FILL }
        val text = Paint(Paint.ANTI_ALIAS_FLAG or Paint.SUBPIXEL_TEXT_FLAG or Paint.LINEAR_TEXT_FLAG).apply {
            color = Color.BLACK
            typeface = Typeface.SANS_SERIF
        }
        val bold = Paint(text).apply { typeface = Typeface.create(Typeface.SANS_SERIF, Typeface.BOLD) }
    }

    /** [canvas] mm biriminde olmalı (çağıran ölçekler). */
    fun draw(canvas: Canvas, cache: Cache = Cache(this)) {
        canvas.drawRect(0f, 0f, paperW, paperH, Paint().apply { color = Color.WHITE })
        for (st in 0 until 6) canvas.drawPath(cache.paths[st], Paints.stroke[st])
        canvas.drawPath(cache.fill, Paints.fill)
        for (t in cache.texts) drawText(canvas, t)
    }

    private fun drawText(c: Canvas, t: TextItem) {
        val p = if (t.bold) Paints.bold else Paints.text
        // ISO yazı yüksekliği = büyük harf yüksekliği; Paint.textSize ≈ em
        // Kâğıt birimi mm olduğu için yazı çok küçük kalır ve Android harf aralıklarını yuvarlar.
        // Bu yüzden yazı K kat büyük ölçülür, tuval aynı oranda küçültülür.
        val k = TEXT_K
        p.textSize = t.h / 0.72f * k
        p.textScaleX = 1f
        val w = p.measureText(t.text) / k
        if (t.maxW > 0f && w > t.maxW) p.textScaleX = t.maxW / w
        p.textAlign = when (t.ha) {
            1 -> Paint.Align.CENTER
            2 -> Paint.Align.RIGHT
            else -> Paint.Align.LEFT
        }
        val dy = when (t.va) {
            1 -> t.h / 2f
            2 -> t.h
            else -> 0f
        }
        c.save()
        c.translate(t.x, t.y)
        if (t.angle != 0f) c.rotate(-t.angle)
        c.scale(1f / k, 1f / k)
        c.drawText(t.text, 0f, dy * k, p)
        c.restore()
        p.textScaleX = 1f
    }

    private companion object {
        const val TEXT_K = 20f
    }
}

object DrawingExport {

    /** Çok sayfalı vektör PDF (her sayfa kendi kâğıt boyutunda). */
    fun pdf(sheets: List<DrawingSheet>, out: OutputStream) {
        val pt = 72f / 25.4f
        val doc = android.graphics.pdf.PdfDocument()
        try {
            for ((i, s) in sheets.withIndex()) {
                val info = android.graphics.pdf.PdfDocument.PageInfo.Builder(
                    Math.round(s.paperW * pt), Math.round(s.paperH * pt), i + 1,
                ).create()
                val page = doc.startPage(info)
                page.canvas.scale(pt, pt)
                s.draw(page.canvas)
                doc.finishPage(page)
            }
            doc.writeTo(out)
        } finally {
            doc.close()
        }
    }

    /**
     * DXF metni yalnız ASCII: Ø, °, ± her CAD programının tanıdığı %%c, %%d, %%p denetim kodlarına;
     * diğer karakterler (ş, ğ, İ, ×...) \U+XXXX biçimine çevrilir. Tek başına "%" iki kez yazılırsa
     * kod sanılabileceğinden "%%%" ile kaçırılır.
     */
    internal fun esc(s: String): String {
        val sb = StringBuilder()
        var i = 0
        while (i < s.length) {
            val ch = s[i]
            when {
                ch == 'Ø' || ch == '⌀' || ch == 'ø' -> sb.append("%%c")
                ch == '°' -> sb.append("%%d")
                ch == '±' -> sb.append("%%p")
                ch == '%' && i + 1 < s.length && s[i + 1] == '%' -> { sb.append("%%%%%%"); i++ }
                ch.code in 32..126 -> sb.append(ch)
                Character.isHighSurrogate(ch) && i + 1 < s.length -> {
                    // BMP dışı (emoji vb.): CAD yazı tiplerinde yok
                    sb.append('?'); i++
                }
                ch.code < 32 -> sb.append(' ')
                else -> sb.append("\\U+").append(String.format(Locale.US, "%04X", ch.code))
            }
            i++
        }
        return sb.toString()
    }

    /** Arial'de yaklaşık yazı genişliği (yükseklik = büyük harf yüksekliği). */
    internal fun textWidth(s: String, h: Float): Float {
        var w = 0f
        for (ch in s) {
            w += when {
                ch == ' ' || ch == 'i' || ch == 'l' || ch == 'ı' || ch == 'j' || ch == '.' || ch == ',' || ch == '\'' ||
                    ch == 'I' || ch == 'İ' || ch == '|' || ch == ':' || ch == ';' || ch == '!' -> 0.39f
                ch == 'f' || ch == 't' || ch == 'r' || ch == '(' || ch == ')' || ch == '-' || ch == '/' -> 0.5f
                ch == 'm' || ch == 'w' -> 1.17f
                ch == 'M' || ch == 'W' || ch == '%' -> 1.2f
                ch.isUpperCase() || ch == 'Ø' || ch == '×' -> 0.95f
                ch.isDigit() -> 0.78f
                else -> 0.76f
            }
        }
        return w * h
    }

    private val LAYERS = arrayOf("VISIBLE", "THIN", "HIDDEN", "CENTER", "FRAME", "CUT")
    private val LAYER_COLORS = intArrayOf(7, 4, 2, 1, 7, 1)
    private val LAYER_LTYPES = arrayOf("CONTINUOUS", "CONTINUOUS", "DASHED", "CENTER", "CONTINUOUS", "CENTER")

    /**
     * Sayfaların DXF (R12, mm) hali: sayfalar yan yana dizilir. Katmanlar: VISIBLE, THIN, HIDDEN
     * (DASHED), CENTER (CENTER), FRAME, CUT, TEXT, FILL.
     */
    fun dxf(sheets: List<DrawingSheet>): String {
        val sb = StringBuilder()
        fun pair(code: Int, value: String) { sb.append(code).append('\n').append(value).append('\n') }
        fun num(code: Int, value: Float) =
            pair(code, String.format(Locale.US, "%.4f", if (value.isFinite()) value else 0f))
        fun finite(o: FloatArray, from: Int, count: Int): Boolean {
            for (k in from until from + count) if (!o[k].isFinite()) return false
            return true
        }
        var totalW = 0f
        var maxH = 0f
        for (s in sheets) {
            totalW += s.paperW + 20f
            maxH = maxOf(maxH, s.paperH)
        }
        pair(0, "SECTION"); pair(2, "HEADER")
        pair(9, "\$ACADVER"); pair(1, "AC1009")
        pair(9, "\$INSBASE"); num(10, 0f); num(20, 0f); num(30, 0f)
        pair(9, "\$EXTMIN"); num(10, 0f); num(20, 0f); num(30, 0f)
        pair(9, "\$EXTMAX"); num(10, totalW); num(20, maxH); num(30, 0f)
        pair(9, "\$LIMMIN"); num(10, 0f); num(20, 0f)
        pair(9, "\$LIMMAX"); num(10, totalW); num(20, maxH)
        pair(9, "\$LTSCALE"); num(40, 1f)
        pair(9, "\$TEXTSTYLE"); pair(7, "STANDARD")
        pair(9, "\$CLAYER"); pair(8, "0")
        pair(0, "ENDSEC")
        // Çizgi tipleri ve katmanlar
        pair(0, "SECTION"); pair(2, "TABLES")
        pair(0, "TABLE"); pair(2, "LTYPE"); pair(70, "3")
        pair(0, "LTYPE"); pair(2, "CONTINUOUS"); pair(70, "0"); pair(3, "Solid line"); pair(72, "65"); pair(73, "0"); num(40, 0f)
        pair(0, "LTYPE"); pair(2, "DASHED"); pair(70, "0"); pair(3, "__ __ __"); pair(72, "65"); pair(73, "2"); num(40, 4.5f)
        num(49, 3f); num(49, -1.5f)
        pair(0, "LTYPE"); pair(2, "CENTER"); pair(70, "0"); pair(3, "____ _ ____"); pair(72, "65"); pair(73, "4"); num(40, 16f)
        num(49, 12f); num(49, -1.5f); num(49, 1f); num(49, -1.5f)
        pair(0, "ENDTAB")
        pair(0, "TABLE"); pair(2, "LAYER"); pair(70, (LAYERS.size + 3).toString())
        pair(0, "LAYER"); pair(2, "0"); pair(70, "0"); pair(62, "7"); pair(6, "CONTINUOUS")
        for (i in LAYERS.indices) {
            pair(0, "LAYER"); pair(2, LAYERS[i]); pair(70, "0"); pair(62, LAYER_COLORS[i].toString()); pair(6, LAYER_LTYPES[i])
        }
        pair(0, "LAYER"); pair(2, "TEXT"); pair(70, "0"); pair(62, "7"); pair(6, "CONTINUOUS")
        pair(0, "LAYER"); pair(2, "FILL"); pair(70, "0"); pair(62, "7"); pair(6, "CONTINUOUS")
        pair(0, "ENDTAB")
        // Yazı stili: TrueType Arial (Türkçe harfler AutoCAD'in txt.shx'inde eksik olabilir)
        pair(0, "TABLE"); pair(2, "STYLE"); pair(70, "1")
        pair(0, "STYLE"); pair(2, "STANDARD"); pair(70, "0"); num(40, 0f); num(41, 1f); num(50, 0f)
        pair(71, "0"); num(42, 2.5f); pair(3, "arial.ttf"); pair(4, "")
        pair(0, "ENDTAB")
        pair(0, "ENDSEC")

        pair(0, "SECTION"); pair(2, "ENTITIES")
        var ox = 0f
        for (s in sheets) {
            val h = s.paperH
            fun x(v: Float) = ox + v
            fun y(v: Float) = h - v
            val o = s.ops
            var i = 0
            while (i < o.size) {
                when (o[i].toInt()) {
                    DrawingSheet.OP_POLYLINE -> {
                        val layer = LAYERS[o[i + 1].toInt().coerceIn(0, 5)]
                        val n = o[i + 2].toInt()
                        if (n < 2 || !finite(o, i + 3, 2 * n)) {
                            // çizilemez
                        } else if (n == 2) {
                            pair(0, "LINE"); pair(8, layer)
                            num(10, x(o[i + 3])); num(20, y(o[i + 4])); num(30, 0f)
                            num(11, x(o[i + 5])); num(21, y(o[i + 6])); num(31, 0f)
                        } else {
                            pair(0, "POLYLINE"); pair(8, layer); pair(66, "1"); pair(70, "0")
                            num(10, 0f); num(20, 0f); num(30, 0f)
                            for (k in 0 until n) {
                                pair(0, "VERTEX"); pair(8, layer)
                                num(10, x(o[i + 3 + 2 * k])); num(20, y(o[i + 4 + 2 * k])); num(30, 0f)
                            }
                            pair(0, "SEQEND"); pair(8, layer)
                        }
                        i += 3 + 2 * n
                    }
                    DrawingSheet.OP_FILL -> {
                        val n = o[i + 1].toInt()
                        // dışbükey çokgen: üçgen yelpazesi (SOLID)
                        if (finite(o, i + 2, 2 * n)) for (k in 1 until n - 1) {
                            pair(0, "SOLID"); pair(8, "FILL")
                            num(10, x(o[i + 2])); num(20, y(o[i + 3])); num(30, 0f)
                            num(11, x(o[i + 2 + 2 * k])); num(21, y(o[i + 3 + 2 * k])); num(31, 0f)
                            num(12, x(o[i + 4 + 2 * k])); num(22, y(o[i + 5 + 2 * k])); num(32, 0f)
                            num(13, x(o[i + 4 + 2 * k])); num(23, y(o[i + 5 + 2 * k])); num(33, 0f)
                        }
                        i += 2 + 2 * n
                    }
                    DrawingSheet.OP_CIRCLE -> {
                        if (finite(o, i + 2, 3) && o[i + 4] > 0f) {
                            pair(0, "CIRCLE"); pair(8, LAYERS[o[i + 1].toInt().coerceIn(0, 5)])
                            num(10, x(o[i + 2])); num(20, y(o[i + 3])); num(30, 0f); num(40, o[i + 4])
                        }
                        i += 5
                    }
                    DrawingSheet.OP_TEXT -> {
                        val tx = o[i + 1]
                        val ty = o[i + 2]
                        val th = o[i + 3]
                        val ang = o[i + 4]
                        val ha = o[i + 5].toInt()
                        val va = o[i + 6].toInt()
                        val maxW = o[i + 8]
                        val str = s.strings.getOrElse(o[i + 9].toInt()) { "" }
                        if (str.isNotBlank() && finite(o, i + 1, 4) && th > 0f) {
                            pair(0, "TEXT"); pair(8, "TEXT")
                            num(10, x(tx)); num(20, y(ty)); num(30, 0f)
                            num(40, th)
                            pair(1, esc(str))
                            if (ang != 0f) num(50, ang)
                            val est = textWidth(str, th)
                            if (maxW > 0f && est > maxW) num(41, maxW / est)
                            val dxfV = when (va) { 1 -> 2; 2 -> 3; else -> 0 }
                            if (ha != 0 || dxfV != 0) {
                                pair(72, ha.toString())
                                pair(73, dxfV.toString())
                                num(11, x(tx)); num(21, y(ty)); num(31, 0f)
                            }
                        }
                        i += 10
                    }
                    else -> i = o.size
                }
            }
            ox += s.paperW + 20f
        }
        pair(0, "ENDSEC")
        pair(0, "EOF")
        return sb.toString()
    }
}
