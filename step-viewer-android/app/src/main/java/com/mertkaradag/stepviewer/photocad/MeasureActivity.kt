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
 * Para ile ölçülen fotoğrafın sonuç ekranı: bulunan ölçüler, tahmini hata, kalınlık, kumpas
 * ölçüsü, delik tipleri; ardından katı model, teknik resim ve 1:1 DXF.
 */
class MeasureActivity : AppCompatActivity(), MeasureView.Listener {

    private val executor = Executors.newSingleThreadExecutor()
    private lateinit var project: PhotoCadProject
    private lateinit var data: Measurement
    private var photo: Bitmap? = null
    private var rect: Bitmap? = null
    private var busy = false
    private var coinTries = 0
    private var roundDismissed = false
    private var ringDismissed = false

    private lateinit var toolbar: MaterialToolbar
    private lateinit var view: MeasureView
    private lateinit var hint: TextView
    private lateinit var progress: View
    private lateinit var progressText: TextView
    private lateinit var info: TextView
    private lateinit var infoNote: TextView
    private lateinit var tip: LinearLayout
    private lateinit var tipText: TextView
    private lateinit var tipButton: MaterialButton
    private lateinit var thicknessValue: TextView
    private lateinit var caliperValue: TextView
    private lateinit var chips: LinearLayout
    private lateinit var panel: View

    private fun dp(v: Int) = (v * resources.displayMetrics.density).roundToInt()
    private fun fmt(v: Double) = Measurement.fmt(v)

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

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        setResult(RESULT_OK)
        val id = intent.getStringExtra(PhotoCadActivity.EXTRA_PROJECT)
        val p = id?.let { PhotoCadProject.load(File(PhotoCadProject.root(this), it)) }
        val m = p?.let { Measurement.load(it) }
        if (p == null || m == null) { toast(R.string.pc_image_failed); finish(); return }
        project = p; data = m
        buildUi()
        if (m.meta != null && m.raw != null && m.rectFile.exists()) reopen() else analyze()
    }

    override fun onDestroy() {
        executor.shutdown()
        super.onDestroy()
    }

    // -- Arayüz ---------------------------------------------------------------------

    private fun buildUi() {
        val root = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setBackgroundColor(getColor(R.color.background))
        }
        toolbar = MaterialToolbar(this).apply {
            setTitle(R.string.cm_review_title)
            setNavigationIcon(androidx.appcompat.R.drawable.abc_ic_ab_back_material)
            setNavigationOnClickListener { onBackPressedDispatcher.onBackPressed() }
            menu.add(0, 1, 0, R.string.cm_retake)
            menu.add(0, 2, 1, R.string.cm_rename)
            menu.add(0, 3, 2, R.string.pc_menu_help)
            menu.add(0, 4, 3, R.string.pc_menu_delete)
            setOnMenuItemClickListener {
                when (it.itemId) {
                    1 -> retake()
                    2 -> rename()
                    3 -> CoinGuide.show(this@MeasureActivity) {}
                    4 -> confirmDelete()
                }
                true
            }
        }
        root.addView(toolbar)

        val frame = FrameLayout(this)
        view = MeasureView(this).also { it.listener = this; it.contentDescription = getString(R.string.cm_review_title) }
        frame.addView(view, FrameLayout.LayoutParams(-1, -1))
        hint = TextView(this).apply {
            setTextColor(-1); textSize = 14f; gravity = Gravity.CENTER
            setPadding(dp(14), dp(10), dp(14), dp(10)); setBackgroundColor(0xD9121620.toInt())
        }
        frame.addView(hint, FrameLayout.LayoutParams(-1, -2, Gravity.TOP))
        tip = LinearLayout(this).apply {
            gravity = Gravity.CENTER_VERTICAL
            setPadding(dp(14), dp(4), dp(4), dp(4))
            background = GradientDrawable().apply { cornerRadius = dp(16).toFloat(); setColor(getColor(R.color.accent_container)) }
            elevation = dp(3).toFloat()
            visibility = View.GONE
        }
        tipText = TextView(this).apply { textSize = 13f; setTextColor(getColor(R.color.on_accent_container)); setPadding(0, dp(6), 0, dp(6)) }
        tip.addView(tipText, LinearLayout.LayoutParams(0, -2, 1f))
        tipButton = MaterialButton(this, null, com.google.android.material.R.attr.borderlessButtonStyle).apply { isAllCaps = false }
        tip.addView(tipButton)
        tip.addView(ImageView(this).apply {
            setImageResource(R.drawable.ic_close); setPadding(dp(14), dp(14), dp(14), dp(14))
            imageTintList = ColorStateList.valueOf(getColor(R.color.on_accent_container))
            contentDescription = getString(R.string.cm_dismiss)
            setOnClickListener { tipDismiss() }
        }, LinearLayout.LayoutParams(dp(48), dp(48)))
        frame.addView(tip, FrameLayout.LayoutParams(-1, -2, Gravity.BOTTOM).apply { setMargins(dp(10), 0, dp(10), dp(10)) })
        progress = LinearLayout(this).apply {
            gravity = Gravity.CENTER
            orientation = LinearLayout.VERTICAL
            setBackgroundColor(0xA6000000.toInt())
            addView(CircularProgressIndicator(this@MeasureActivity).apply { isIndeterminate = true })
            progressText = TextView(this@MeasureActivity).apply { setTextColor(-1); textSize = 14f; gravity = Gravity.CENTER; setPadding(dp(24), dp(14), dp(24), 0) }
            addView(progressText)
            visibility = View.GONE; isClickable = true
        }
        frame.addView(progress, FrameLayout.LayoutParams(-1, -1))
        root.addView(frame, LinearLayout.LayoutParams(-1, 0, 1f))

        val box = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL; setPadding(dp(14), dp(10), dp(14), dp(10)) }
        info = TextView(this).apply { textSize = 18f; setTypeface(typeface, Typeface.BOLD); setTextColor(getColor(R.color.text)) }
        infoNote = TextView(this).apply { textSize = 13f; setTextColor(getColor(R.color.text_secondary)); setPadding(0, dp(2), 0, dp(8)) }
        box.addView(info); box.addView(infoNote)
        val fields = LinearLayout(this)
        fields.addView(field(R.string.pc_thickness) { askThickness() }.also { thicknessValue = it.findViewById(VALUE_ID) },
            LinearLayout.LayoutParams(0, -2, 1f).apply { marginEnd = dp(8) })
        fields.addView(field(R.string.cm_caliper) { onDimension(caliperTarget()) }.also { caliperValue = it.findViewById(VALUE_ID) },
            LinearLayout.LayoutParams(0, -2, 1f))
        box.addView(fields)
        chips = LinearLayout(this).apply { setPadding(0, dp(6), 0, dp(6)) }
        box.addView(HorizontalScrollView(this).apply { isHorizontalScrollBarEnabled = false; addView(chips) })
        val main = LinearLayout(this)
        main.addView(MaterialButton(this).apply {
            setText(R.string.cm_make_solid); isAllCaps = false; textSize = 15f
            setOnClickListener { build(false) }
        }, LinearLayout.LayoutParams(0, dp(54), 1.2f).apply { marginEnd = dp(8) })
        main.addView(MaterialButton(this).apply {
            setText(R.string.cm_make_drawing); isAllCaps = false; textSize = 15f
            backgroundTintList = ColorStateList.valueOf(getColor(R.color.accent_container))
            setTextColor(getColor(R.color.on_accent_container))
            setOnClickListener { build(true) }
        }, LinearLayout.LayoutParams(0, dp(54), 1.2f).apply { marginEnd = dp(8) })
        main.addView(MaterialButton(this).apply {
            text = "DXF"; isAllCaps = false; textSize = 15f
            contentDescription = getString(R.string.cm_dxf_title)
            backgroundTintList = ColorStateList.valueOf(getColor(R.color.accent_container))
            setTextColor(getColor(R.color.on_accent_container))
            setOnClickListener { makeDxf() }
        }, LinearLayout.LayoutParams(0, dp(54), 0.7f))
        box.addView(main)
        panel = box
        root.addView(box)

        ViewCompat.setOnApplyWindowInsetsListener(root) { v, insets ->
            val bars = insets.getInsets(WindowInsetsCompat.Type.systemBars() or WindowInsetsCompat.Type.displayCutout())
            v.updatePadding(left = bars.left, top = bars.top, right = bars.right, bottom = bars.bottom)
            insets
        }
        setContentView(root)
        panel.visibility = View.GONE
    }

    private fun field(label: Int, onClick: () -> Unit): View {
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

    private fun chip(text: String, on: Boolean = false, onClick: () -> Unit) = MaterialButton(
        this, null, com.google.android.material.R.attr.materialButtonOutlinedStyle,
    ).apply {
        this.text = text; isAllCaps = false; minWidth = 0; minimumWidth = 0; textSize = 13f
        setPadding(dp(14), 0, dp(14), 0)
        setTextColor(getColor(if (on) R.color.on_accent_container else R.color.text))
        if (on) backgroundTintList = ColorStateList.valueOf(getColor(R.color.accent_container))
        setOnClickListener { onClick() }
        layoutParams = LinearLayout.LayoutParams(-2, dp(48)).apply { marginEnd = dp(8) }
    }

    private fun refresh() {
        val ok = data.shapes.isNotEmpty()
        panel.visibility = if (ok) View.VISIBLE else View.GONE
        if (!ok) { tip.visibility = View.GONE; return }
        info.text = getString(R.string.cm_size_line, fmt(data.width), fmt(data.height), fmt(data.thickness))
        val err = max(0.1, Math.ceil(data.error * 10) / 10)
        infoNote.text = getString(if (data.calibrated) R.string.cm_error_caliper else R.string.cm_error_coin, fmt(err), data.coinLabel)
        thicknessValue.text = getString(R.string.cm_mm, fmt(data.thickness))
        caliperValue.text = if (data.calibrated) getString(R.string.cm_mm, fmt(data.calValue)) else getString(R.string.cm_caliper_none)
        caliperValue.setTextColor(getColor(if (data.calibrated) R.color.text else R.color.accent_dark))
        chips.removeAllViews()
        chips.addView(chip(getString(R.string.cm_chip_coin, data.coinLabel)) { changeCoin() })
        chips.addView(chip(getString(R.string.cm_chip_round, if (data.roundStep > 0) getString(R.string.cm_mm, stepName(data.roundStep)) else getString(R.string.cm_off)), data.roundStep > 0) { askRound() })
        chips.addView(chip(getString(R.string.cm_chip_tidy), data.tidy) { data.tidy = !data.tidy; recompute() })
        chips.addView(chip(getString(R.string.pc_add_hole)) { addHole() })
        chips.addView(chip(getString(R.string.cm_chip_outline)) { outlineSettings() })
        if (view.mode == MeasureView.Mode.EDIT) { hint.setText(R.string.cm_hint_edit); hint.visibility = View.VISIBLE }
        showTip()
    }

    private fun stepName(v: Double) = if (v == Math.rint(v)) v.toInt().toString() else fmt(v)

    // -- Öneriler -----------------------------------------------------------------------

    private var tipDismiss: () -> Unit = {}

    private fun showTip() {
        tip.visibility = View.GONE
        if (view.mode != MeasureView.Mode.EDIT || !data.thicknessSet) return
        // 1) Ölçüler tam sayıya çok yakınsa yuvarlama önerisi
        val lim = if (data.calibrated) 0.3 else 0.18 // geniş tutulursa hemen her ölçü "tam sayıya yakın" çıkar
        if (!roundDismissed && data.roundStep == 0.0 && data.edits.isEmpty() &&
            abs(data.width - Math.rint(data.width)) < lim && abs(data.height - Math.rint(data.height)) < lim) {
            tipText.text = getString(R.string.cm_tip_round, stepName(Math.rint(data.width)), stepName(Math.rint(data.height)))
            tipButton.setText(R.string.cm_apply)
            tipButton.setOnClickListener { data.roundStep = 1.0; recompute() }
            tipDismiss = { roundDismissed = true; showTip() }
            tip.visibility = View.VISIBLE
            return
        }
        // 2) Deliğin çevresinde halka (havşa) ya da yüzeyde daire (kör delik)
        if (ringDismissed) return
        val rings = data.shapes.filter { it.inner && data.spec(it).type == HoleSpec.IGNORE }
        val hole = rings.firstNotNullOfOrNull { r -> data.holeInside(r)?.takeIf { data.spec(it).type == HoleSpec.THROUGH } }
        val blind = rings.firstOrNull { data.holeInside(it) == null }
        val target = hole ?: blind ?: return
        tipText.setText(if (hole != null) R.string.cm_tip_ring else R.string.cm_tip_blind)
        tipButton.setText(R.string.cm_choose)
        tipButton.setOnClickListener { onHole(target) }
        tipDismiss = { ringDismissed = true; showTip() }
        tip.visibility = View.VISIBLE
    }

    // -- Fotoğraf çözümleme ----------------------------------------------------------------

    private fun work(text: Int, job: () -> (() -> Unit)) {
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

    private fun reopen() = work(R.string.pc_loading_image) {
        val r = BitmapFactory.decodeFile(data.rectFile.absolutePath)
        val ok = r != null && data.compute()
        return@work {
            if (!ok) analyze() else {
                rect = r
                view.bitmap = r; view.data = data; view.mode = MeasureView.Mode.EDIT
                refresh()
            }
        }
    }

    private fun analyze() = work(R.string.cm_measuring) {
        val p = photo ?: decode(data.photoFile)
        photo = p
        if (p == null) return@work { toast(R.string.pc_image_failed); finish() }
        val (status, r) = data.analyze(p)
        if (r != null) try { FileOutputStream(data.rectFile).use { r.compress(Bitmap.CompressFormat.JPEG, 92, it) } } catch (_: IOException) {}
        val ok = status == VisionNative.OK && data.compute()
        if (status != VisionNative.NO_COIN && status != VisionNative.NO_POSE) {
            // Bulunan para bir sonraki çözümde (ör. para değişince) başlangıç olur
            data.meta?.let { m ->
                data.hint = doubleArrayOf(m[1] / p.width, m[2] / p.height, m[VisionNative.M_COIN_A] / minOf(p.width, p.height))
            }
        }
        data.save()
        return@work {
            view.data = data
            when {
                ok -> {
                    photo = null; rect = r
                    view.bitmap = r; view.mode = MeasureView.Mode.EDIT
                    view.fit()
                    refresh()
                    showWarnings { if (!data.thicknessSet) askThickness() }
                }
                status == VisionNative.NO_COIN || status == VisionNative.NO_POSE -> {
                    view.bitmap = p; view.mode = MeasureView.Mode.PICK_COIN
                    hint.text = getString(if (data.hint == null && coinTries == 0) R.string.cm_tap_coin else R.string.cm_tap_coin_failed, data.coinLabel)
                    hint.visibility = View.VISIBLE
                    refresh()
                    if (coinTries >= 2) coinHelp()
                    coinTries++
                }
                else -> {
                    photo = null; rect = r
                    view.bitmap = r; view.mode = MeasureView.Mode.PICK_PART
                    hint.setText(R.string.cm_tap_part); hint.visibility = View.VISIBLE
                    refresh()
                }
            }
        }
    }

    private fun coinHelp() {
        MaterialAlertDialogBuilder(this).setMessage(R.string.cm_coin_help)
            .setPositiveButton(R.string.cm_retake) { _, _ -> retake() }
            .setNegativeButton(R.string.pc_cancel, null).show()
    }

    /** Uzun kenarı en çok 4000 piksel, EXIF yönü uygulanmış fotoğraf. */
    private fun decode(f: File): Bitmap? {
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

    /** Bulanık, karanlık, eğik, taşan fotoğraf: nedeniyle birlikte yeniden çekme önerisi. */
    private fun showWarnings(then: () -> Unit) {
        val m = data.meta ?: return then()
        val list = ArrayList<String>()
        if (m[VisionNative.M_TOUCHES] > 0.5) list.add(getString(R.string.cm_warn_border))
        val blurMm = m[VisionNative.M_BLUR] * data.coinDiameter / (2 * max(1.0, m[VisionNative.M_COIN_A]))
        if (blurMm > 0.9) list.add(getString(R.string.cm_warn_blur))
        if (m[VisionNative.M_TILT] > 10) list.add(getString(R.string.cm_warn_tilt, m[VisionNative.M_TILT].roundToInt()))
        if (m[VisionNative.M_BRIGHTNESS] < 95) list.add(getString(R.string.cm_warn_dark))
        if (m[VisionNative.M_CLIPPED] > 0.4) list.add(getString(R.string.cm_warn_bright))
        if (m[VisionNative.M_COVERAGE] < 0.6) list.add(getString(R.string.cm_warn_coin))
        if (list.isEmpty()) return then()
        MaterialAlertDialogBuilder(this)
            .setTitle(R.string.cm_warn_title)
            .setMessage(list.joinToString("\n\n"))
            .setPositiveButton(R.string.cm_retake) { _, _ -> retake() }
            .setNegativeButton(R.string.cm_continue) { _, _ -> then() }
            .setCancelable(false)
            .show()
    }

    override fun onPick(x: Float, y: Float) {
        if (busy) return
        if (view.mode == MeasureView.Mode.PICK_COIN) {
            val b = photo ?: return
            data.hint = doubleArrayOf(x.toDouble() / b.width, y.toDouble() / b.height, 0.0)
            analyze()
        } else {
            segment(x.toDouble(), y.toDouble())
        }
    }

    private var seedX = -1.0
    private var seedY = -1.0

    private fun segment(x: Double, y: Double) = work(R.string.pc_detecting) {
        val r = rect
        val before = data.shapes
        val ok = r != null && data.segment(r, x, y) && data.compute()
        if (ok) { seedX = x; seedY = y; data.save() }
        return@work {
            if (!ok) toast(R.string.pc_detect_failed, true)
            if (ok || before.isNotEmpty()) view.mode = MeasureView.Mode.EDIT
            view.changed()
            refresh()
            if (ok) view.fit()
            if (ok && !data.thicknessSet) askThickness()
        }
    }

    private fun recompute(then: () -> Unit = {}) = work(R.string.cm_measuring) {
        val ok = data.compute()
        data.save()
        return@work {
            if (!ok) toast(R.string.cm_failed)
            view.changed(); refresh(); then()
        }
    }

    // -- Ölçüler ---------------------------------------------------------------------------

    private fun number(hintText: String, value: Double, suffix: String = "mm"): Pair<TextInputLayout, TextInputEditText> {
        val e = TextInputEditText(this).apply {
            inputType = InputType.TYPE_CLASS_NUMBER or InputType.TYPE_NUMBER_FLAG_DECIMAL
            if (value > 0) setText(String.format(Locale.getDefault(), if (value * 10 == Math.rint(value * 10)) "%.1f" else "%.2f", value))
            setSelectAllOnFocus(true)
        }
        return TextInputLayout(this).apply { hint = hintText; suffixText = suffix; addView(e) } to e
    }

    private fun parse(e: EditText): Double? =
        e.text?.toString()?.trim()?.replace(',', '.')?.toDoubleOrNull()?.takeIf { it > 0 }

    private fun form(vararg views: View) = LinearLayout(this).apply {
        orientation = LinearLayout.VERTICAL
        setPadding(dp(22), dp(8), dp(22), 0)
        views.forEach { addView(it, LinearLayout.LayoutParams(-1, -2).apply { bottomMargin = dp(8) }) }
    }

    private fun note(text: String) = TextView(this).apply { this.text = text; textSize = 13f; setTextColor(getColor(R.color.text_secondary)) }

    private fun askThickness() {
        val (l, e) = number(getString(R.string.pc_thickness), if (data.thicknessSet) data.thickness else 0.0)
        val d = MaterialAlertDialogBuilder(this).setTitle(R.string.cm_thickness_title)
            .setView(form(note(getString(R.string.cm_thickness_note)), l))
            .setPositiveButton(android.R.string.ok, null)
            .setNegativeButton(if (data.thicknessSet) R.string.pc_cancel else R.string.cm_later, null)
            .create()
        d.setOnShowListener {
            d.getButton(android.content.DialogInterface.BUTTON_POSITIVE).setOnClickListener {
                val v = parse(e)
                if (v == null || v > 1000) l.error = getString(R.string.pc_err_param) else {
                    project.thickness = v; data.thicknessSet = true
                    d.dismiss()
                    recompute()
                }
            }
        }
        d.show()
        e.requestFocus()
    }

    private fun caliperTarget() = if (data.calibrated) data.calTarget else if (data.height > data.width) "H" else "W"

    private fun dimensionName(t: String): String = when {
        t == "W" -> getString(R.string.pc_width)
        t == "H" -> getString(R.string.pc_height)
        isArc(t) -> getString(R.string.cm_radius)
        else -> getString(R.string.pc_edge_title)
    }

    private fun isArc(t: String): Boolean {
        val p = t.split(':')
        if (p[0] != "E") return false
        val s = data.shapes.firstOrNull { it.src == p[1].toInt() } ?: return false
        return s.arc(p[2].toInt()) != null
    }

    /** Yalnız bu ölçü değiştirilebilir mi? (yatay / dikey kenar ve toplam ölçüler) */
    private fun canStretch(t: String): Boolean {
        if (t == "W" || t == "H") return !data.shapes[0].circle
        if (isArc(t)) return false
        val p = t.split(':')
        val s = data.shapes.firstOrNull { it.src == p[1].toInt() } ?: return false
        val i = p[2].toInt(); val j = (i + 1) % s.xs.size
        return abs(s.xs[i] - s.xs[j]) < 0.01 || abs(s.ys[i] - s.ys[j]) < 0.01
    }

    override fun onDimension(target: String) {
        if (busy || data.shapes.isEmpty()) return
        val now = data.value(target)
        val active = data.calibrated && data.calTarget == target
        val (l, e) = number(dimensionName(target), if (active) data.calValue else 0.0)
        val whole = RadioButton(this).apply { id = View.generateViewId(); setText(R.string.cm_dim_whole) }
        val only = RadioButton(this).apply { id = View.generateViewId(); setText(R.string.cm_dim_only) }
        val group = RadioGroup(this).apply { addView(whole); addView(only); check(whole.id) }
        if (!canStretch(target)) only.visibility = View.GONE
        val b = MaterialAlertDialogBuilder(this).setTitle(dimensionName(target))
            .setView(form(note(getString(R.string.cm_dim_found, fmt(now))), l, group))
            .setPositiveButton(android.R.string.ok) { _, _ ->
                val v = parse(e) ?: return@setPositiveButton
                if (group.checkedRadioButtonId == only.id) {
                    data.edits[target] = v
                    recompute()
                } else checkCaliper(target, v)
            }
            .setNegativeButton(R.string.pc_cancel, null)
        if (active) b.setNeutralButton(R.string.cm_caliper_remove) { _, _ -> data.calTarget = ""; data.calValue = 0.0; recompute() }
        else if (data.edits.containsKey(target)) b.setNeutralButton(R.string.cm_edit_remove) { _, _ -> data.edits.remove(target); recompute() }
        b.show()
        e.requestFocus()
    }

    /**
     * Kumpas ölçüsü paradan bulunan ölçüden çok farklıysa büyük olasılıkla yanlış para seçilmiştir:
     * aynı ülkede oranı tutan para varsa o önerilir.
     */
    private fun checkCaliper(target: String, v: Double) {
        fun apply() { data.calTarget = target; data.calValue = v; data.edits.clear(); recompute() }
        val base = if (data.calibrated) 0.0 else data.value(target)
        val ratio = if (base > 0) v / base else 1.0
        if (abs(ratio - 1) < 0.05) { apply(); return }
        val other = Coins.coins(data.coinCountry).filter { it.label != data.coinLabel }
            .minByOrNull { abs(it.diameter / data.coinDiameter / ratio - 1) }
            ?.takeIf { abs(it.diameter / data.coinDiameter / ratio - 1) < 0.02 }
        val percent = (abs(ratio - 1) * 100).roundToInt()
        val b = MaterialAlertDialogBuilder(this)
            .setTitle(R.string.cm_mismatch_title)
            .setMessage(getString(R.string.cm_mismatch, percent, data.coinLabel) +
                if (other != null) "\n\n" + getString(R.string.cm_mismatch_other, other.label) else "")
            .setPositiveButton(R.string.cm_mismatch_apply) { _, _ -> apply() }
            .setNegativeButton(R.string.pc_cancel, null)
        if (other != null) b.setNeutralButton(getString(R.string.cm_mismatch_switch, other.label)) { _, _ -> useCoin(Coins.Choice(data.coinCountry, other)) }
        b.show()
    }

    private fun changeCoin() = CoinPicker(this) { useCoin(it) }.show()

    private fun useCoin(c: Coins.Choice) {
        Coins.save(this, c)
        data.setCoin(c)
        analyze()
    }

    private fun askRound() {
        val steps = doubleArrayOf(0.0, 0.1, 0.5, 1.0)
        val names = steps.map { if (it == 0.0) getString(R.string.cm_round_off) else getString(R.string.cm_mm, stepName(it)) }.toTypedArray()
        MaterialAlertDialogBuilder(this).setTitle(R.string.cm_round_title)
            .setSingleChoiceItems(names, steps.indexOfFirst { abs(it - data.roundStep) < 1e-9 }) { d, w ->
                d.dismiss()
                data.roundStep = steps[w]; roundDismissed = true
                recompute()
            }
            .setNegativeButton(R.string.pc_cancel, null).show()
    }

    private fun outlineSettings() {
        fun slider(v: Double) = Slider(this).apply { valueFrom = 0f; valueTo = 1f; value = v.toFloat() }
        val sens = slider(data.sensitivity); val det = slider(data.detail)
        MaterialAlertDialogBuilder(this).setTitle(R.string.cm_chip_outline)
            .setView(form(note(getString(R.string.pc_sensitivity)), sens, note(getString(R.string.cm_detail)), det))
            .setPositiveButton(R.string.cm_apply) { _, _ ->
                val again = abs(sens.value - data.sensitivity) > 0.01
                data.sensitivity = sens.value.toDouble(); data.detail = det.value.toDouble()
                if (again) segment(seedX, seedY) else recompute()
            }
            .setNeutralButton(R.string.cm_pick_part) { _, _ ->
                view.mode = MeasureView.Mode.PICK_PART
                hint.setText(R.string.cm_tap_part)
                tip.visibility = View.GONE
                view.fit()
            }
            .setNegativeButton(R.string.pc_cancel, null).show()
    }

    // -- Delikler ----------------------------------------------------------------------------

    private fun addHole() {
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

    override fun onHole(shape: FitShape) {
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
                MaterialAlertDialogBuilder(this@MeasureActivity).setTitle(R.string.cm_type_thread)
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

    private fun holesTouched(s: FitShape) = data.holes.containsKey(s.src)

    /** İmbus cıvata (ISO 4762) yuvası için yaklaşık çap ve derinlik. */
    private fun boreFor(d: Double): Pair<Double, Double> {
        val t = listOf(3.4 to (6.5 to 3.4), 4.5 to (8.0 to 4.4), 5.5 to (10.0 to 5.4), 6.6 to (11.0 to 6.4), 9.0 to (15.0 to 8.6),
            11.0 to (18.0 to 10.6), 13.5 to (20.0 to 12.6), 17.5 to (26.0 to 16.6), 22.0 to (33.0 to 20.6))
        val n = t.minByOrNull { abs(it.first - d) }!!
        return if (abs(n.first - d) < 0.12 * d) n.second else (Math.rint(d * 1.8) to Math.rint(d))
    }

    private fun pocketDialog(s: FitShape) {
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

    // -- Sonuç ------------------------------------------------------------------------------------

    private fun build(drawing: Boolean) {
        if (busy || data.shapes.isEmpty()) return
        if (!data.thicknessSet) { askThickness(); return }
        val (sketch, features) = data.encode() ?: return
        val out = project.stepFile()
        work(R.string.pc_building) {
            data.save()
            var error: String? = null
            var r = DoubleArray(4)
            try {
                r = PhotoCadNative.buildSolid(PhotoCadNative.MODE_EXTRUDE, sketch, null, null, project.thickness, 0, 0, features, out.absolutePath, project.name)
            } catch (e: IOException) {
                error = e.message ?: "build_failed"
            }
            return@work {
                when {
                    error != null -> MaterialAlertDialogBuilder(this).setTitle(R.string.pc_err_title)
                        .setMessage(if (error == "bad_profile") R.string.cm_err_bad else R.string.pc_err_build)
                        .setPositiveButton(android.R.string.ok, null).show()
                    drawing -> openInViewer(out, true)
                    else -> showResult(out, r)
                }
            }
        }
    }

    private fun showResult(file: File, r: DoubleArray) {
        val sheet = BottomSheetDialog(this)
        val box = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL; setPadding(dp(12), dp(20), dp(12), dp(16)) }
        box.addView(TextView(this).apply {
            setText(R.string.cm_result_title); textSize = 20f; setTypeface(typeface, Typeface.BOLD)
            setTextColor(getColor(R.color.text)); setPadding(dp(12), 0, dp(12), dp(4))
        })
        box.addView(TextView(this).apply {
            text = getString(R.string.cm_result, fmt(r[1]), fmt(r[2]), fmt(r[3]), String.format(Locale.getDefault(), "%,.1f", r[0] / 1000),
                String.format(Locale.getDefault(), "%,.0f", r[0] / 1000 * 7.85), fmt(max(0.1, Math.ceil(data.error * 10) / 10)))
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
        row(R.drawable.ic_dxf, R.string.cm_dxf_title, R.string.cm_row_dxf_note) { makeDxf() }
        row(R.drawable.ic_save, R.string.pc_save, R.string.cm_row_save_note) { formats(file, false) }
        row(R.drawable.ic_share, R.string.pc_share, R.string.cm_row_save_note) { formats(file, true) }
        sheet.setContentView(ScrollView(this).apply { addView(box) })
        sheet.behavior.state = BottomSheetBehavior.STATE_EXPANDED
        sheet.behavior.skipCollapsed = true
        sheet.show()
    }

    private fun makeDxf() {
        if (busy) return
        val (sketch, features) = data.encode() ?: return
        val f = File(project.dir, PhotoCadProject.safeName(project.name) + ".dxf")
        work(R.string.cm_dxf_busy) {
            val ok = VisionNative.writeDxf(sketch, features, f.absolutePath)
            return@work {
                if (!ok) toast(R.string.pc_err_write) else MaterialAlertDialogBuilder(this).setTitle(R.string.cm_dxf_title)
                    .setMessage(R.string.cm_dxf_note)
                    .setPositiveButton(R.string.pc_view_model) { _, _ -> openInViewer(f, false) }
                    .setNeutralButton(R.string.pc_save) { _, _ -> save(f) }
                    .setNegativeButton(R.string.pc_share) { _, _ -> share(f) }
                    .show()
            }
        }
    }

    private fun formats(step: File, share: Boolean) {
        val base = step.absolutePath.substringBeforeLast('.')
        val files = listOf(step, File("$base.igs"), File("$base.brep")).filter { it.exists() && it.length() > 0 }
        val names = files.map { when (it.extension) { "igs" -> "IGES (.igs)"; "brep" -> "BREP (.brep)"; else -> "STEP (.step)" } }
        MaterialAlertDialogBuilder(this).setTitle(if (share) R.string.pc_share else R.string.pc_save_as)
            .setItems(names.toTypedArray()) { _, w -> if (share) share(files[w]) else save(files[w]) }.show()
    }

    private fun save(f: File) { pendingSave = f; saver.launch(f.name) }

    private fun uri(f: File): Uri = FileProvider.getUriForFile(this, "$packageName.files", f)

    private fun share(f: File) {
        startActivity(Intent.createChooser(Intent(Intent.ACTION_SEND).apply {
            type = if (f.extension == "dxf") "application/dxf" else "application/octet-stream"
            putExtra(Intent.EXTRA_STREAM, uri(f))
            addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
        }, getString(R.string.pc_share)))
    }

    private fun openInViewer(f: File, drawing: Boolean) {
        val threads = data.threadHints()
        startActivity(Intent(this, MainActivity::class.java).apply {
            action = Intent.ACTION_VIEW
            data = uri(f)
            putExtra(MainActivity.EXTRA_OPEN_DRAWING, drawing)
            putExtra(MainActivity.EXTRA_THREADS, threads)
            addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
        })
    }

    // -- Proje ---------------------------------------------------------------------------------------

    private fun rename() {
        val e = TextInputEditText(this).apply { setText(project.name); setSingleLine() }
        val l = TextInputLayout(this).apply { hint = getString(R.string.pc_name); addView(e) }
        MaterialAlertDialogBuilder(this).setTitle(R.string.cm_rename).setView(form(l))
            .setPositiveButton(android.R.string.ok) { _, _ ->
                val n = e.text?.toString()?.trim().orEmpty()
                if (n.isNotEmpty()) { project.name = n; try { data.save() } catch (_: Exception) {} }
            }
            .setNegativeButton(R.string.pc_cancel, null).show()
    }

    private fun retake() {
        project.dir.deleteRecursively()
        startActivity(Intent(this, CoinCameraActivity::class.java).addFlags(Intent.FLAG_ACTIVITY_FORWARD_RESULT))
        finish()
    }

    private fun confirmDelete() {
        MaterialAlertDialogBuilder(this).setMessage(R.string.pc_delete_confirm)
            .setPositiveButton(R.string.pc_delete) { _, _ -> project.dir.deleteRecursively(); finish() }
            .setNegativeButton(R.string.pc_cancel, null).show()
    }

    private fun toast(res: Int, long: Boolean = false) =
        Toast.makeText(this, res, if (long) Toast.LENGTH_LONG else Toast.LENGTH_SHORT).show()

    companion object {
        private val VALUE_ID = View.generateViewId()
    }
}
