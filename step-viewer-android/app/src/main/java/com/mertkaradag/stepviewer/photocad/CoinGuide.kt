package com.mertkaradag.stepviewer.photocad

import android.content.Context
import android.graphics.Canvas
import android.graphics.DashPathEffect
import android.graphics.Paint
import android.graphics.Path
import android.graphics.RectF
import android.graphics.Typeface
import android.view.Gravity
import android.view.View
import android.widget.LinearLayout
import android.widget.ScrollView
import android.widget.TextView
import com.google.android.material.bottomsheet.BottomSheetBehavior
import com.google.android.material.bottomsheet.BottomSheetDialog
import com.google.android.material.button.MaterialButton
import com.mertkaradag.stepviewer.R
import kotlin.math.roundToInt

/** Para ile ölçülü çekimin resimli kısa anlatımı (ilk kullanımda ve bilgi düğmesinde). */
object CoinGuide {
    private class Page(val title: Int, val body: Int)

    private val pages = listOf(
        Page(R.string.cm_guide1_title, R.string.cm_guide1),
        Page(R.string.cm_guide2_title, R.string.cm_guide2),
        Page(R.string.cm_guide3_title, R.string.cm_guide3),
        Page(R.string.cm_guide4_title, R.string.cm_guide4),
    )

    fun show(ctx: Context, onDone: () -> Unit) {
        val d = ctx.resources.displayMetrics.density
        fun dp(v: Int) = (v * d).roundToInt()
        val sheet = BottomSheetDialog(ctx)
        var i = 0
        val art = Art(ctx)
        val title = TextView(ctx).apply {
            textSize = 20f; setTypeface(typeface, Typeface.BOLD); setTextColor(ctx.getColor(R.color.text)); setPadding(0, dp(16), 0, dp(6))
        }
        val body = TextView(ctx).apply { textSize = 15f; setTextColor(ctx.getColor(R.color.text_secondary)); minLines = 4 }
        val count = TextView(ctx).apply { textSize = 13f; setTextColor(ctx.getColor(R.color.text_secondary)) }
        val back = MaterialButton(ctx, null, com.google.android.material.R.attr.borderlessButtonStyle).apply { setText(R.string.cm_back); isAllCaps = false }
        val next = MaterialButton(ctx).apply { isAllCaps = false }
        fun draw() {
            art.page = i
            title.setText(pages[i].title); body.setText(pages[i].body)
            count.text = "${i + 1} / ${pages.size}"
            back.visibility = if (i > 0) View.VISIBLE else View.INVISIBLE
            next.setText(if (i == pages.size - 1) R.string.cm_start else R.string.cm_next)
        }
        back.setOnClickListener { if (i > 0) { i--; draw() } }
        next.setOnClickListener { if (i < pages.size - 1) { i++; draw() } else sheet.dismiss() }
        val row = LinearLayout(ctx).apply {
            gravity = Gravity.CENTER_VERTICAL
            setPadding(0, dp(14), 0, 0)
            addView(count, LinearLayout.LayoutParams(0, -2, 1f))
            addView(back); addView(next, LinearLayout.LayoutParams(-2, dp(52)).apply { marginStart = dp(8) })
        }
        val box = LinearLayout(ctx).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(dp(20), dp(20), dp(20), dp(20))
            addView(art, LinearLayout.LayoutParams(-1, dp(210)))
            addView(title); addView(body); addView(row)
        }
        draw()
        sheet.setContentView(ScrollView(ctx).apply { addView(box) })
        sheet.behavior.state = BottomSheetBehavior.STATE_EXPANDED
        sheet.behavior.skipCollapsed = true
        sheet.setOnDismissListener { onDone() }
        sheet.show()
    }

    /** Adımların çizimi; 320 x 210 birimlik alana göre ölçeklenir. */
    private class Art(ctx: Context) : View(ctx) {
        var page = 0
            set(v) { field = v; invalidate() }

        private val p = Paint(Paint.ANTI_ALIAS_FLAG)
        private val accent = ctx.getColor(R.color.accent)
        private val ink = 0xFF1D2433.toInt()
        private val steel = 0xFF58616E.toInt()
        private val table = 0xFFE9E2D6.toInt()
        private val green = 0xFF2FAE62.toInt()

        private fun fill(c: Int) = p.apply { style = Paint.Style.FILL; color = c; pathEffect = null }
        private fun line(c: Int, w: Float, dash: Boolean = false) = p.apply {
            style = Paint.Style.STROKE; color = c; strokeWidth = w; strokeCap = Paint.Cap.ROUND
            pathEffect = if (dash) DashPathEffect(floatArrayOf(6f, 5f), 0f) else null
        }

        private fun coin(c: Canvas, x: Float, y: Float, r: Float) {
            c.drawCircle(x, y, r, fill(0xFFB9BEC5.toInt()))
            c.drawCircle(x, y, r * 0.66f, fill(0xFFD9C27C.toInt()))
            c.drawCircle(x, y, r, line(0xFF8A8F97.toInt(), 1.2f))
        }

        private fun part(c: Canvas, x: Float, y: Float, k: Float) {
            val o = Path().apply { addRoundRect(RectF(x, y, x + 100 * k, y + 76 * k), 12 * k, 12 * k, Path.Direction.CW) }
            o.fillType = Path.FillType.EVEN_ODD
            o.addCircle(x + 50 * k, y + 38 * k, 15 * k, Path.Direction.CW)
            for ((a, b) in listOf(14f to 14f, 86f to 14f, 14f to 62f, 86f to 62f)) o.addCircle(x + a * k, y + b * k, 5 * k, Path.Direction.CW)
            c.drawPath(o, fill(steel))
        }

        private fun text(c: Canvas, s: String, x: Float, y: Float, color: Int = ink, size: Float = 12f) {
            p.style = Paint.Style.FILL; p.color = color; p.textSize = size; p.textAlign = Paint.Align.CENTER; p.pathEffect = null
            p.typeface = Typeface.DEFAULT_BOLD
            c.drawText(s, x, y, p)
        }

        private fun check(c: Canvas, x: Float, y: Float) {
            c.drawCircle(x, y, 11f, fill(green))
            c.drawPath(Path().apply { moveTo(x - 5, y); lineTo(x - 1.2f, y + 4); lineTo(x + 5.5f, y - 4) }, line(-1, 2.6f))
        }

        override fun onDraw(c: Canvas) {
            val k = minOf(width / 320f, height / 210f)
            c.save()
            c.translate((width - 320 * k) / 2, (height - 210 * k) / 2)
            c.scale(k, k)
            c.drawRoundRect(RectF(0f, 0f, 320f, 210f), 16f, 16f, fill(table))
            when (page) {
                0 -> { // parça ve para aynı zeminde
                    part(c, 120f, 70f, 1.35f)
                    coin(c, 68f, 62f, 18f)
                    text(c, "1 TL", 68f, 98f)
                    check(c, 294f, 26f)
                }
                1 -> { // yandan: telefon düz, üstte
                    c.drawRect(0f, 168f, 320f, 210f, fill(0xFFCDBFA8.toInt()))
                    c.drawRect(120f, 150f, 240f, 168f, fill(steel))
                    c.drawRect(62f, 164f, 92f, 168f, fill(0xFFB9BEC5.toInt()))
                    c.drawRoundRect(RectF(95f, 34f, 235f, 46f), 5f, 5f, fill(ink))
                    c.drawPath(Path().apply { moveTo(165f, 47f); lineTo(44f, 167f); moveTo(165f, 47f); lineTo(286f, 167f) }, line(accent, 1.6f, true))
                    // su terazisi
                    c.drawCircle(284f, 38f, 17f, line(green, 2.2f))
                    c.drawCircle(284f, 38f, 6f, fill(green))
                    line(ink, 1.4f)
                    c.drawLine(262f, 52f, 262f, 144f, p)
                    for ((y, s) in listOf(52f to 1f, 144f to -1f)) {
                        c.drawLine(262f, y, 258f, y + 7 * s, p); c.drawLine(262f, y, 266f, y + 7 * s, p)
                    }
                    text(c, "20–25 cm", 262f, 104f, ink, 12f)
                }
                2 -> { // telefon ekranı: para dairede
                    c.drawRoundRect(RectF(100f, 8f, 220f, 202f), 14f, 14f, fill(ink))
                    c.drawRoundRect(RectF(106f, 20f, 214f, 176f), 4f, 4f, fill(0xFFF4F0E8.toInt()))
                    part(c, 124f, 90f, 0.74f)
                    coin(c, 131f, 48f, 11f)
                    c.drawCircle(131f, 48f, 14.5f, line(green, 3f))
                    c.drawCircle(160f, 189f, 8f, fill(green))
                    c.drawPath(Path().apply { moveTo(66f, 40f); lineTo(108f, 47f) }, line(accent, 2f))
                    c.drawPath(Path().apply { moveTo(101f, 41f); lineTo(109f, 47f); lineTo(100f, 51f) }, line(accent, 2f))
                    check(c, 254f, 48f)
                }
                else -> { // kumpas ölçüsü
                    part(c, 92f, 72f, 1.36f)
                    line(ink, 1.3f)
                    c.drawLine(92f, 68f, 92f, 34f, p); c.drawLine(228f, 68f, 228f, 34f, p); c.drawLine(92f, 42f, 228f, 42f, p)
                    c.drawRoundRect(RectF(122f, 28f, 198f, 55f), 13f, 13f, fill(accent))
                    text(c, "120,0 mm", 160f, 46f, -1, 12.5f)
                    text(c, "↕ 10 mm", 270f, 128f)
                    text(c, "Ø10", 55f, 100f, 0xFF1467B3.toInt())
                    c.drawLine(68f, 97f, 104f, 92f, line(0xFF1467B3.toInt(), 1.3f))
                }
            }
            c.restore()
        }
    }
}
