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
class MeasureActivity : MeasureBase(), MeasureView.Listener {

    private var photo: Bitmap? = null
    private var rect: Bitmap? = null
    private var coinTries = 0
    private var roundDismissed = false
    private var ringDismissed = false

    private lateinit var toolbar: MaterialToolbar
    private lateinit var hint: TextView
    private lateinit var info: TextView
    private lateinit var infoNote: TextView
    private lateinit var tip: LinearLayout
    private lateinit var tipText: TextView
    private lateinit var tipButton: MaterialButton
    private lateinit var thicknessValue: TextView
    private lateinit var caliperValue: TextView
    private lateinit var chips: LinearLayout
    private lateinit var panel: View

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
        frame.addView(buildProgress(), FrameLayout.LayoutParams(-1, -1))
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

    private fun refresh() {
        val ok = data.shapes.isNotEmpty()
        panel.visibility = if (ok) View.VISIBLE else View.GONE
        if (!ok) { tip.visibility = View.GONE; return }
        info.text = getString(R.string.cm_size_line, fmt(data.width), fmt(data.height), fmt(data.thickness))
        val err = errorOf(data.error)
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
        val p = photo ?: decode(data.photoFile, data)
        photo = p
        if (p == null) return@work { toast(R.string.pc_image_failed); finish() }
        val (status, r) = solve(data, p)
        val ok = status == VisionNative.OK && data.compute()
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

    /** Bulanık, karanlık, eğik, taşan fotoğraf: nedeniyle birlikte yeniden çekme önerisi. */
    private fun showWarnings(then: () -> Unit) {
        val list = warnings(data)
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

    override fun recompute(then: () -> Unit) = work(R.string.cm_measuring) {
        val ok = data.compute()
        data.save()
        return@work {
            if (!ok) toast(R.string.cm_failed)
            view.changed(); refresh(); then()
        }
    }

    // -- Ölçüler ---------------------------------------------------------------------------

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

    override fun onHole(shape: FitShape) = editHole(shape)

    // -- Delikler ----------------------------------------------------------------------------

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
                    else -> showResult(out, r, data.error) { makeDxf() }
                }
            }
        }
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

    // -- Proje ---------------------------------------------------------------------------------------

    private fun retake() {
        project.dir.deleteRecursively()
        startActivity(Intent(this, CoinCameraActivity::class.java).addFlags(Intent.FLAG_ACTIVITY_FORWARD_RESULT))
        finish()
    }
}
