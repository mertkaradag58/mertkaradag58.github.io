package com.mertkaradag.stepviewer

import android.annotation.SuppressLint
import android.app.Dialog
import android.content.Context
import android.content.res.ColorStateList
import android.graphics.Canvas
import android.graphics.Color
import android.graphics.Matrix
import android.graphics.Paint
import android.graphics.RectF
import android.os.Build
import android.os.Handler
import android.os.Looper
import android.text.InputType
import android.view.GestureDetector
import android.view.Gravity
import android.view.MotionEvent
import android.view.ScaleGestureDetector
import android.view.View
import android.view.ViewGroup
import android.widget.ArrayAdapter
import android.widget.FrameLayout
import android.widget.HorizontalScrollView
import android.widget.LinearLayout
import android.widget.ListView
import android.widget.ProgressBar
import android.widget.ScrollView
import android.widget.TextView
import androidx.appcompat.widget.PopupMenu
import androidx.core.view.ViewCompat
import androidx.core.view.WindowInsetsCompat
import androidx.core.view.updatePadding
import com.google.android.material.button.MaterialButton
import com.google.android.material.dialog.MaterialAlertDialogBuilder
import com.google.android.material.textfield.MaterialAutoCompleteTextView
import com.google.android.material.textfield.TextInputEditText
import com.google.android.material.textfield.TextInputLayout
import java.util.concurrent.Executors

/** Bir teknik resim sayfasının tanımı ve kullanıcının o sayfa için seçtiği ayarlar. */
class DrawingSpec(
    val kind: Int,
    val title: String,
    val row: DrawingBom.Row?,
    var hidden: Boolean,
) {
    var paper = -1
    var orientation = 0
    var section = 1
    var dims = true
    /** Matkap çapından diş çağrısı (Ø6,8 → M8). */
    var threads = true
    /** Küçük pah, radyüs ve kanallar için büyütülmüş ayrıntı görünüşü. */
    var details = true
    /** Referans (A, B, C), konum ve düzlemsellik çerçeveleri. */
    var gdt = false
    /** Ölçü anahtarı -> tolerans metni ("H7", "±0,1"). */
    val tolerances = LinkedHashMap<String, String>()

    companion object {
        const val KIND_PART = 0
        const val KIND_ASSEMBLY = 1
        const val KIND_BOM = 2
    }
}

/** Kâğıt üzerinde vektör çizim: iki parmakla yakınlaştır, kaydır, çift dokunuşla sığdır. */
@SuppressLint("ViewConstructor")
class SheetView(context: Context) : View(context) {
    private var sheet: DrawingSheet? = null
    private var cache: DrawingSheet.Cache? = null
    private val m = Matrix()
    /** Bir ölçüye dokunuldu. */
    var onDimTap: ((DrawingSheet.Dim) -> Unit)? = null
    private val shadow = Paint(Paint.ANTI_ALIAS_FLAG).apply { color = Color.argb(70, 0, 0, 0) }
    private val scaleDetector = ScaleGestureDetector(context, object : ScaleGestureDetector.SimpleOnScaleGestureListener() {
        override fun onScale(d: ScaleGestureDetector): Boolean {
            m.postScale(d.scaleFactor, d.scaleFactor, d.focusX, d.focusY)
            clamp()
            invalidate()
            return true
        }
    })
    private val gestures = GestureDetector(context, object : GestureDetector.SimpleOnGestureListener() {
        override fun onScroll(e1: MotionEvent?, e2: MotionEvent, dx: Float, dy: Float): Boolean {
            m.postTranslate(-dx, -dy)
            clamp()
            invalidate()
            return true
        }

        override fun onSingleTapConfirmed(e: MotionEvent): Boolean {
            val s = sheet ?: return false
            val inv = Matrix()
            if (!m.invert(inv)) return false
            val p = floatArrayOf(e.x, e.y)
            inv.mapPoints(p)
            m.getValues(tmpVals)
            val slack = 14f * resources.displayMetrics.density / tmpVals[Matrix.MSCALE_X]
            s.dimAt(p[0], p[1], slack)?.let { onDimTap?.invoke(it) }
            return true
        }

        override fun onDoubleTap(e: MotionEvent): Boolean {
            fit()
            return true
        }
    })

    init {
        setBackgroundColor(Color.rgb(70, 72, 78))
        // Eski donanım hızlandırmasında büyük kesikli yollar dokuya sığmayıp kaybolabiliyor
        if (Build.VERSION.SDK_INT < 28) setLayerType(LAYER_TYPE_SOFTWARE, null)
    }

    fun setSheet(s: DrawingSheet?, keepView: Boolean = false) {
        val same = keepView && sheet != null && s != null && sheet!!.paperW == s.paperW && sheet!!.paperH == s.paperH
        sheet = s
        cache = s?.let { DrawingSheet.Cache(it) }
        if (!same) fit() else { clamp(); invalidate() }
    }

    fun fit() {
        val s = sheet ?: return invalidate()
        if (width == 0) return
        val pad = 12f * resources.displayMetrics.density
        val k = minOf((width - 2 * pad) / s.paperW, (height - 2 * pad) / s.paperH)
        m.reset()
        m.postScale(k, k)
        m.postTranslate((width - k * s.paperW) / 2f, (height - k * s.paperH) / 2f)
        invalidate()
    }

    private val tmpRect = RectF()
    private val tmpVals = FloatArray(9)

    /** Kâğıt ekrandan kaçmasın: ekrandan küçükse ortala, büyükse kenarları boşluk bırakmasın. */
    private fun clamp() {
        val s = sheet ?: return
        if (width == 0 || height == 0) return
        val pad = 12f * resources.displayMetrics.density
        val fitK = minOf((width - 2 * pad) / s.paperW, (height - 2 * pad) / s.paperH)
        m.getValues(tmpVals)
        val k = tmpVals[Matrix.MSCALE_X]
        if (k < fitK * 0.999f) {
            fit()
            return
        }
        if (k > fitK * 40f) m.postScale(fitK * 40f / k, fitK * 40f / k, width / 2f, height / 2f)
        tmpRect.set(0f, 0f, s.paperW, s.paperH)
        m.mapRect(tmpRect)
        var dx = 0f
        var dy = 0f
        if (tmpRect.width() <= width - 2 * pad) dx = (width - tmpRect.width()) / 2f - tmpRect.left
        else if (tmpRect.left > pad) dx = pad - tmpRect.left
        else if (tmpRect.right < width - pad) dx = width - pad - tmpRect.right
        if (tmpRect.height() <= height - 2 * pad) dy = (height - tmpRect.height()) / 2f - tmpRect.top
        else if (tmpRect.top > pad) dy = pad - tmpRect.top
        else if (tmpRect.bottom < height - pad) dy = height - pad - tmpRect.bottom
        if (dx != 0f || dy != 0f) m.postTranslate(dx, dy)
    }

    override fun onLayout(changed: Boolean, left: Int, top: Int, right: Int, bottom: Int) {
        super.onLayout(changed, left, top, right, bottom)
        if (changed) fit()
    }

    override fun onSizeChanged(w: Int, h: Int, oldw: Int, oldh: Int) {
        super.onSizeChanged(w, h, oldw, oldh)
        fit()
    }

    @SuppressLint("ClickableViewAccessibility")
    override fun onTouchEvent(event: MotionEvent): Boolean {
        scaleDetector.onTouchEvent(event)
        gestures.onTouchEvent(event)
        return true
    }

    override fun onDraw(canvas: Canvas) {
        val s = sheet ?: return
        val c = cache ?: return
        canvas.save()
        canvas.concat(m)
        canvas.drawRect(1.2f, 1.2f, s.paperW + 1.2f, s.paperH + 1.2f, shadow)
        s.draw(canvas, c)
        canvas.restore()
    }
}

/**
 * Çok sayfalı teknik resim görüntüleyici: sayfalar arka planda sırayla hazırlanır; kâğıt, yön,
 * gizli çizgi, kesit ve ölçü ayarları sayfa başına değiştirilebilir. PDF / DXF tüm sayfaları içerir.
 */
class DrawingViewer(
    private val context: Context,
    private val specs: List<DrawingSpec>,
    private val generate: (DrawingSpec, Int, Int) -> DrawingSheet?,
    private val onEditTitleBlock: (done: () -> Unit) -> Unit,
    private val onSavePdf: (List<DrawingSheet>) -> Unit,
    private val onSaveDxf: (List<DrawingSheet>) -> Unit,
    private val onSharePdf: (List<DrawingSheet>) -> Unit,
) {
    private val density = context.resources.displayMetrics.density
    private fun dp(v: Int) = (v * density).toInt()

    private val sheets = arrayOfNulls<DrawingSheet>(specs.size)
    private val failed = BooleanArray(specs.size)
    private val worker = Executors.newSingleThreadExecutor()
    private val main = Handler(Looper.getMainLooper())
    private var generation = 0
    private var current = 0
    private var closed = false
    private var waitingAll: ((List<DrawingSheet>) -> Unit)? = null

    private lateinit var sheetView: SheetView
    private lateinit var titleText: TextView
    private lateinit var infoText: TextView
    private lateinit var busy: View
    private lateinit var busyText: TextView
    private lateinit var prevBtn: MaterialButton
    private lateinit var nextBtn: MaterialButton
    private lateinit var paperBtn: MaterialButton
    private lateinit var orientBtn: MaterialButton
    private lateinit var hiddenBtn: MaterialButton
    private lateinit var sectionBtn: MaterialButton
    private lateinit var dimsBtn: MaterialButton
    private lateinit var moreBtn: MaterialButton
    private var keepView = false

    fun show() {
        val dialog = Dialog(context, android.R.style.Theme_Black_NoTitleBar_Fullscreen)
        val root = LinearLayout(context).apply {
            orientation = LinearLayout.VERTICAL
            setBackgroundColor(Color.rgb(32, 34, 38))
        }
        // Üst çubuk
        val top = LinearLayout(context).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            setPadding(dp(4), dp(4), dp(4), dp(2))
        }
        val close = iconButton(R.drawable.ic_close, R.string.section_close)
        top.addView(close)
        val titles = LinearLayout(context).apply { orientation = LinearLayout.VERTICAL }
        titleText = TextView(context).apply {
            setTextColor(Color.WHITE)
            textSize = 16f
            maxLines = 1
            ellipsize = android.text.TextUtils.TruncateAt.END
        }
        infoText = TextView(context).apply {
            setTextColor(Color.argb(190, 255, 255, 255))
            textSize = 12.5f
            maxLines = 1
        }
        titles.addView(titleText)
        titles.addView(infoText)
        top.addView(titles, LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f).apply { marginStart = dp(4) })
        prevBtn = iconButton(R.drawable.ic_arrow_back, R.string.dw_prev)
        nextBtn = iconButton(R.drawable.ic_chevron_right, R.string.dw_next)
        top.addView(prevBtn)
        top.addView(nextBtn)
        root.addView(top)

        // Ayar düğmeleri
        val chipsScroll = HorizontalScrollView(context).apply { isHorizontalScrollBarEnabled = false }
        val chips = LinearLayout(context).apply {
            orientation = LinearLayout.HORIZONTAL
            setPadding(dp(8), 0, dp(8), dp(4))
        }
        fun chip(click: (View) -> Unit) = MaterialButton(context, null, com.google.android.material.R.attr.materialButtonOutlinedStyle).apply {
            setTextColor(Color.WHITE)
            strokeColor = ColorStateList.valueOf(Color.argb(140, 255, 255, 255))
            isAllCaps = false
            textSize = 13f
            minimumHeight = 0
            minHeight = dp(40)
            setPadding(dp(12), 0, dp(12), 0)
            setOnClickListener { click(it) }
            chips.addView(this, LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, dp(44)).apply { marginEnd = dp(6) })
        }
        paperBtn = chip { v -> pickPaper(v) }
        orientBtn = chip { v -> pickOrientation(v) }
        hiddenBtn = chip { spec().hidden = !spec().hidden; regenerateCurrent() }
        sectionBtn = chip { v -> pickSection(v) }
        dimsBtn = chip { spec().dims = !spec().dims; regenerateCurrent() }
        moreBtn = chip { v -> pickOptions(v) }
        moreBtn.text = context.getString(R.string.dw_options)
        chip { onEditTitleBlock { regenerateAll() } }.apply {
            text = context.getString(R.string.dw_title_block)
            setIconResource(R.drawable.ic_settings)
            iconTint = ColorStateList.valueOf(Color.WHITE)
        }
        chipsScroll.addView(chips)
        root.addView(chipsScroll)

        // Sayfa
        val frame = FrameLayout(context)
        sheetView = SheetView(context)
        sheetView.onDimTap = { d -> if (spec().kind == DrawingSpec.KIND_PART) editTolerance(d) }
        frame.addView(sheetView, FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT))
        val busyBox = LinearLayout(context).apply {
            orientation = LinearLayout.VERTICAL
            gravity = Gravity.CENTER
            setBackgroundColor(Color.argb(120, 0, 0, 0))
            isClickable = true
        }
        busyBox.addView(ProgressBar(context).apply { tag = "p" })
        busyText = TextView(context).apply {
            setTextColor(Color.WHITE)
            textSize = 14f
            gravity = Gravity.CENTER
            setPadding(dp(16), dp(8), dp(16), 0)
        }
        busyBox.addView(busyText)
        busy = busyBox
        frame.addView(busyBox, FrameLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.MATCH_PARENT))
        root.addView(frame, LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, 0, 1f))

        // Alt düğmeler
        val bottom = LinearLayout(context).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER
            setPadding(dp(8), dp(6), dp(8), dp(6))
        }
        fun action(text: Int, icon: Int, click: () -> Unit) = MaterialButton(context).apply {
            setText(text)
            setIconResource(icon)
            setOnClickListener { click() }
            layoutParams = LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f).apply {
                marginStart = dp(4)
                marginEnd = dp(4)
            }
        }
        bottom.addView(action(R.string.drawing_pdf, R.drawable.ic_save) { whenAllReady(onSavePdf) })
        bottom.addView(action(R.string.drawing_dxf, R.drawable.ic_download) { whenAllReady(onSaveDxf) })
        bottom.addView(action(R.string.drawing_share, R.drawable.ic_share) { whenAllReady(onSharePdf) })
        root.addView(bottom)

        prevBtn.setOnClickListener { go(current - 1) }
        nextBtn.setOnClickListener { go(current + 1) }

        ViewCompat.setOnApplyWindowInsetsListener(root) { v, insets ->
            val bars = insets.getInsets(WindowInsetsCompat.Type.systemBars() or WindowInsetsCompat.Type.displayCutout())
            v.updatePadding(top = bars.top, bottom = bars.bottom, left = bars.left, right = bars.right)
            insets
        }
        close.setOnClickListener { dialog.dismiss() }
        dialog.setOnDismissListener {
            closed = true
            worker.shutdownNow()
        }
        dialog.setContentView(root)
        dialog.fullBleed(Color.rgb(32, 34, 38))
        dialog.show()
        refreshUi()
        startGeneration()
    }

    private fun spec() = specs[current]

    private fun go(i: Int) {
        if (i < 0 || i >= specs.size) return
        current = i
        refreshUi()
    }

    private fun refreshUi() {
        val s = spec()
        titleText.text = s.title
        val sheet = sheets[current]
        val page = context.getString(R.string.dw_page, current + 1, specs.size)
        infoText.text = if (sheet != null && s.kind != DrawingSpec.KIND_BOM) "$page · ${sheet.paperName} · ${sheet.scaleText}"
        else if (sheet != null) "$page · ${sheet.paperName}" else page
        prevBtn.isEnabled = current > 0
        nextBtn.isEnabled = current < specs.size - 1
        prevBtn.alpha = if (current > 0) 1f else 0.35f
        nextBtn.alpha = if (current < specs.size - 1) 1f else 0.35f
        val isPart = s.kind == DrawingSpec.KIND_PART
        val isBom = s.kind == DrawingSpec.KIND_BOM
        paperBtn.text = context.getString(R.string.dw_paper_value,
            if (s.paper < 0) context.getString(R.string.dw_auto) else DrawingSheet.PAPERS[s.paper])
        orientBtn.visibility = if (isPart) View.VISIBLE else View.GONE
        orientBtn.text = context.getString(R.string.dw_orient_value, orientationLabel(s.orientation))
        hiddenBtn.text = context.getString(if (s.hidden) R.string.dw_hidden_on else R.string.dw_hidden_off)
        sectionBtn.visibility = if (isPart) View.VISIBLE else View.GONE
        sectionBtn.text = context.getString(R.string.dw_section_value, context.resources.getStringArray(R.array.dw_section_modes)[s.section])
        dimsBtn.visibility = if (isBom) View.GONE else View.VISIBLE
        dimsBtn.text = context.getString(if (s.dims) R.string.dw_dims_on else R.string.dw_dims_off)
        moreBtn.visibility = if (isPart) View.VISIBLE else View.GONE
        hiddenBtn.visibility = if (isPart) View.VISIBLE else View.GONE
        if (sheet != null) {
            busy.visibility = View.GONE
            sheetView.setSheet(sheet, keepView)
            keepView = false
            if (isPart && sheet.dims.isNotEmpty() && !DrawingPrefs.tolHintShown) {
                DrawingPrefs.tolHintShown = true
                android.widget.Toast.makeText(context, R.string.dw_tol_hint, android.widget.Toast.LENGTH_LONG).show()
            }
        } else if (failed[current]) {
            busy.visibility = View.VISIBLE
            busyText.text = context.getString(R.string.drawing_failed)
            busy.findViewWithTag<View>("p")?.visibility = View.GONE
            sheetView.setSheet(null)
        } else {
            busy.visibility = View.VISIBLE
            busy.findViewWithTag<View>("p")?.visibility = View.VISIBLE
            busyText.text = context.getString(R.string.dw_preparing, current + 1, specs.size)
            if (!keepView) sheetView.setSheet(null)
        }
    }

    private fun orientationLabel(o: Int): String =
        context.resources.getStringArray(R.array.dw_orientations).getOrElse(o) { "?" }

    /** Sayfaları sırayla (önce görünen sayfa) arka planda hazırlar. */
    private fun startGeneration() {
        val gen = ++generation
        val order = ArrayList<Int>()
        order += current
        for (i in specs.indices) if (i != current) order += i
        for (i in order) {
            if (sheets[i] != null || failed[i]) continue
            worker.execute {
                if (closed || gen != generation || sheets[i] != null) return@execute
                val r = try {
                    generate(specs[i], i, specs.size)
                } catch (_: Throwable) {
                    null
                }
                main.post {
                    if (closed || gen != generation) return@post
                    if (r != null) sheets[i] = r else failed[i] = true
                    if (i == current) refreshUi()
                    checkWaiting()
                }
            }
        }
    }

    private fun regenerateCurrent() {
        sheets[current] = null
        failed[current] = false
        refreshUi()
        startGeneration()
    }

    private fun regenerateAll() {
        for (i in sheets.indices) {
            sheets[i] = null
            failed[i] = false
        }
        refreshUi()
        startGeneration()
    }

    private fun whenAllReady(action: (List<DrawingSheet>) -> Unit) {
        if (sheets.indices.all { sheets[it] != null || failed[it] }) {
            val ready = sheets.filterNotNull()
            if (ready.isNotEmpty()) action(ready)
            return
        }
        waitingAll = action
        busy.visibility = View.VISIBLE
        val done = sheets.count { it != null }
        busyText.text = context.getString(R.string.dw_preparing_all, done, specs.size)
    }

    private fun checkWaiting() {
        val w = waitingAll ?: return
        if (sheets.indices.all { sheets[it] != null || failed[it] }) {
            waitingAll = null
            refreshUi()
            val ready = sheets.filterNotNull()
            if (ready.isNotEmpty()) w(ready)
        } else {
            busyText.text = context.getString(R.string.dw_preparing_all, sheets.count { it != null }, specs.size)
        }
    }

    private fun pickPaper(anchor: View) {
        val menu = PopupMenu(context, anchor)
        menu.menu.add(0, 0, 0, context.getString(R.string.dw_auto))
        for ((i, p) in DrawingSheet.PAPERS.withIndex()) menu.menu.add(0, i + 1, i + 1, p)
        menu.setOnMenuItemClickListener {
            spec().paper = it.itemId - 1
            regenerateCurrent()
            true
        }
        menu.show()
    }

    private fun pickOrientation(anchor: View) {
        val menu = PopupMenu(context, anchor)
        val names = context.resources.getStringArray(R.array.dw_orientations)
        for ((i, n) in names.withIndex()) menu.menu.add(0, i, i, n)
        menu.setOnMenuItemClickListener {
            spec().orientation = it.itemId
            regenerateCurrent()
            true
        }
        menu.show()
    }

    private fun pickSection(anchor: View) {
        val menu = PopupMenu(context, anchor)
        val names = context.resources.getStringArray(R.array.dw_section_modes)
        // dizi sırası: kapalı, otomatik, açık (yerel kod ile aynı)
        for ((i, n) in names.withIndex()) menu.menu.add(0, i, i, n)
        menu.setOnMenuItemClickListener {
            spec().section = it.itemId
            regenerateCurrent()
            true
        }
        menu.show()
    }

    private fun pickOptions(anchor: View) {
        val s = spec()
        val menu = PopupMenu(context, anchor)
        fun item(id: Int, text: Int, on: Boolean) {
            menu.menu.add(0, id, id, context.getString(text)).apply {
                isCheckable = true
                isChecked = on
            }
        }
        item(0, R.string.dw_opt_threads, s.threads)
        item(1, R.string.dw_opt_details, s.details)
        item(2, R.string.dw_opt_gdt, s.gdt)
        menu.setOnMenuItemClickListener {
            when (it.itemId) {
                0 -> s.threads = !s.threads
                1 -> s.details = !s.details
                else -> s.gdt = !s.gdt
            }
            regenerateCurrent()
            true
        }
        menu.show()
    }

    /** Dokunulan ölçüye alıştırma (H7, g6) ya da ± tolerans ekler. */
    private fun editTolerance(d: DrawingSheet.Dim) {
        val s = spec()
        val old = s.tolerances[d.key] ?: ""
        val sep = java.text.DecimalFormatSymbols.getInstance().decimalSeparator
        val isHole = d.key.startsWith("H")
        val isDia = d.key.startsWith("D") || d.key.startsWith("G")
        val presets = (if (isHole) listOf("H7", "H8", "H11", "F8", "P7") else if (isDia) listOf("h6", "g6", "f7", "k6", "m6", "p6") else emptyList()) +
            listOf("±0.02", "±0.05", "±0.1", "±0.2", "±0.5").map { it.replace('.', sep) }
        val box = LinearLayout(context).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(dp(20), dp(4), dp(20), 0)
        }
        val layout = TextInputLayout(context, null, com.google.android.material.R.attr.textInputOutlinedStyle)
        layout.hint = context.getString(R.string.dw_tol_custom)
        val edit = TextInputEditText(layout.context).apply {
            inputType = InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS
            isSingleLine = true
            setText(old)
        }
        layout.addView(edit, LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT))
        val group = com.google.android.material.chip.ChipGroup(context)
        for (p in presets) {
            group.addView(com.google.android.material.chip.Chip(context).apply {
                text = p
                setOnClickListener { edit.setText(p) }
            })
        }
        box.addView(group)
        box.addView(layout, LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply { topMargin = dp(8) })
        fun apply(v: String) {
            if (v == old) return
            if (v.isBlank()) s.tolerances.remove(d.key) else s.tolerances[d.key] = v
            keepView = true
            regenerateCurrent()
        }
        val shown = if (old.isNotEmpty()) d.text.removeSuffix(" $old") else d.text
        MaterialAlertDialogBuilder(context)
            .setTitle(context.getString(R.string.dw_tol_title, shown.filter { it.code !in 0xE000..0xF8FF }.trim()))
            .setView(ScrollView(context).apply { addView(box) })
            .setPositiveButton(R.string.ok) { _, _ -> apply(edit.text?.toString()?.trim()?.take(16) ?: "") }
            .setNeutralButton(R.string.dw_tol_remove) { _, _ -> apply("") }
            .setNegativeButton(R.string.cancel, null)
            .show()
    }

    private fun iconButton(icon: Int, label: Int): MaterialButton =
        MaterialButton(context, null, com.google.android.material.R.attr.materialIconButtonStyle).apply {
            setIconResource(icon)
            iconTint = ColorStateList.valueOf(Color.WHITE)
            iconSize = dp(24)
            contentDescription = context.getString(label)
            layoutParams = LinearLayout.LayoutParams(dp(48), dp(48))
        }
}

/** Montaj seçimi: ürün ağacı / kesim listesi; bir parça, yalnız montaj ya da tümü. */
object DrawingChooser {
    const val CHOICE_ALL = -1
    const val CHOICE_ASSEMBLY = -2

    fun show(
        context: Context,
        bom: DrawingBom,
        density: Double,
        onChoice: (Int) -> Unit,
        onCsv: () -> Unit,
    ) {
        val d = context.resources.displayMetrics.density
        fun dp(v: Int) = (v * d).toInt()
        val root = LinearLayout(context).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(dp(20), dp(4), dp(20), 0)
        }
        root.addView(TextView(context).apply {
            text = context.getString(R.string.dw_choose_intro, bom.rows.size, bom.totalQty)
            textSize = 14f
            setPadding(0, 0, 0, dp(8))
        })
        val items = ArrayList<String>()
        items += context.getString(R.string.dw_choose_assembly)
        for (r in bom.rows) {
            val m = r.massKg(density)
            val massText = if (m > 0) " · " + DrawingBom.mass(m) + " kg" else ""
            items += "${r.pos}.  ${r.name}  ×${r.qty}\n      ${DrawingBom.stock(r)}$massText"
        }
        val list = ListView(context)
        list.adapter = ArrayAdapter(context, android.R.layout.simple_list_item_1, items)
        root.addView(list, LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, dp(360)))
        val dialog = MaterialAlertDialogBuilder(context)
            .setTitle(R.string.dw_choose_title)
            .setView(root)
            .setPositiveButton(R.string.dw_choose_all) { _, _ -> onChoice(CHOICE_ALL) }
            .setNeutralButton(R.string.dw_cut_list_csv) { _, _ -> onCsv() }
            .setNegativeButton(R.string.cancel, null)
            .create()
        list.setOnItemClickListener { _, _, pos, _ ->
            dialog.dismiss()
            onChoice(if (pos == 0) CHOICE_ASSEMBLY else pos - 1)
        }
        dialog.show()
    }
}

/** Antet bilgileri (firma, çizen, kontrol, onay, malzeme, tolerans, yüzey, izdüşüm, revizyon). */
object TitleBlockDialog {
    fun show(context: Context, onDone: (changed: Boolean) -> Unit) {
        val d = context.resources.displayMetrics.density
        fun dp(v: Int) = (v * d).toInt()
        val root = LinearLayout(context).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(dp(20), dp(4), dp(20), dp(8))
        }
        fun field(hint: Int, value: String, numeric: Boolean = false): TextInputEditText {
            val layout = TextInputLayout(context, null, com.google.android.material.R.attr.textInputOutlinedStyle)
            layout.hint = context.getString(hint)
            val edit = TextInputEditText(layout.context).apply {
                inputType = if (numeric) InputType.TYPE_CLASS_NUMBER or InputType.TYPE_NUMBER_FLAG_DECIMAL
                else InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_FLAG_CAP_SENTENCES
                setText(value)
                isSingleLine = true
            }
            layout.addView(edit, LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT))
            root.addView(layout, LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply {
                topMargin = dp(6)
            })
            return edit
        }
        fun dropdown(hint: Int, items: Array<String>, selected: Int): MaterialAutoCompleteTextView {
            val layout = TextInputLayout(context, null, com.google.android.material.R.attr.textInputOutlinedExposedDropdownMenuStyle)
            layout.hint = context.getString(hint)
            val auto = MaterialAutoCompleteTextView(layout.context).apply { inputType = InputType.TYPE_NULL }
            layout.addView(auto, LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT))
            root.addView(layout, LinearLayout.LayoutParams(ViewGroup.LayoutParams.MATCH_PARENT, ViewGroup.LayoutParams.WRAP_CONTENT).apply {
                topMargin = dp(6)
            })
            auto.setSimpleItems(items)
            auto.setText(items.getOrElse(selected) { items[0] }, false)
            return auto
        }
        val company = field(R.string.dw_f_company, DrawingPrefs.company)
        val drawn = field(R.string.dw_f_drawn, DrawingPrefs.drawn)
        val checked = field(R.string.dw_f_checked, DrawingPrefs.checked)
        val approved = field(R.string.dw_f_approved, DrawingPrefs.approved)
        val materials = context.resources.getStringArray(R.array.material_names)
        var matIndex = DrawingPrefs.materialIndex.coerceIn(0, materials.size - 1)
        val material = dropdown(R.string.dw_f_material, materials, matIndex)
        material.setOnItemClickListener { _, _, pos, _ -> matIndex = pos }
        val code = field(R.string.dw_f_material_code, DrawingPrefs.materialCode)
        val dens = field(R.string.dw_f_density, DrawingPrefs.customDensity, numeric = true)
        val tolItems = context.resources.getStringArray(R.array.dw_tol_classes)
        var tolIndex = "fmcv".indexOf(DrawingPrefs.tolClass).coerceAtLeast(0)
        val tol = dropdown(R.string.dw_f_tol, tolItems, tolIndex)
        tol.setOnItemClickListener { _, _, pos, _ -> tolIndex = pos }
        val surface = field(R.string.dw_f_surface, DrawingPrefs.surface)
        val projItems = context.resources.getStringArray(R.array.dw_projections)
        var projIndex = if (DrawingPrefs.firstAngle) 0 else 1
        val proj = dropdown(R.string.dw_f_projection, projItems, projIndex)
        proj.setOnItemClickListener { _, _, pos, _ -> projIndex = pos }
        val rev = field(R.string.dw_f_rev, DrawingPrefs.revision)
        val prefix = field(R.string.dw_f_prefix, DrawingPrefs.numberPrefix)

        val scroll = ScrollView(context)
        scroll.addView(root)
        MaterialAlertDialogBuilder(context)
            .setTitle(R.string.dw_title_block)
            .setView(scroll)
            .setPositiveButton(R.string.ok) { _, _ ->
                DrawingPrefs.company = company.text?.toString()?.trim() ?: ""
                DrawingPrefs.drawn = drawn.text?.toString()?.trim() ?: ""
                DrawingPrefs.checked = checked.text?.toString()?.trim() ?: ""
                DrawingPrefs.approved = approved.text?.toString()?.trim() ?: ""
                DrawingPrefs.materialIndex = matIndex
                DrawingPrefs.materialCode = code.text?.toString()?.trim() ?: ""
                DrawingPrefs.customDensity = dens.text?.toString()?.trim() ?: ""
                DrawingPrefs.tolClass = "fmcv"[tolIndex.coerceIn(0, 3)].toString()
                DrawingPrefs.surface = surface.text?.toString()?.trim() ?: ""
                DrawingPrefs.firstAngle = projIndex == 0
                DrawingPrefs.revision = rev.text?.toString()?.trim() ?: ""
                DrawingPrefs.numberPrefix = prefix.text?.toString()?.trim() ?: ""
                DrawingPrefs.setupDone = true
                onDone(true)
            }
            .setNegativeButton(R.string.cancel) { _, _ ->
                DrawingPrefs.setupDone = true
                onDone(false)
            }
            .setCancelable(false)
            .show()
    }
}
