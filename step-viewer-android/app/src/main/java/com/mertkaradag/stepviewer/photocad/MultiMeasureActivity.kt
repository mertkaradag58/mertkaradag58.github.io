package com.mertkaradag.stepviewer.photocad

import android.content.Intent
import android.content.res.ColorStateList
import android.graphics.Bitmap
import android.graphics.BitmapFactory
import android.graphics.Typeface
import android.graphics.drawable.GradientDrawable
import android.graphics.drawable.RippleDrawable
import android.os.Bundle
import android.view.Gravity
import android.view.View
import android.widget.FrameLayout
import android.widget.HorizontalScrollView
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.RadioButton
import android.widget.RadioGroup
import android.widget.TextView
import androidx.activity.OnBackPressedCallback
import androidx.activity.result.contract.ActivityResultContracts
import androidx.core.view.ViewCompat
import androidx.core.view.WindowInsetsCompat
import androidx.core.view.updatePadding
import com.google.android.material.appbar.MaterialToolbar
import com.google.android.material.button.MaterialButton
import com.google.android.material.dialog.MaterialAlertDialogBuilder
import com.google.android.material.slider.Slider
import com.mertkaradag.stepviewer.R
import java.io.File
import java.io.IOException
import kotlin.math.abs
import kotlin.math.max
import kotlin.math.roundToInt

/**
 * Birden çok para fotoğrafından katı: kademeli parçada üstten, önden, yandan; döner parçada
 * yandan ve uçtan. Her fotoğraf için önce parçanın nasıl çevrileceği hareketli gösterilir, çekilen
 * fotoğrafta bulunan kenar onaylatılır, sonunda bütün ölçüler birlikte gösterilir.
 */
class MultiMeasureActivity : MeasureBase(), MeasureView.Listener {

    private enum class Step { GUIDE, CONFIRM, RESULT }

    private lateinit var multi: MultiMeasure
    private var step = Step.GUIDE
    /** Çekilen / onaylanan fotoğraf; sonuçta seçili görünüş. */
    private var cur = 0
    private var photo: Bitmap? = null
    private var rect: Bitmap? = null
    private var rectOf = -1
    private var coinTries = 0
    private val seen = HashSet<String>() // kapatılan uyarılar

    private lateinit var toolbar: MaterialToolbar
    private lateinit var strip: LinearLayout
    private lateinit var guide: LinearLayout
    private lateinit var guideArt: TurnGuideView
    private lateinit var guideTitle: TextView
    private lateinit var guideText: TextView
    private lateinit var guideSkip: MaterialButton
    private lateinit var hint: TextView
    private lateinit var confirm: LinearLayout
    private lateinit var confirmTitle: TextView
    private lateinit var confirmYes: MaterialButton
    private lateinit var confirmChips: LinearLayout
    private lateinit var result: LinearLayout
    private lateinit var info: TextView
    private lateinit var infoNote: TextView
    private lateinit var fields: LinearLayout
    private lateinit var chips: LinearLayout
    private lateinit var tip: LinearLayout
    private lateinit var tipText: TextView
    private lateinit var tipButton: MaterialButton
    private var tipKey = ""

    private val camera = registerForActivityResult(ActivityResultContracts.StartActivityForResult()) { r ->
        if (r.resultCode != RESULT_OK || !::multi.isInitialized) return@registerForActivityResult
        val v = cur
        multi.shots[v] = Measurement.load(project, MultiMeasure.dir(project, v))
        multi.approved[v] = false; multi.skipped[v] = false
        multi.forget()
        coinTries = 0; seen.clear()
        dropRect()
        persist()
        open(v)
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        val id = intent.getStringExtra(PhotoCadActivity.EXTRA_PROJECT)
        val p = id?.let { PhotoCadProject.load(File(PhotoCadProject.root(this), it)) }
        if (p == null) { toast(R.string.pc_image_failed); finish(); return }
        project = p
        multi = MultiMeasure.load(p)
        buildUi()
        onBackPressedDispatcher.addCallback(this, object : OnBackPressedCallback(true) {
            override fun handleOnBackPressed() = goBack()
        })
        val at = savedInstanceState?.getInt(KEY_VIEW, -1) ?: -1
        if (at in multi.order && savedInstanceState?.getBoolean(KEY_GUIDE) == true) { cur = at; showGuide(at); return }
        next()
    }

    override fun onSaveInstanceState(outState: Bundle) {
        super.onSaveInstanceState(outState)
        outState.putInt(KEY_VIEW, cur)
        outState.putBoolean(KEY_GUIDE, step == Step.GUIDE)
    }

    override fun persist() { try { multi.save() } catch (_: Exception) {} }

    override fun threadHints(): String = multi.threadHints()

    // -- Adımlar ---------------------------------------------------------------------------

    /** Eksik fotoğraf varsa ona, yoksa sonuca geçer. */
    private fun next() {
        val v = multi.missing()
        if (v >= 0) open(v) else { cur = multi.order.first { !multi.skipped[it] }; showResult() }
    }

    private fun open(v: Int) {
        cur = v
        val s = multi.shots[v]
        if (s == null || !s.photoFile.exists()) showGuide(v) else showConfirm(v)
    }

    /** Atlanmış fotoğraf sonradan çekilmek istendi; vazgeçilirse yine atlanmış sayılır. */
    private var unskipped = -1

    private fun unskip(v: Int) {
        multi.skipped[v] = false
        unskipped = v
        showGuide(v)
    }

    private fun goBack() {
        if (busy) return
        if (step == Step.GUIDE && cur == unskipped && multi.shots[cur] == null) multi.skipped[cur] = true
        unskipped = -1
        val done = multi.missing() < 0
        when {
            step == Step.GUIDE && done -> next() // yeniden çekmekten vazgeçildi
            step == Step.CONFIRM && multi.approved[cur] -> next()
            else -> {
                // Hiç fotoğraf yoksa yarım kalan boş parça listede durmasın
                if (multi.shots.all { it == null }) project.dir.deleteRecursively() else persist()
                finish()
            }
        }
    }

    private fun setStep(s: Step) {
        step = s
        guide.visibility = if (s == Step.GUIDE) View.VISIBLE else View.GONE
        view.visibility = if (s == Step.GUIDE) View.INVISIBLE else View.VISIBLE
        confirm.visibility = View.GONE
        result.visibility = View.GONE
        hint.visibility = View.GONE
        tip.visibility = View.GONE
        view.marks = emptyList()
        view.outlineOnly = s == Step.CONFIRM
        fillStrip()
    }

    private fun showGuide(v: Int) {
        cur = v
        setStep(Step.GUIDE)
        guideArt.turned = multi.turned; guideArt.shot = v
        val t = texts(v)
        guideTitle.setText(t.title); guideText.setText(t.body)
        guideSkip.visibility = if (t.skip == 0) View.GONE else View.VISIBLE
        if (t.skip != 0) guideSkip.setText(t.skip)
    }

    /** Fotoğrafı çözer ve bulunan kenarı onaya sunar. */
    private fun showConfirm(v: Int) {
        cur = v
        val s = multi.shots[v] ?: return showGuide(v)
        data = s
        s.affine = null; s.span = 0.0; s.fixed = emptySet()
        setStep(Step.CONFIRM)
        if (s.raw != null && s.meta != null && s.rectFile.exists()) work(R.string.pc_loading_image) {
            val b = BitmapFactory.decodeFile(s.rectFile.absolutePath)
            val ok = b != null && s.compute()
            return@work { if (ok) { setRect(v, b); found(false) } else analyze() }
        } else analyze()
    }

    private fun analyze() {
        val s = data
        work(R.string.cm_measuring) {
            val p = photo ?: decode(s.photoFile, s)
            photo = p
            if (p == null) return@work { toast(R.string.pc_image_failed); showGuide(cur) }
            s.affine = null; s.span = 0.0
            val (status, r) = solve(s, p)
            val ok = status == VisionNative.OK && s.compute()
            persist()
            return@work {
                when {
                    ok -> { photo = null; setRect(cur, r); found(true) }
                    status == VisionNative.NO_COIN || status == VisionNative.NO_POSE -> {
                        view.data = s; view.bitmap = p; view.mode = MeasureView.Mode.PICK_COIN
                        ask(getString(if (s.hint == null && coinTries == 0) R.string.cm_tap_coin else R.string.cm_tap_coin_failed, s.coinLabel))
                        if (coinTries >= 2) coinHelp()
                        coinTries++
                    }
                    else -> { photo = null; setRect(cur, r); pickPart() }
                }
            }
        }
    }

    private fun setRect(v: Int, b: Bitmap?) {
        rect = b; rectOf = v
        view.data = multi.shots[v]
        view.bitmap = b
    }

    private fun dropRect() { rect = null; rectOf = -1; photo = null; view.bitmap = null }

    /** Kenar bulundu: kullanıcıya sor. */
    private fun found(fresh: Boolean) {
        view.mode = MeasureView.Mode.EDIT
        view.changed(); view.fit()
        hint.visibility = View.GONE
        confirm.visibility = View.VISIBLE
        confirmTitle.setText(R.string.mm_confirm)
        confirmYes.visibility = View.VISIBLE
        fillConfirmChips(true)
        fillStrip()
        if (!fresh) return
        val w = warnings(data)
        if (w.isNotEmpty()) MaterialAlertDialogBuilder(this).setTitle(R.string.cm_warn_title)
            .setMessage(w.joinToString("\n\n"))
            .setPositiveButton(R.string.cm_retake) { _, _ -> showGuide(cur) }
            .setNegativeButton(R.string.mm_look, null).show()
    }

    private fun ask(text: String) {
        hint.text = text; hint.visibility = View.VISIBLE
        confirm.visibility = View.VISIBLE
        confirmTitle.text = text
        confirmYes.visibility = View.GONE
        fillConfirmChips(false)
        fillStrip()
    }

    private fun pickPart() {
        view.mode = MeasureView.Mode.PICK_PART
        view.fit()
        ask(getString(R.string.cm_tap_part))
    }

    private fun fillConfirmChips(all: Boolean) {
        confirmChips.removeAllViews()
        confirmChips.addView(chip(getString(R.string.cm_chip_coin, data.coinLabel)) { changeCoin() })
        if (all) {
            confirmChips.addView(chip(getString(R.string.cm_pick_part)) { pickPart() })
            confirmChips.addView(chip(getString(R.string.cm_chip_outline)) { outlineSettings() })
        }
    }

    private fun coinHelp() {
        MaterialAlertDialogBuilder(this).setMessage(R.string.cm_coin_help)
            .setPositiveButton(R.string.cm_retake) { _, _ -> showGuide(cur) }
            .setNegativeButton(R.string.pc_cancel, null).show()
    }

    override fun onPick(x: Float, y: Float) {
        if (busy) return
        if (view.mode == MeasureView.Mode.PICK_COIN) {
            val b = photo ?: return
            data.hint = doubleArrayOf(x.toDouble() / b.width, y.toDouble() / b.height, 0.0)
            analyze()
        } else segment(x.toDouble(), y.toDouble())
    }

    private var seedX = -1.0
    private var seedY = -1.0

    private fun segment(x: Double, y: Double) {
        val s = data; val r = rect
        work(R.string.pc_detecting) {
            val old = s.raw
            val ok = r != null && s.segment(r, x, y) && s.compute()
            if (ok) { seedX = x; seedY = y; multi.approved[cur] = false; multi.forget(); persist() } else s.raw = old
            return@work {
                if (ok) found(false) else {
                    toast(R.string.pc_detect_failed, true)
                    if (old != null && s.shapes.isNotEmpty()) found(false)
                }
            }
        }
    }

    private fun approve() {
        if (busy || step != Step.CONFIRM) return
        multi.approved[cur] = true
        coinTries = 0; seedX = -1.0; seedY = -1.0
        persist()
        next()
    }

    /** Sonuç: bütün fotoğraflar birlikte çözülür. */
    private fun showResult() {
        val v = cur
        setStep(Step.RESULT)
        work(R.string.mm_fusing) {
            val ok = multi.compute()
            persist()
            val b = if (rectOf == v && rect != null) rect else multi.shots[v]?.rectFile?.let { BitmapFactory.decodeFile(it.absolutePath) }
            return@work { multi.shots[v]?.let { data = it }; setRect(v, b); refresh(ok); view.fit() }
        }
    }

    private fun showTab(v: Int) {
        if (busy || v == cur) return
        cur = v
        fillStrip()
        work(R.string.pc_loading_image) {
            val b = multi.shots[v]?.rectFile?.let { BitmapFactory.decodeFile(it.absolutePath) }
            return@work { multi.shots[v]?.let { data = it }; setRect(v, b); refresh(multi.ok); view.fit() }
        }
    }

    override fun recompute(then: () -> Unit) {
        if (step == Step.CONFIRM) {
            val s = data
            work(R.string.cm_measuring) {
                val ok = s.compute()
                persist()
                return@work { if (ok) found(false) else toast(R.string.cm_failed); then() }
            }
            return
        }
        work(R.string.cm_measuring) {
            val ok = multi.compute()
            persist()
            return@work { refresh(ok); then() }
        }
    }

    // -- Arayüz ----------------------------------------------------------------------------

    private class Texts(val name: Int, val title: Int, val body: Int, val skip: Int, val camera: Int)

    private fun texts(v: Int): Texts = when {
        multi.turned && v == 1 -> Texts(R.string.mm_side, R.string.mm_t1_title, R.string.mm_t1, 0, R.string.mm_t1_camera)
        multi.turned -> Texts(R.string.mm_end, R.string.mm_t0_title, R.string.mm_t0, R.string.mm_t0_skip, R.string.mm_t0_camera)
        v == 0 -> Texts(R.string.mm_top, R.string.mm_v0_title, R.string.mm_v0, 0, R.string.mm_v0_camera)
        v == 1 -> Texts(R.string.mm_front, R.string.mm_v1_title, R.string.mm_v1, 0, R.string.mm_v1_camera)
        else -> Texts(R.string.mm_side, R.string.mm_v2_title, R.string.mm_v2, R.string.mm_v2_skip, R.string.mm_v2_camera)
    }

    private fun buildUi() {
        val root = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL; setBackgroundColor(getColor(R.color.background)) }
        toolbar = MaterialToolbar(this).apply {
            setTitle(if (multi.turned) R.string.pt_turned else R.string.pt_stepped)
            setNavigationIcon(androidx.appcompat.R.drawable.abc_ic_ab_back_material)
            setNavigationOnClickListener { onBackPressedDispatcher.onBackPressed() }
            menu.add(0, 1, 0, R.string.cm_retake)
            menu.add(0, 2, 1, R.string.cm_rename)
            menu.add(0, 3, 2, R.string.pc_menu_help)
            menu.add(0, 4, 3, R.string.pc_menu_delete)
            setOnMenuItemClickListener {
                if (!busy) when (it.itemId) {
                    1 -> retake(multi.order.toList())
                    2 -> rename()
                    3 -> CoinGuide.show(this@MultiMeasureActivity) {}
                    4 -> confirmDelete()
                }
                true
            }
        }
        root.addView(toolbar)
        strip = LinearLayout(this).apply { setPadding(dp(12), 0, dp(12), dp(10)) }
        root.addView(strip)

        val frame = FrameLayout(this)
        view = MeasureView(this).also { it.listener = this; it.contentDescription = getString(R.string.cm_review_title) }
        frame.addView(view, FrameLayout.LayoutParams(-1, -1))
        hint = TextView(this).apply {
            setTextColor(-1); textSize = 14f; gravity = Gravity.CENTER
            setPadding(dp(14), dp(10), dp(14), dp(10)); setBackgroundColor(0xD9121620.toInt())
        }
        frame.addView(hint, FrameLayout.LayoutParams(-1, -2, Gravity.TOP))
        buildTip()
        frame.addView(tip, FrameLayout.LayoutParams(-1, -2, Gravity.BOTTOM).apply { setMargins(dp(10), 0, dp(10), dp(10)) })
        buildGuide()
        frame.addView(guide, FrameLayout.LayoutParams(-1, -1))
        frame.addView(buildProgress(), FrameLayout.LayoutParams(-1, -1))
        root.addView(frame, LinearLayout.LayoutParams(-1, 0, 1f))
        buildConfirm(); root.addView(confirm)
        buildResult(); root.addView(result)

        ViewCompat.setOnApplyWindowInsetsListener(root) { v, insets ->
            val b = insets.getInsets(WindowInsetsCompat.Type.systemBars() or WindowInsetsCompat.Type.displayCutout())
            v.updatePadding(left = b.left, top = b.top, right = b.right, bottom = b.bottom)
            insets
        }
        setContentView(root)
    }

    private fun round(color: Int, radius: Int, stroke: Int = 0) = GradientDrawable().apply {
        cornerRadius = dp(radius).toFloat(); setColor(color); if (stroke != 0) setStroke(dp(2), stroke)
    }

    private fun buildGuide() {
        guideArt = TurnGuideView(this)
        guideTitle = TextView(this).apply { textSize = 22f; setTypeface(typeface, Typeface.BOLD); setTextColor(getColor(R.color.text)) }
        guideText = TextView(this).apply { textSize = 15.5f; setTextColor(getColor(R.color.text_secondary)); setPadding(0, dp(6), 0, dp(14)); minLines = 3 }
        guideSkip = MaterialButton(this, null, com.google.android.material.R.attr.borderlessButtonStyle).apply {
            isAllCaps = false; setOnClickListener { skip() }
        }
        guide = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setBackgroundColor(getColor(R.color.background)); isClickable = true
            addView(FrameLayout(context).apply {
                background = round(getColor(R.color.surface_solid), 20)
                addView(guideArt, FrameLayout.LayoutParams(-1, -1))
            }, LinearLayout.LayoutParams(-1, 0, 1f).apply { setMargins(dp(14), 0, dp(14), 0) })
            addView(LinearLayout(context).apply {
                orientation = LinearLayout.VERTICAL
                setPadding(dp(20), dp(16), dp(20), dp(10))
                addView(guideTitle); addView(guideText)
                addView(MaterialButton(context).apply {
                    setText(R.string.mm_shoot); isAllCaps = false; textSize = 16f
                    setIconResource(R.drawable.ic_camera_alt); iconGravity = MaterialButton.ICON_GRAVITY_TEXT_START
                    setOnClickListener { shoot() }
                }, LinearLayout.LayoutParams(-1, dp(58)))
                addView(guideSkip, LinearLayout.LayoutParams(-1, dp(50)))
            })
        }
    }

    private fun buildConfirm() {
        confirmTitle = TextView(this).apply { textSize = 17f; setTypeface(typeface, Typeface.BOLD); setTextColor(getColor(R.color.text)) }
        confirmChips = LinearLayout(this).apply { setPadding(0, dp(6), 0, dp(6)) }
        confirmYes = MaterialButton(this).apply { setText(R.string.mm_yes); isAllCaps = false; textSize = 15f; setOnClickListener { approve() } }
        confirm = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(dp(16), dp(12), dp(16), dp(10))
            addView(confirmTitle)
            addView(HorizontalScrollView(context).apply { isHorizontalScrollBarEnabled = false; addView(confirmChips) })
            addView(LinearLayout(context).apply {
                addView(MaterialButton(context).apply {
                    setText(R.string.cm_retake); isAllCaps = false; textSize = 15f
                    backgroundTintList = ColorStateList.valueOf(getColor(R.color.accent_container))
                    setTextColor(getColor(R.color.on_accent_container))
                    setOnClickListener { if (!busy) showGuide(cur) }
                }, LinearLayout.LayoutParams(0, dp(54), 1f).apply { marginEnd = dp(8) })
                addView(confirmYes, LinearLayout.LayoutParams(0, dp(54), 1.2f))
            })
            visibility = View.GONE
        }
    }

    private fun buildResult() {
        info = TextView(this).apply { textSize = 18f; setTypeface(typeface, Typeface.BOLD); setTextColor(getColor(R.color.text)) }
        infoNote = TextView(this).apply { textSize = 13f; setTextColor(getColor(R.color.text_secondary)); setPadding(0, dp(2), 0, dp(8)) }
        fields = LinearLayout(this)
        chips = LinearLayout(this).apply { setPadding(0, dp(6), 0, dp(6)) }
        result = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(dp(14), dp(10), dp(14), dp(10))
            addView(info); addView(infoNote); addView(fields)
            addView(HorizontalScrollView(context).apply { isHorizontalScrollBarEnabled = false; addView(chips) })
            addView(LinearLayout(context).apply {
                addView(MaterialButton(context).apply {
                    setText(R.string.cm_make_solid); isAllCaps = false; textSize = 15f
                    setOnClickListener { build(false) }
                }, LinearLayout.LayoutParams(0, dp(54), 1f).apply { marginEnd = dp(8) })
                addView(MaterialButton(context).apply {
                    setText(R.string.cm_make_drawing); isAllCaps = false; textSize = 15f
                    backgroundTintList = ColorStateList.valueOf(getColor(R.color.accent_container))
                    setTextColor(getColor(R.color.on_accent_container))
                    setOnClickListener { build(true) }
                }, LinearLayout.LayoutParams(0, dp(54), 1f))
            })
            visibility = View.GONE
        }
    }

    private fun buildTip() {
        tipText = TextView(this).apply { textSize = 13f; setTextColor(getColor(R.color.on_accent_container)); setPadding(0, dp(6), 0, dp(6)) }
        tipButton = MaterialButton(this, null, com.google.android.material.R.attr.borderlessButtonStyle).apply { isAllCaps = false }
        tip = LinearLayout(this).apply {
            gravity = Gravity.CENTER_VERTICAL
            setPadding(dp(14), dp(4), dp(4), dp(4))
            background = round(getColor(R.color.accent_container), 16)
            elevation = dp(3).toFloat()
            visibility = View.GONE
            addView(tipText, LinearLayout.LayoutParams(0, -2, 1f))
            addView(tipButton)
            addView(ImageView(context).apply {
                setImageResource(R.drawable.ic_close); setPadding(dp(14), dp(14), dp(14), dp(14))
                imageTintList = ColorStateList.valueOf(getColor(R.color.on_accent_container))
                contentDescription = getString(R.string.cm_dismiss)
                setOnClickListener { seen.add(tipKey); showTip() }
            }, LinearLayout.LayoutParams(dp(48), dp(48)))
        }
    }

    /** Üstteki fotoğraf sırası; sonuçta görünüş sekmeleri. */
    private fun fillStrip() {
        strip.removeAllViews()
        multi.order.forEachIndexed { i, v ->
            val s = multi.shots[v]
            val done = s != null && multi.approved[v] && s.raw != null
            val on = v == cur
            val off = multi.skipped[v]
            strip.addView(LinearLayout(this).apply {
                gravity = Gravity.CENTER_VERTICAL
                setPadding(dp(6), dp(6), dp(8), dp(6))
                background = RippleDrawable(ColorStateList.valueOf(0x22000000),
                    round(getColor(if (on) R.color.accent_container else R.color.surface_solid), 14, getColor(if (on) R.color.accent else R.color.outline)), null)
                alpha = if (off) 0.55f else 1f
                isClickable = true; isFocusable = true
                val t = getString(texts(v).name)
                contentDescription = "${i + 1}. $t"
                val b = if (off) null else thumb(v)
                if (b != null) addView(ImageView(context).apply {
                    setImageBitmap(b); scaleType = ImageView.ScaleType.CENTER_CROP
                    background = round(getColor(R.color.surface_variant), 9); clipToOutline = true
                }, LinearLayout.LayoutParams(dp(38), dp(38)))
                else addView(TextView(context).apply {
                    text = if (off) "–" else "${i + 1}"; gravity = Gravity.CENTER; textSize = 16f; setTypeface(typeface, Typeface.BOLD)
                    setTextColor(getColor(if (on) R.color.on_accent_container else R.color.text_secondary))
                    background = round(getColor(R.color.surface_variant), 9)
                }, LinearLayout.LayoutParams(dp(38), dp(38)))
                addView(TextView(context).apply {
                    text = t; textSize = 13f; maxLines = 1
                    setTypeface(typeface, if (on) Typeface.BOLD else Typeface.NORMAL)
                    setTextColor(getColor(if (on) R.color.on_accent_container else R.color.text)); setPadding(dp(8), 0, 0, 0)
                }, LinearLayout.LayoutParams(0, -2, 1f))
                if (done) addView(ImageView(context).apply { setImageResource(R.drawable.ic_check); imageTintList = ColorStateList.valueOf(0xFF2FAE62.toInt()) },
                    LinearLayout.LayoutParams(dp(16), dp(16)))
                setOnClickListener { onSlot(v) }
            }, LinearLayout.LayoutParams(0, -2, 1f).apply { if (i > 0) marginStart = dp(8) })
        }
    }

    private val thumbs = HashMap<Int, Pair<Long, Bitmap?>>()

    private fun thumb(v: Int): Bitmap? {
        val f = multi.shots[v]?.rectFile?.takeIf { it.exists() } ?: return null
        val at = f.lastModified()
        thumbs[v]?.let { if (it.first == at) return it.second }
        val o = BitmapFactory.Options().apply { inJustDecodeBounds = true }
        BitmapFactory.decodeFile(f.absolutePath, o)
        o.inJustDecodeBounds = false; o.inSampleSize = max(1, minOf(o.outWidth, o.outHeight) / dp(38))
        return BitmapFactory.decodeFile(f.absolutePath, o).also { thumbs[v] = at to it }
    }

    private fun onSlot(v: Int) {
        if (busy) return
        when {
            step == Step.RESULT -> if (multi.skipped[v]) unskip(v) else showTab(v)
            v == cur && step == Step.CONFIRM -> {}
            else -> {
                // Sırası gelmemiş fotoğrafa atlanmaz: çevirme anlatımı öncekinin duruşundan başlar
                val i = multi.order.indexOf(v)
                val m = multi.missing()
                if (m < 0 || i <= multi.order.indexOf(m)) { if (multi.skipped[v]) unskip(v) else open(v) }
            }
        }
    }

    // -- Çekim -----------------------------------------------------------------------------

    private fun shoot() {
        if (busy) return
        val i = multi.order.indexOf(cur) + 1
        val label = getString(R.string.mm_step, i, multi.order.size, getString(texts(cur).camera))
        camera.launch(Intent(this, CoinCameraActivity::class.java)
            .putExtra(PhotoCadActivity.EXTRA_PROJECT, project.id)
            .putExtra(CoinCameraActivity.EXTRA_SLOT, cur)
            .putExtra(CoinCameraActivity.EXTRA_STEP, label))
    }

    private fun skip() {
        if (busy) return
        multi.skipped[cur] = true
        multi.forget(); persist()
        next()
    }

    /** Hangi fotoğraf yeniden çekilecek? */
    private fun retake(views: List<Int>) {
        if (step != Step.RESULT) { showGuide(cur); return }
        if (views.size == 1) { showGuide(views[0]); return }
        MaterialAlertDialogBuilder(this).setTitle(R.string.mm_which)
            .setItems(views.map { getString(texts(it).name) }.toTypedArray()) { _, w -> if (multi.skipped[views[w]]) unskip(views[w]) else showGuide(views[w]) }
            .setNegativeButton(R.string.pc_cancel, null).show()
    }

    private fun changeCoin() = CoinPicker(this) { useCoin(it) }.show()

    /** Para değişince bütün fotoğraflar yeni çapla baştan çözülür ve yeniden onaylatılır. */
    private fun useCoin(c: Coins.Choice) {
        Coins.save(this, c)
        val old = data.coinLabel
        for (v in 0..2) multi.shots[v]?.let { s ->
            if (v == cur || s.coinLabel == old) { s.setCoin(c); s.raw = null; multi.approved[v] = false }
        }
        multi.forget(); seen.clear()
        persist()
        if (step == Step.CONFIRM) showConfirm(cur) else next()
    }

    private fun outlineSettings() {
        fun slider(v: Double) = Slider(this).apply { valueFrom = 0f; valueTo = 1f; value = v.toFloat() }
        val sens = slider(data.sensitivity); val det = slider(data.detail)
        MaterialAlertDialogBuilder(this).setTitle(R.string.cm_chip_outline)
            .setView(form(note(getString(R.string.pc_sensitivity)), sens, note(getString(R.string.cm_detail)), det))
            .setPositiveButton(R.string.cm_apply) { _, _ ->
                val again = abs(sens.value - data.sensitivity) > 0.01
                data.sensitivity = sens.value.toDouble(); data.detail = det.value.toDouble()
                if (again && step == Step.CONFIRM) segment(seedX, seedY)
                else if (again) {
                    multi.approved[cur] = false; data.raw = null
                    multi.forget()
                    showConfirm(cur)
                } else recompute()
            }
            .setNegativeButton(R.string.pc_cancel, null).show()
    }

    // -- Sonuç -----------------------------------------------------------------------------

    private fun axisName(a: Int) = getString(when {
        multi.turned -> if (a == 0) R.string.mm_length else R.string.mm_max_diameter
        a == 0 -> R.string.mm_x
        a == 1 -> R.string.mm_y
        else -> R.string.mm_z
    })

    private fun refresh(ok: Boolean) {
        result.visibility = View.VISIBLE
        view.mode = MeasureView.Mode.EDIT
        view.outlineOnly = !ok
        fields.removeAllViews(); chips.removeAllViews()
        view.changed()
        fillStrip()
        if (!ok) {
            info.setText(R.string.mm_failed_title); infoNote.setText(R.string.mm_failed)
            hint.visibility = View.GONE
            chips.addView(chip(getString(R.string.cm_retake)) { retake(multi.order.toList()) })
            showTip()
            return
        }
        val z = multi.size
        info.text = if (multi.turned) getString(R.string.mm_size_turned, fmt(z[1]), fmt(z[0])) else getString(R.string.cm_size_line, fmt(z[0]), fmt(z[1]), fmt(z[2]))
        val n = multi.order.count { !multi.skipped[it] }
        infoNote.text = when {
            multi.calibrated -> getString(R.string.cm_error_caliper, fmt(errorOf(multi.worstError)))
            n > 1 -> getString(R.string.mm_error, fmt(errorOf(multi.worstError)), n)
            else -> getString(R.string.cm_error_coin, fmt(errorOf(multi.worstError)), data.coinLabel)
        }
        val axes = if (multi.turned) listOf(0, 1) else listOf(0, 1, 2)
        for (a in axes) fields.addView(field(R.string.cm_mm) { axisDialog(a) }.also { f ->
            (f as LinearLayout).let { l -> (l.getChildAt(0) as TextView).text = axisName(a) }
            f.findViewById<TextView>(VALUE_ID).apply {
                text = getString(R.string.cm_mm, fmt(z[a]))
                if (multi.caliper[a] > 0) setTextColor(0xFF2FAE62.toInt()) else if (multi.mismatch[a]) setTextColor(0xFFC62828.toInt())
            }
        }, LinearLayout.LayoutParams(0, -2, 1f).apply { if (a != axes.last()) marginEnd = dp(8) })
        chips.addView(chip(getString(R.string.cm_chip_round, if (multi.roundStep > 0) getString(R.string.cm_mm, stepName(multi.roundStep)) else getString(R.string.cm_off)), multi.roundStep > 0) { askRound() })
        chips.addView(chip(getString(R.string.cm_chip_tidy), multi.tidy) { multi.tidy = !multi.tidy; recompute() })
        chips.addView(chip(getString(R.string.pc_add_hole)) { addHole() })
        if (multi.blocks.isNotEmpty()) chips.addView(chip(getString(R.string.mm_blocks, multi.blocks.size)) { listBlocks() })
        if (multi.edits.isNotEmpty()) chips.addView(chip(getString(R.string.mm_undo_edits)) { multi.edits.clear(); recompute() })
        chips.addView(chip(getString(R.string.cm_chip_outline)) { outlineSettings() })
        chips.addView(chip(getString(R.string.cm_chip_coin, data.coinLabel)) { changeCoin() })
        chips.addView(chip(getString(R.string.cm_retake)) { retake(multi.order.toList()) })
        hint.setText(R.string.mm_hint); hint.visibility = View.VISIBLE
        view.marks = multi.blocks.filter { it.ask && it.view == cur }.map { multi.rectOf(it) }
        showTip()
    }

    private class Issue(val key: String, val text: String, val button: Int, val run: () -> Unit)

    /** Önem sırasıyla uyarılar ve sorular. */
    private fun issues(): List<Issue> {
        val l = ArrayList<Issue>()
        if (!multi.ok) return l
        for (a in 0..(if (multi.turned) 1 else 2)) if (multi.mismatch[a]) {
            val v = multi.viewsOf(a)
            if (v.size < 2) continue
            l.add(Issue("m$a", getString(R.string.mm_mismatch, axisName(a), getString(texts(v[0]).name), getString(texts(v[1]).name), fmt(abs(multi.diff[a]))),
                R.string.cm_retake) { retake(v) })
        }
        val blind = multi.order.filter { !multi.skipped[it] && multi.shots[it]?.let { s -> s.up == null } == true }
        if (blind.isNotEmpty()) l.add(Issue("blind", getString(R.string.mm_no_tilt), R.string.cm_retake) { retake(blind) })
        val big = multi.size.maxOrNull() ?: 0.0
        if (l.isEmpty() && (multi.fit > 0.6 + 0.006 * big || multi.inconsistency > 0.5))
            l.add(Issue("fit", getString(R.string.mm_loose), R.string.cm_retake) { retake(multi.order.filter { !multi.skipped[it] }) })
        val asks = multi.blocks.filter { it.ask }
        if (asks.isNotEmpty()) l.add(Issue("ask", getString(R.string.mm_block_tip), R.string.cm_choose) { askBlock(asks[0]) {} })
        if (multi.turned && abs(multi.tilt) > 12) l.add(Issue("tilt", getString(R.string.mm_tilt, abs(multi.tilt).roundToInt()), R.string.cm_retake) { retake(listOf(1)) })
        if (multi.notRound) l.add(Issue("round", getString(R.string.mm_not_round), R.string.cm_retake) { retake(listOf(0)) })
        return l
    }

    private fun showTip() {
        val i = issues().firstOrNull { it.key !in seen }
        tip.visibility = if (i == null) View.GONE else View.VISIBLE
        if (i == null) return
        tipKey = i.key
        tipText.text = i.text
        tipButton.setText(i.button)
        tipButton.setOnClickListener { if (!busy) i.run() }
    }

    // -- Çıkıntılar -------------------------------------------------------------------------

    private fun blockName(b: MultiMeasure.Block): String {
        val r = multi.rectOf(b)
        return getString(R.string.mm_block_name, fmt(r[2] - r[0]), fmt(r[3] - r[1]), getString(texts(b.view).name))
    }

    private fun stateNames() = arrayOf(getString(R.string.mm_square), getString(R.string.mm_round), getString(R.string.mm_none))

    /** Şekli fotoğraflardan kesinleşmeyen çıkıntı kullanıcıya sorulur. */
    private fun askBlock(b: MultiMeasure.Block, then: () -> Unit) {
        fun dialog() {
            view.marks = listOf(multi.rectOf(b))
            MaterialAlertDialogBuilder(this).setTitle(R.string.mm_block_title)
                .setItems(stateNames()) { _, w -> multi.choose(b, w); recompute(then) }
                .setNegativeButton(R.string.pc_cancel, null).show()
        }
        if (b.view == cur || multi.shots[b.view]?.affine == null) dialog() else {
            showTab(b.view)
            view.post(object : Runnable { override fun run() { if (isDestroyed) return; if (busy) view.postDelayed(this, 60) else dialog() } })
        }
    }

    private fun listBlocks() {
        val names = stateNames()
        MaterialAlertDialogBuilder(this).setTitle(R.string.mm_blocks_title)
            .setItems(multi.blocks.map { blockName(it) + "\n" + if (it.ask) "?" else names[it.state.coerceIn(0, 2)] }.toTypedArray()) { _, w -> askBlock(multi.blocks[w]) {} }
            .setNegativeButton(R.string.pc_cancel, null).show()
    }

    // -- Ölçüler ----------------------------------------------------------------------------

    private fun axisDialog(a: Int) {
        if (busy || !multi.ok) return
        val on = multi.caliper[a] > 0
        val (l, e) = number(axisName(a), if (on) multi.caliper[a] else 0.0)
        val whole = RadioButton(this).apply { id = View.generateViewId(); setText(R.string.cm_dim_whole) }
        val only = RadioButton(this).apply { id = View.generateViewId(); setText(R.string.cm_dim_only) }
        val group = RadioGroup(this).apply { addView(whole); addView(only); check(whole.id) }
        val d = MaterialAlertDialogBuilder(this).setTitle(axisName(a))
            .setView(form(note(getString(R.string.cm_dim_found, fmt(multi.size[a]))), l, group))
            .setPositiveButton(android.R.string.ok) { _, _ ->
                val v = parse(e) ?: return@setPositiveButton
                if (group.checkedRadioButtonId == only.id) { multi.setEdit(a, 0.0, multi.size[a], v); recompute() } else checkCaliper(a, v)
            }
            .setNegativeButton(R.string.pc_cancel, null)
        if (on) d.setNeutralButton(R.string.cm_caliper_remove) { _, _ -> multi.caliper[a] = 0.0; multi.edits.clear(); recompute() }
        d.show()
        e.requestFocus()
    }

    /** Kumpas ölçüsü paradan bulunandan çok farklıysa büyük olasılıkla yanlış para seçilmiştir. */
    private fun checkCaliper(a: Int, v: Double) {
        fun apply() { multi.caliper[a] = v; multi.edits.clear(); recompute() }
        val ratio = if (multi.size[a] > 0) v / multi.size[a] else 1.0
        if (multi.calibrated || abs(ratio - 1) < 0.05) { apply(); return }
        val other = Coins.coins(data.coinCountry).filter { it.label != data.coinLabel }
            .minByOrNull { abs(it.diameter / data.coinDiameter / ratio - 1) }
            ?.takeIf { abs(it.diameter / data.coinDiameter / ratio - 1) < 0.02 }
        val b = MaterialAlertDialogBuilder(this).setTitle(R.string.cm_mismatch_title)
            .setMessage(getString(R.string.cm_mismatch, (abs(ratio - 1) * 100).roundToInt(), data.coinLabel) +
                if (other != null) "\n\n" + getString(R.string.cm_mismatch_other, other.label) else "")
            .setPositiveButton(R.string.cm_mismatch_apply) { _, _ -> apply() }
            .setNegativeButton(R.string.pc_cancel, null)
        if (other != null) b.setNeutralButton(getString(R.string.cm_mismatch_switch, other.label)) { _, _ -> useCoin(Coins.Choice(data.coinCountry, other)) }
        b.show()
    }

    override fun onDimension(target: String) {
        if (busy || step != Step.RESULT || !multi.ok) return
        when (target) {
            "W" -> { axisDialog(multi.axis(cur, 0)); return }
            "H" -> { axisDialog(multi.axis(cur, 1)); return }
        }
        val s = multi.span(cur, target)
        val dia = multi.diameterAt(target)
        if (s == null) { toast(R.string.mm_edge_fixed, true); return }
        val (l, e) = number(getString(R.string.pc_edge_length), 0.0)
        val (dl, de) = number(getString(R.string.pc_diameter), 0.0)
        val text = if (dia > 0) getString(R.string.mm_found_turned, fmt(dia), fmt(s[2] - s[1])) else getString(R.string.cm_dim_found, fmt(s[2] - s[1]))
        MaterialAlertDialogBuilder(this).setTitle(if (dia > 0) R.string.mm_step_title else R.string.pc_edge_title)
            .setView(if (dia > 0) form(note(text), dl, l) else form(note(text), l))
            .setPositiveButton(android.R.string.ok) { _, _ ->
                val v = parse(e); val q = if (dia > 0) parse(de) else null
                if (q != null) multi.setEdit(1, 0.0, dia, q)
                if (v != null) multi.setEdit(s[0].toInt(), s[1], s[2], v)
                if (v != null || q != null) recompute()
            }
            .setNegativeButton(R.string.pc_cancel, null).show()
        (if (dia > 0) de else e).requestFocus()
    }

    override fun onHole(shape: FitShape) { if (step == Step.RESULT) editHole(shape) }

    private fun askRound() {
        val steps = doubleArrayOf(0.0, 0.1, 0.5, 1.0)
        val names = steps.map { if (it == 0.0) getString(R.string.cm_round_off) else getString(R.string.cm_mm, stepName(it)) }.toTypedArray()
        MaterialAlertDialogBuilder(this).setTitle(R.string.cm_round_title)
            .setSingleChoiceItems(names, steps.indexOfFirst { abs(it - multi.roundStep) < 1e-9 }) { d, w ->
                d.dismiss()
                multi.roundStep = steps[w]; multi.edits.clear()
                recompute()
            }
            .setNegativeButton(R.string.pc_cancel, null).show()
    }

    // -- Katı --------------------------------------------------------------------------------

    private fun build(drawing: Boolean) {
        if (busy) return
        if (!multi.ok) { retake(multi.order.toList()); return }
        // Şekli belirsiz çıkıntı varken katı üretilmez: önce sorulur
        multi.blocks.firstOrNull { it.ask }?.let { askBlock(it) { build(drawing) }; return }
        if (multi.mismatch.any { it } && "go" !in seen) {
            MaterialAlertDialogBuilder(this).setTitle(R.string.cm_mismatch_title).setMessage(R.string.mm_mismatch_build)
                .setPositiveButton(R.string.cm_retake) { _, _ -> retake(multi.order.filter { !multi.skipped[it] }) }
                .setNegativeButton(R.string.mm_build_anyway) { _, _ -> seen.add("go"); build(drawing) }
                .show()
            return
        }
        val out = project.stepFile()
        work(R.string.pc_building) {
            persist()
            var error: String? = null
            var r = DoubleArray(4)
            try { r = multi.build(out) } catch (e: IOException) { error = e.message ?: "build_failed" }
            return@work {
                when {
                    error != null -> MaterialAlertDialogBuilder(this).setTitle(R.string.pc_err_title)
                        .setMessage(when (error) { "bad_profile" -> R.string.cm_err_bad; "empty_result" -> R.string.mm_failed; else -> R.string.pc_err_build })
                        .setPositiveButton(android.R.string.ok, null).show()
                    drawing -> openInViewer(out, true)
                    else -> showResult(out, r, multi.worstError, null)
                }
            }
        }
    }

    companion object {
        private const val KEY_VIEW = "view"
        private const val KEY_GUIDE = "guide"
    }
}
