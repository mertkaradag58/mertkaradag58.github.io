package com.mertkaradag.stepviewer.photocad

import android.content.Intent
import android.content.res.ColorStateList
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.graphics.Matrix
import android.graphics.Typeface
import android.graphics.drawable.GradientDrawable
import android.graphics.drawable.RippleDrawable
import android.media.ExifInterface
import android.net.Uri
import android.os.Bundle
import android.text.InputType
import android.view.Gravity
import android.view.View
import android.widget.CheckBox
import android.widget.EditText
import android.widget.FrameLayout
import android.widget.HorizontalScrollView
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.RadioButton
import android.widget.RadioGroup
import android.widget.ScrollView
import android.widget.TextView
import android.widget.Toast
import androidx.activity.result.contract.ActivityResultContracts
import androidx.appcompat.app.AppCompatActivity
import androidx.core.content.FileProvider
import androidx.core.view.ViewCompat
import androidx.core.view.WindowInsetsCompat
import androidx.core.view.updatePadding
import com.google.android.material.appbar.MaterialToolbar
import com.google.android.material.bottomsheet.BottomSheetBehavior
import com.google.android.material.bottomsheet.BottomSheetDialog
import com.google.android.material.button.MaterialButton
import com.google.android.material.dialog.MaterialAlertDialogBuilder
import com.google.android.material.progressindicator.CircularProgressIndicator
import com.google.android.material.slider.Slider
import com.google.android.material.textfield.TextInputEditText
import com.google.android.material.textfield.TextInputLayout
import com.mertkaradag.stepviewer.MainActivity
import com.mertkaradag.stepviewer.R
import java.io.File
import java.io.FileOutputStream
import java.io.IOException
import java.util.Locale
import java.util.concurrent.Executors
import kotlin.math.abs
import kotlin.math.max
import kotlin.math.roundToInt

/**
 * Fotoğraftan ölçü alan ekranların ortak yanı: arka plan işi, sayı alanları, delik tipleri,
 * sonuç sayfası, kaydetme ve paylaşma.
 */
abstract class MeasureBase : AppCompatActivity() {

    protected val executor = Executors.newSingleThreadExecutor()
    protected lateinit var project: PhotoCadProject
    /** Ekranda düzenlenen fotoğraf. */
    protected lateinit var data: Measurement
    protected lateinit var view: MeasureView
    protected lateinit var progress: View
    protected lateinit var progressText: TextView
    protected var busy = false

    protected abstract fun recompute(then: () -> Unit)
    protected fun recompute() = recompute {}
    protected open fun persist() = data.save()
    protected open fun threadHints(): String = data.threadHints()

    private var pendingSave: File? = null
    private val saver = registerForActivityResult(ActivityResultContracts.CreateDocument("application/octet-stream")) { uri ->
        val src = pendingSave
        if (uri != null && src != null) {
            try {
                contentResolver.openOutputStream(uri)?.use { o -> src.inputStream().use { it.copyTo(o) } }
                toast(R.string.pc_saved)
            } catch (_: Exception) {
                toast(R.string.pc_save_failed)
            }
        }
    }

    override fun onDestroy() {
        executor.shutdown()
        super.onDestroy()
    }

    /** Bekleme perdesi. */
    protected fun buildProgress(): View {
        progress = LinearLayout(this).apply {
            gravity = Gravity.CENTER
            orientation = LinearLayout.VERTICAL
            setBackgroundColor(0xA6000000.toInt())
            addView(CircularProgressIndicator(this@MeasureBase).apply { isIndeterminate = true })
            progressText = TextView(this@MeasureBase).apply { setTextColor(-1); textSize = 14f; gravity = Gravity.CENTER; setPadding(dp(24), dp(14), dp(24), 0) }
            addView(progressText)
            visibility = View.GONE; isClickable = true
        }
        return progress
    }

    /** Bulanık, karanlık, eğik, taşan fotoğraf için uyarılar. */
    protected fun warnings(d: Measurement): List<String> {
        val m = d.meta ?: return emptyList()
        val list = ArrayList<String>()
        if (m[VisionNative.M_TOUCHES] > 0.5) list.add(getString(R.string.cm_warn_border))
        val blurMm = m[VisionNative.M_BLUR] * d.coinDiameter / (2 * max(1.0, m[VisionNative.M_COIN_A]))
        if (blurMm > 0.9) list.add(getString(R.string.cm_warn_blur))
        if (m[VisionNative.M_TILT] > 10) list.add(getString(R.string.cm_warn_tilt, m[VisionNative.M_TILT].roundToInt()))
        if (m[VisionNative.M_BRIGHTNESS] < 95) list.add(getString(R.string.cm_warn_dark))
        if (m[VisionNative.M_CLIPPED] > 0.4) list.add(getString(R.string.cm_warn_bright))
        if (m[VisionNative.M_COVERAGE] < 0.6) list.add(getString(R.string.cm_warn_coin))
        return list
    }

    /** Fotoğrafı çözer, düzeltilmiş resmi yazar, bulunan parayı sonraki çözüm için saklar. */
    protected fun solve(d: Measurement, p: Bitmap): Pair<Int, Bitmap?> {
        val (status, r) = d.analyze(p)
        if (r != null) try { FileOutputStream(d.rectFile).use { r.compress(Bitmap.CompressFormat.JPEG, 92, it) } } catch (_: IOException) {}
        if (status != VisionNative.NO_COIN && status != VisionNative.NO_POSE) d.meta?.let { m ->
            d.hint = doubleArrayOf(m[1] / p.width, m[2] / p.height, m[VisionNative.M_COIN_A] / minOf(p.width, p.height))
        }
        return status to r
    }

    /** Gösterilen hata payı 0,1 mm altına inmez, yukarı yuvarlanır. */
    protected fun errorOf(v: Double) = max(0.1, Math.ceil(v * 10) / 10)

    protected fun dp(v: Int) = (v * resources.displayMetrics.density).roundToInt()

    protected fun fmt(v: Double) = Measurement.fmt(v)

    protected fun field(label: Int, onClick: () -> Unit): View {
        val shape = GradientDrawable().apply {
            cornerRadius = dp(12).toFloat(); setColor(getColor(R.color.surface_solid)); setStroke(dp(1), getColor(R.color.outline))
        }
        return LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(dp(12), dp(7), dp(12), dp(7))
            background = RippleDrawable(ColorStateList.valueOf(0x22000000), shape, null)
            isClickable = true; isFocusable = true
            addView(TextView(context).apply { setText(label); textSize = 12f; setTextColor(getColor(R.color.text_secondary)) })
            addView(TextView(context).apply {
                id = VALUE_ID; textSize = 15f; setTypeface(typeface, Typeface.BOLD); setTextColor(getColor(R.color.text)); maxLines = 1
            })
            setOnClickListener { onClick() }
        }
    }

    protected fun chip(text: String, on: Boolean = false, onClick: () -> Unit) = MaterialButton(
        this, null, com.google.android.material.R.attr.materialButtonOutlinedStyle,
    ).apply {
        this.text = text; isAllCaps = false; minWidth = 0; minimumWidth = 0; textSize = 13f
        setPadding(dp(14), 0, dp(14), 0)
        setTextColor(getColor(if (on) R.color.on_accent_container else R.color.text))
        if (on) backgroundTintList = ColorStateList.valueOf(getColor(R.color.accent_container))
        setOnClickListener { onClick() }
        layoutParams = LinearLayout.LayoutParams(-2, dp(48)).apply { marginEnd = dp(8) }
    }

    protected fun stepName(v: Double) = if (v == Math.rint(v)) v.toInt().toString() else fmt(v)

    protected fun work(text: Int, job: () -> (() -> Unit)) {
        if (busy) return
        busy = true
        progressText.setText(text)
        progress.visibility = View.VISIBLE
        executor.execute {
            val done = try { job() } catch (_: OutOfMemoryError) { { toast(R.string.cm_memory) } }
            catch (_: Exception) { { toast(R.string.cm_failed) } }
            runOnUiThread {
                if (isDestroyed) return@runOnUiThread
                busy = false
                progress.visibility = View.GONE
                done()
            }
        }
    }

    /** Uzun kenarı en çok 4000 piksel, EXIF yönü uygulanmış fotoğraf. */
    protected fun decode(f: File, data: Measurement): Bitmap? {
        val o = BitmapFactory.Options().apply { inJustDecodeBounds = true }
        BitmapFactory.decodeFile(f.absolutePath, o)
        if (o.outWidth <= 0) return null
        var sample = 1
        while (max(o.outWidth, o.outHeight) / sample > 6200) sample *= 2
        val raw = BitmapFactory.decodeFile(f.absolutePath, BitmapFactory.Options().apply {
            inSampleSize = sample; inPreferredConfig = Bitmap.Config.ARGB_8888
        }) ?: return null
        var deg = 0
        try {
            val e = ExifInterface(f.absolutePath)
            deg = when (e.getAttributeInt(ExifInterface.TAG_ORIENTATION, ExifInterface.ORIENTATION_NORMAL)) {
                ExifInterface.ORIENTATION_ROTATE_90 -> 90
                ExifInterface.ORIENTATION_ROTATE_180 -> 180
                ExifInterface.ORIENTATION_ROTATE_270 -> 270
                else -> 0
            }
            // Galeriden gelen fotoğraf: 35 mm eşdeğer odaktan (43,27 mm köşegen; 4:3 karede uzun kenar 34,6 mm)
            if (data.focal <= 0) {
                val eq = e.getAttributeInt(ExifInterface.TAG_FOCAL_LENGTH_IN_35MM_FILM, 0)
                if (eq in 15..200) data.focal = eq / 34.6
            }
        } catch (_: Exception) {}
        val k = minOf(1f, 4000f / max(raw.width, raw.height))
        if (deg == 0 && k == 1f) return raw
        val m = Matrix().apply { postScale(k, k); postRotate(deg.toFloat()) }
        val out = Bitmap.createBitmap(raw, 0, 0, raw.width, raw.height, m, true)
        if (out !== raw) raw.recycle()
        return out
    }

    protected fun number(hintText: String, value: Double, suffix: String = "mm"): Pair<TextInputLayout, TextInputEditText> {
        val e = TextInputEditText(this).apply {
            inputType = InputType.TYPE_CLASS_NUMBER or InputType.TYPE_NUMBER_FLAG_DECIMAL
            if (value > 0) setText(String.format(Locale.getDefault(), if (value * 10 == Math.rint(value * 10)) "%.1f" else "%.2f", value))
            setSelectAllOnFocus(true)
        }
        return TextInputLayout(this).apply { hint = hintText; suffixText = suffix; addView(e) } to e
    }

    protected fun parse(e: EditText): Double? =
        e.text?.toString()?.trim()?.replace(',', '.')?.toDoubleOrNull()?.takeIf { it > 0 }

    protected fun form(vararg views: View) = LinearLayout(this).apply {
        orientation = LinearLayout.VERTICAL
        setPadding(dp(22), dp(8), dp(22), 0)
        views.forEach { addView(it, LinearLayout.LayoutParams(-1, -2).apply { bottomMargin = dp(8) }) }
    }

    protected fun note(text: String) = TextView(this).apply { this.text = text; textSize = 13f; setTextColor(getColor(R.color.text_secondary)) }

    /** Ekranın ortasına yeni delik; yeri sol alttan verilir. */
    protected fun addHole() {
        val c = view.centerMm() ?: return
        val b = data.shapes[0].bounds()
        val (l, e) = number(getString(R.string.pc_diameter), 0.0)
        val (xl, xe) = number(getString(R.string.cm_from_left), (c[0] - b[0]).coerceIn(0.1, data.width))
        val (yl, ye) = number(getString(R.string.cm_from_bottom), (b[3] - c[1]).coerceIn(0.1, data.height))
        MaterialAlertDialogBuilder(this).setTitle(R.string.pc_add_hole).setView(form(l, xl, yl))
            .setPositiveButton(android.R.string.ok) { _, _ ->
                val d = parse(e) ?: return@setPositiveButton
                val x = parse(xe) ?: return@setPositiveButton
                val y = parse(ye) ?: return@setPositiveButton
                data.added.add(doubleArrayOf(x - data.width / 2, data.height / 2 - y, d))
                recompute()
            }
            .setNegativeButton(R.string.pc_cancel, null).show()
        e.requestFocus()
    }

    protected fun editHole(shape: FitShape) {
        if (busy) return
        // Havşa izine dokunulduysa asıl delik düzenlenir
        val s = if (shape.inner) data.holeInside(shape) ?: shape else shape
        if (!s.circle) { pocketDialog(s); return }
        val measured = 2 * s.r
        val now = data.spec(s)
        val h = now.copy()
        val same = data.sameSize(s)
        val ring = data.ringAround(s)

        val (dl, de) = number(getString(R.string.pc_diameter), if (h.diameter > 0) h.diameter else measured)
        val (hl, he) = number(getString(R.string.cm_depth), h.depth)
        val (bl, be) = number(getString(R.string.cm_bore_d), if (h.boreD > 0) h.boreD else if (ring > 0) ring else boreFor(measured).first)
        val (bhl, bhe) = number(getString(R.string.cm_bore_depth), if (h.boreDepth > 0) h.boreDepth else minOf(boreFor(measured).second, data.thickness * 0.6))
        val (sl, se) = number(getString(R.string.cm_sink_d), if (h.sinkD > 0) h.sinkD else if (ring > 0) ring else measured * 2)
        val (al, ae) = number(getString(R.string.cm_sink_angle), h.sinkAngle, "°")
        var thread = if (h.thread > 0) h.thread else HoleSpec.nearestThread(measured)
        val threadButton = MaterialButton(this, null, com.google.android.material.R.attr.materialButtonOutlinedStyle).apply {
            isAllCaps = false; text = Measurement.threadName(thread) + "  ▾"
            setOnClickListener {
                val names = HoleSpec.THREADS.map { Measurement.threadName(it.first) + "  ·  " + getString(R.string.cm_drill, fmt(it.second)) }
                MaterialAlertDialogBuilder(this@MeasureBase).setTitle(R.string.cm_type_thread)
                    .setItems(names.toTypedArray()) { _, w -> thread = HoleSpec.THREADS[w].first; text = Measurement.threadName(thread) + "  ▾" }.show()
            }
        }
        val depthNote = note(getString(R.string.cm_thread_depth_note))
        val types = listOf(HoleSpec.THROUGH to R.string.cm_type_through, HoleSpec.BLIND to R.string.cm_type_blind,
            HoleSpec.THREAD to R.string.cm_type_thread, HoleSpec.CBORE to R.string.cm_type_cbore, HoleSpec.CSINK to R.string.cm_type_csink)
        val group = RadioGroup(this)
        val ids = HashMap<Int, Int>()
        fun show(t: Int) {
            fun v(x: View, on: Boolean) { x.visibility = if (on) View.VISIBLE else View.GONE }
            v(dl, t != HoleSpec.THREAD)
            v(hl, t == HoleSpec.BLIND || t == HoleSpec.THREAD)
            v(depthNote, t == HoleSpec.THREAD)
            v(threadButton, t == HoleSpec.THREAD)
            v(bl, t == HoleSpec.CBORE); v(bhl, t == HoleSpec.CBORE)
            v(sl, t == HoleSpec.CSINK); v(al, t == HoleSpec.CSINK)
        }
        for ((t, r) in types) group.addView(RadioButton(this).apply {
            id = View.generateViewId(); ids[id] = t; setText(r); minHeight = dp(44)
        })
        val all = CheckBox(this).apply { text = getString(R.string.cm_apply_same, same.size); isChecked = true; if (same.size < 2) visibility = View.GONE }
        val start = when {
            h.type != HoleSpec.IGNORE && holesTouched(s) -> h.type
            s.inner -> HoleSpec.BLIND
            ring > 0 -> HoleSpec.CBORE
            else -> HoleSpec.THROUGH
        }
        group.setOnCheckedChangeListener { _, id -> show(ids[id] ?: 0) }
        group.check(ids.entries.first { it.value == start }.key)
        show(start)
        val body = ScrollView(this).apply {
            addView(form(note(getString(R.string.cm_hole_found, fmt(measured))), group, dl, threadButton, bl, bhl, sl, al, hl, depthNote, all))
        }
        val d = MaterialAlertDialogBuilder(this).setTitle(R.string.pc_hole_title).setView(body)
            .setPositiveButton(android.R.string.ok, null)
            .setNeutralButton(if (s.inner) R.string.cm_ignore else R.string.pc_delete) { _, _ ->
                if (s.src >= Measurement.ADDED) data.removeAdded(s.src - Measurement.ADDED)
                else for (q in if (all.isChecked) same else listOf(s)) data.holes[q.src] = HoleSpec(HoleSpec.IGNORE)
                recompute()
            }
            .setNegativeButton(R.string.pc_cancel, null).create()
        d.setOnShowListener {
            d.getButton(android.content.DialogInterface.BUTTON_POSITIVE).setOnClickListener {
                val t = ids[group.checkedRadioButtonId] ?: HoleSpec.THROUGH
                val dia = parse(de); val depth = parse(he) ?: 0.0
                val top = data.thickness
                listOf(dl, hl, bl, bhl, sl, al).forEach { it.error = null }
                when {
                    t != HoleSpec.THREAD && dia == null -> { dl.error = getString(R.string.cm_need_value); return@setOnClickListener }
                    t == HoleSpec.BLIND && depth <= 0 -> { hl.error = getString(R.string.cm_need_value); return@setOnClickListener }
                    (t == HoleSpec.BLIND || t == HoleSpec.THREAD) && depth >= top && depth > 0 -> { hl.error = getString(R.string.cm_depth_limit, fmt(top)); return@setOnClickListener }
                    t == HoleSpec.CBORE && (parse(be) ?: 0.0) <= (dia ?: 0.0) -> { bl.error = getString(R.string.cm_bigger_than_hole); return@setOnClickListener }
                    t == HoleSpec.CBORE && (parse(bhe) ?: top) >= top -> { bhl.error = getString(R.string.cm_depth_limit, fmt(top)); return@setOnClickListener }
                    t == HoleSpec.CSINK && (parse(se) ?: 0.0) <= (dia ?: 0.0) -> { sl.error = getString(R.string.cm_bigger_than_hole); return@setOnClickListener }
                    t == HoleSpec.CSINK && (parse(ae) ?: 0.0) !in 30.0..150.0 -> { al.error = getString(R.string.cm_need_value); return@setOnClickListener }
                }
                val r = HoleSpec(t, diameter = dia?.takeIf { abs(it - measured) > 0.051 } ?: 0.0, depth = if (t == HoleSpec.BLIND || t == HoleSpec.THREAD) depth else 0.0,
                    boreD = parse(be) ?: 0.0, boreDepth = parse(bhe) ?: 0.0, sinkD = parse(se) ?: 0.0, sinkAngle = parse(ae) ?: 90.0,
                    thread = if (t == HoleSpec.THREAD) thread else 0.0)
                for (q in if (all.isChecked) same else listOf(s)) data.holes[q.src] = r.copy()
                d.dismiss()
                recompute()
            }
        }
        d.show()
    }

    protected fun holesTouched(s: FitShape) = data.holes.containsKey(s.src)

    /** İmbus cıvata (ISO 4762) yuvası için yaklaşık çap ve derinlik. */
    protected fun boreFor(d: Double): Pair<Double, Double> {
        val t = listOf(3.4 to (6.5 to 3.4), 4.5 to (8.0 to 4.4), 5.5 to (10.0 to 5.4), 6.6 to (11.0 to 6.4), 9.0 to (15.0 to 8.6),
            11.0 to (18.0 to 10.6), 13.5 to (20.0 to 12.6), 17.5 to (26.0 to 16.6), 22.0 to (33.0 to 20.6))
        val n = t.minByOrNull { abs(it.first - d) }!!
        return if (abs(n.first - d) < 0.12 * d) n.second else (Math.rint(d * 1.8) to Math.rint(d))
    }

    protected fun pocketDialog(s: FitShape) {
        val h = data.spec(s)
        val through = RadioButton(this).apply { id = View.generateViewId(); setText(R.string.cm_type_through); minHeight = dp(44) }
        val pocket = RadioButton(this).apply { id = View.generateViewId(); setText(R.string.cm_type_pocket); minHeight = dp(44) }
        val (dl, de) = number(getString(R.string.cm_depth), h.depth)
        val group = RadioGroup(this).apply {
            addView(through); addView(pocket)
            setOnCheckedChangeListener { _, id -> dl.visibility = if (id == pocket.id) View.VISIBLE else View.GONE }
        }
        dl.visibility = View.GONE
        group.check(if (h.type == HoleSpec.BLIND) pocket.id else through.id)
        val d = MaterialAlertDialogBuilder(this).setTitle(R.string.cm_slot_title).setView(form(group, dl))
            .setPositiveButton(android.R.string.ok, null)
            .setNeutralButton(R.string.pc_delete) { _, _ -> data.holes[s.src] = HoleSpec(HoleSpec.IGNORE); recompute() }
            .setNegativeButton(R.string.pc_cancel, null).create()
        d.setOnShowListener {
            d.getButton(android.content.DialogInterface.BUTTON_POSITIVE).setOnClickListener {
                val blind = group.checkedRadioButtonId == pocket.id
                val v = parse(de) ?: 0.0
                if (blind && (v <= 0 || v >= data.thickness)) { dl.error = getString(R.string.cm_depth_limit, fmt(data.thickness)); return@setOnClickListener }
                data.holes[s.src] = if (blind) HoleSpec(HoleSpec.BLIND, depth = v) else HoleSpec()
                d.dismiss()
                recompute()
            }
        }
        d.show()
    }

    protected fun showResult(file: File, r: DoubleArray, error: Double, dxf: (() -> Unit)?) {
        val sheet = BottomSheetDialog(this)
        val box = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL; setPadding(dp(12), dp(20), dp(12), dp(16)) }
        box.addView(TextView(this).apply {
            setText(R.string.cm_result_title); textSize = 20f; setTypeface(typeface, Typeface.BOLD)
            setTextColor(getColor(R.color.text)); setPadding(dp(12), 0, dp(12), dp(4))
        })
        box.addView(TextView(this).apply {
            text = getString(R.string.cm_result, fmt(r[1]), fmt(r[2]), fmt(r[3]), String.format(Locale.getDefault(), "%,.1f", r[0] / 1000),
                String.format(Locale.getDefault(), "%,.0f", r[0] / 1000 * 7.85), fmt(errorOf(error)))
            textSize = 14f; setTextColor(getColor(R.color.text_secondary)); setPadding(dp(12), 0, dp(12), dp(10))
        })
        fun row(icon: Int, title: Int, note: Int, onClick: () -> Unit) {
            box.addView(LinearLayout(this).apply {
                gravity = Gravity.CENTER_VERTICAL
                setPadding(dp(12), dp(10), dp(12), dp(10))
                background = RippleDrawable(ColorStateList.valueOf(0x22000000), null, GradientDrawable().apply { cornerRadius = dp(12).toFloat(); setColor(-1) })
                isClickable = true; isFocusable = true
                addView(ImageView(context).apply { setImageResource(icon); imageTintList = ColorStateList.valueOf(getColor(R.color.accent)) }, LinearLayout.LayoutParams(dp(26), dp(26)))
                addView(LinearLayout(context).apply {
                    orientation = LinearLayout.VERTICAL
                    setPadding(dp(16), 0, 0, 0)
                    addView(TextView(context).apply { setText(title); textSize = 16f; setTextColor(getColor(R.color.text)) })
                    addView(TextView(context).apply { setText(note); textSize = 12.5f; setTextColor(getColor(R.color.text_secondary)) })
                })
                setOnClickListener { sheet.dismiss(); onClick() }
            }, LinearLayout.LayoutParams(-1, -2))
        }
        row(R.drawable.ic_cube, R.string.cm_row_view, R.string.cm_row_view_note) { openInViewer(file, false) }
        row(R.drawable.ic_drawing, R.string.cm_row_drawing, R.string.cm_row_drawing_note) { openInViewer(file, true) }
        if (dxf != null) row(R.drawable.ic_dxf, R.string.cm_dxf_title, R.string.cm_row_dxf_note) { dxf() }
        row(R.drawable.ic_save, R.string.pc_save, R.string.cm_row_save_note) { formats(file, false) }
        row(R.drawable.ic_share, R.string.pc_share, R.string.cm_row_save_note) { formats(file, true) }
        sheet.setContentView(ScrollView(this).apply { addView(box) })
        sheet.behavior.state = BottomSheetBehavior.STATE_EXPANDED
        sheet.behavior.skipCollapsed = true
        sheet.show()
    }

    protected fun formats(step: File, share: Boolean) {
        val base = step.absolutePath.substringBeforeLast('.')
        val files = listOf(step, File("$base.igs"), File("$base.brep")).filter { it.exists() && it.length() > 0 }
        val names = files.map { when (it.extension) { "igs" -> "IGES (.igs)"; "brep" -> "BREP (.brep)"; else -> "STEP (.step)" } }
        MaterialAlertDialogBuilder(this).setTitle(if (share) R.string.pc_share else R.string.pc_save_as)
            .setItems(names.toTypedArray()) { _, w -> if (share) share(files[w]) else save(files[w]) }.show()
    }

    protected fun save(f: File) { pendingSave = f; saver.launch(f.name) }

    protected fun uri(f: File): Uri = FileProvider.getUriForFile(this, "$packageName.files", f)

    protected fun share(f: File) {
        startActivity(Intent.createChooser(Intent(Intent.ACTION_SEND).apply {
            type = if (f.extension == "dxf") "application/dxf" else "application/octet-stream"
            putExtra(Intent.EXTRA_STREAM, uri(f))
            addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
        }, getString(R.string.pc_share)))
    }

    protected fun openInViewer(f: File, drawing: Boolean) {
        val threads = threadHints()
        startActivity(Intent(this, MainActivity::class.java).apply {
            action = Intent.ACTION_VIEW
            data = uri(f)
            putExtra(MainActivity.EXTRA_OPEN_DRAWING, drawing)
            putExtra(MainActivity.EXTRA_THREADS, threads)
            addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
        })
    }

    protected fun rename() {
        val e = TextInputEditText(this).apply { setText(project.name); setSingleLine() }
        val l = TextInputLayout(this).apply { hint = getString(R.string.pc_name); addView(e) }
        MaterialAlertDialogBuilder(this).setTitle(R.string.cm_rename).setView(form(l))
            .setPositiveButton(android.R.string.ok) { _, _ ->
                val n = e.text?.toString()?.trim().orEmpty()
                if (n.isNotEmpty()) { project.name = n; try { persist() } catch (_: Exception) {} }
            }
            .setNegativeButton(R.string.pc_cancel, null).show()
    }

    protected fun confirmDelete() {
        MaterialAlertDialogBuilder(this).setMessage(R.string.pc_delete_confirm)
            .setPositiveButton(R.string.pc_delete) { _, _ -> project.dir.deleteRecursively(); finish() }
            .setNegativeButton(R.string.pc_cancel, null).show()
    }

    protected fun toast(res: Int, long: Boolean = false) =
        Toast.makeText(this, res, if (long) Toast.LENGTH_LONG else Toast.LENGTH_SHORT).show()

    companion object {
        val VALUE_ID = View.generateViewId()
    }
}
