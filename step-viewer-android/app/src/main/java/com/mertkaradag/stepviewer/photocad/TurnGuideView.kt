package com.mertkaradag.stepviewer.photocad

import android.content.Context
import android.graphics.Canvas
import android.graphics.DashPathEffect
import android.graphics.LinearGradient
import android.graphics.Paint
import android.graphics.Path
import android.graphics.RadialGradient
import android.graphics.RectF
import android.graphics.Shader
import android.os.SystemClock
import android.view.View
import com.mertkaradag.stepviewer.R
import kotlin.math.min
import kotlin.math.sin

/**
 * Sıradaki fotoğraf için parçanın masada nasıl çevrileceğini gösteren hareketli çizim: turuncu yüz
 * yukarı gelir, para yanında durur, telefon tam tepeden bakar.
 */
class TurnGuideView(context: Context) : View(context) {
    /** Döner parça mı, kaçıncı görünüş (bkz. [MultiMeasure]). */
    var turned = false
        set(v) { field = v; scene = if (v) PartScene.shaft() else PartScene.bracket(); started = 0 }
    var shot = 0
        set(v) { field = v; started = 0; invalidate() }

    private var scene = PartScene.bracket()
    private var started = 0L
    private val d = resources.displayMetrics.density
    private val p = Paint(Paint.ANTI_ALIAS_FLAG)

    override fun onDraw(c: Canvas) {
        val now = SystemClock.uptimeMillis()
        if (started == 0L) started = now
        val t = ((now - started) % PERIOD) / 1000f
        // 0..0.9 bekle, 0.9..2.3 çevir, sonra göster
        val e = PartScene.ease((t - 0.9f) / 1.4f)
        val pose: FloatArray
        val moving: Boolean
        if (turned) {
            pose = if (shot == 1) PartScene.IDENTITY else PartScene.rotation(1, -90 * e)
            moving = shot == 0
        } else when (shot) {
            0 -> { pose = PartScene.IDENTITY; moving = false }
            1 -> { pose = PartScene.rotation(0, -90 * e); moving = true }
            else -> { pose = PartScene.times(PartScene.rotation(1, 90 * e), PartScene.rotation(0, -90f)); moving = true }
        }
        scene.highlight = if (turned) (if (shot == 1) PartScene.SIDE else 1) else when (shot) { 0 -> 5; 1 -> 2; else -> 0 }
        val w = width.toFloat(); val h = height.toFloat()
        val unit = min(w / 250f, h / 190f)
        val lift = if (moving) 16f * sin(Math.PI * e).toFloat() else 0f
        val sway = if (moving) 0f else 5f * sin(t * 1.4f)
        scene.draw(c, w, h, pose, 24f + sway, 34f, unit, lift, table = true, coin = true, midY = 0.66f)
        phone(c, w / 2, 26 * unit, unit, if (!moving) 1f else PartScene.ease((t - 2.2f) / 0.5f))
        if (isAttachedToWindow && isShown) postInvalidateOnAnimation()
    }

    /** Üstten bakan telefon ve görüş çizgileri. */
    private fun phone(c: Canvas, x: Float, y: Float, u: Float, k: Float) {
        val a = (90 + 165 * k).toInt()
        p.style = Paint.Style.STROKE; p.strokeWidth = 1.4f * d; p.color = context.getColor(R.color.accent); p.alpha = a
        p.pathEffect = DashPathEffect(floatArrayOf(5 * d, 4 * d), 0f)
        c.drawLine(x - 6 * u, y + 7 * u, x - 62 * u, y + 62 * u, p)
        c.drawLine(x + 6 * u, y + 7 * u, x + 62 * u, y + 62 * u, p)
        p.pathEffect = null; p.style = Paint.Style.FILL
        p.color = 0xFF1D2433.toInt(); p.alpha = a
        c.drawRoundRect(RectF(x - 34 * u, y - 6 * u, x + 34 * u, y + 5 * u), 3.5f * u, 3.5f * u, p)
        p.color = 0xFF8FA0B8.toInt(); p.alpha = a
        c.drawCircle(x, y + 4.5f * u, 3.6f * u, p)
    }

    override fun onVisibilityChanged(changedView: View, visibility: Int) {
        super.onVisibilityChanged(changedView, visibility)
        if (visibility == VISIBLE) { started = 0; invalidate() }
    }

    companion object {
        private const val PERIOD = 4600L
    }
}

/** Parça türü kartlarındaki çizimler. */
class PartArtView(context: Context, private val kind: Int) : View(context) {
    private val p = Paint(Paint.ANTI_ALIAS_FLAG)
    private val scene: PartScene? = when (kind) {
        FLAT -> PartScene.plate()
        STEPPED -> PartScene.bracket()
        TURNED -> PartScene.shaft()
        else -> null
    }

    override fun onDraw(c: Canvas) {
        val w = width.toFloat(); val h = height.toFloat()
        val s = scene
        if (s != null) {
            val unit = min(w / 122f, h / 88f) * (if (kind == STEPPED) 1.05f else 1f)
            s.draw(c, w, h, PartScene.IDENTITY, 28f, if (kind == TURNED) 30f else 36f, unit, 0f, table = false, coin = false,
                midY = when (kind) { STEPPED -> 0.70f; TURNED -> 0.66f; else -> 0.55f })
            return
        }
        c.save()
        val k = min(w / 120f, h / 90f)
        c.translate((w - 120 * k) / 2, (h - 90 * k) / 2)
        c.scale(k, k)
        if (kind == DRAWING) paper(c) else casting(c)
        c.restore()
    }

    private fun stroke(color: Int, w: Float, dash: Boolean = false) = p.apply {
        shader = null; style = Paint.Style.STROKE; this.color = color; strokeWidth = w; strokeCap = Paint.Cap.ROUND
        pathEffect = if (dash) DashPathEffect(floatArrayOf(5f, 2.5f, 1.2f, 2.5f), 0f) else null
    }
    private fun fill(color: Int) = p.apply { shader = null; style = Paint.Style.FILL; this.color = color; pathEffect = null }

    private fun paper(c: Canvas) {
        c.drawRoundRect(RectF(11f, 9f, 113f, 85f), 3f, 3f, fill(0x22000000))
        c.drawRoundRect(RectF(8f, 6f, 110f, 82f), 3f, 3f, fill(-1))
        val ink = 0xFF1D2433.toInt(); val blue = 0xFF2F7BD8.toInt(); val accent = PartScene.ORANGE
        c.drawRect(12f, 10f, 106f, 78f, stroke(0xFFB8C0CC.toInt(), 0.8f))
        // Ön görünüş
        c.drawPath(Path().apply { moveTo(20f, 46f); lineTo(20f, 20f); lineTo(33f, 20f); lineTo(33f, 36f); lineTo(58f, 36f); lineTo(58f, 46f); close() }, stroke(ink, 1.6f))
        // Üst görünüş
        c.drawRect(20f, 54f, 58f, 72f, stroke(ink, 1.6f)); c.drawLine(33f, 54f, 33f, 72f, p)
        c.drawCircle(46f, 63f, 4f, p)
        c.drawLine(38.5f, 63f, 53.5f, 63f, stroke(accent, 0.8f, true)); c.drawLine(46f, 56f, 46f, 70f, p)
        // Yan görünüş
        c.drawRect(72f, 20f, 92f, 46f, stroke(ink, 1.6f)); c.drawLine(72f, 36f, 92f, 36f, p)
        // Ölçüler
        c.drawLine(20f, 15.5f, 58f, 15.5f, stroke(blue, 0.9f))
        c.drawLine(20f, 13.5f, 20f, 18f, p); c.drawLine(58f, 13.5f, 58f, 18f, p)
        c.drawLine(98f, 20f, 98f, 46f, p); c.drawLine(96f, 20f, 100f, 20f, p); c.drawLine(96f, 46f, 100f, 46f, p)
        // Antet
        c.drawRect(70f, 62f, 106f, 78f, stroke(0xFF7B8494.toInt(), 0.9f)); c.drawLine(70f, 70f, 106f, 70f, p); c.drawLine(88f, 62f, 88f, 78f, p)
    }

    private fun casting(c: Canvas) {
        c.drawOval(RectF(16f, 66f, 108f, 84f), fill(0x22000000))
        val body = Path().apply {
            moveTo(14f, 58f); cubicTo(8f, 34f, 30f, 30f, 38f, 24f); cubicTo(48f, 8f, 74f, 10f, 80f, 28f)
            cubicTo(98f, 28f, 114f, 44f, 106f, 62f); cubicTo(100f, 80f, 72f, 72f, 58f, 76f); cubicTo(38f, 82f, 18f, 78f, 14f, 58f); close()
        }
        p.style = Paint.Style.FILL; p.pathEffect = null
        p.shader = LinearGradient(20f, 12f, 92f, 82f, 0xFFB9C2CE.toInt(), 0xFF5D6777.toInt(), Shader.TileMode.CLAMP)
        c.drawPath(body, p); p.shader = null
        c.drawPath(body, stroke(0x66101828, 1.1f))
        p.style = Paint.Style.FILL; p.pathEffect = null
        p.shader = RadialGradient(56f, 26f, 26f, 0xFFD9DFE7.toInt(), 0xFF8793A4.toInt(), Shader.TileMode.CLAMP)
        c.drawOval(RectF(42f, 14f, 78f, 42f), p); p.shader = null
        c.drawOval(RectF(42f, 14f, 78f, 42f), stroke(0x55101828, 1f))
        c.drawOval(RectF(50f, 19f, 70f, 34f), fill(0xFF1B212B.toInt()))
        c.drawCircle(27f, 58f, 5f, fill(0xFF1B212B.toInt())); c.drawCircle(94f, 54f, 5f, fill(0xFF1B212B.toInt()))
        c.drawPath(Path().apply { moveTo(38f, 50f); cubicTo(50f, 60f, 70f, 60f, 82f, 48f) }, stroke(0x44FFFFFF, 2.2f))
    }

    companion object {
        const val FLAT = 0
        const val STEPPED = 1
        const val TURNED = 2
        const val DRAWING = 3
        const val CASTING = 4
    }
}
