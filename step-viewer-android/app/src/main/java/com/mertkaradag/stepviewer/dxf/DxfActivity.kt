package com.mertkaradag.stepviewer.dxf

import android.content.Context
import android.content.Intent
import android.content.res.ColorStateList
import android.graphics.Bitmap
import android.graphics.Color
import android.graphics.drawable.GradientDrawable
import android.net.Uri
import android.os.Bundle
import android.text.TextUtils
import android.util.TypedValue
import android.view.Gravity
import android.view.View
import android.view.ViewGroup
import android.widget.FrameLayout
import android.widget.ImageView
import android.widget.LinearLayout
import android.widget.ProgressBar
import android.widget.TextView
import android.widget.Toast
import androidx.appcompat.app.AppCompatActivity
import androidx.core.content.ContextCompat
import androidx.core.content.FileProvider
import androidx.core.view.ViewCompat
import androidx.core.view.WindowCompat
import androidx.core.view.WindowInsetsCompat
import com.google.android.material.dialog.MaterialAlertDialogBuilder
import com.mertkaradag.stepviewer.R
import com.mertkaradag.stepviewer.Thumbs
import com.mertkaradag.stepviewer.fmt
import java.io.File
import java.util.Locale
import java.util.concurrent.Executors
import kotlin.math.abs

/** DXF görüntüleyici ekranı. Dosya [EXTRA_PATH] (önbellekteki kopya) ile gelir. */
class DxfActivity : AppCompatActivity() {

    companion object {
        const val EXTRA_PATH = "path"
        const val EXTRA_TITLE = "title"
        /** Son açılanlar küçük resmi için kaynak URI (isteğe bağlı). */
        const val EXTRA_THUMB_URI = "thumb_uri"

        fun start(context: Context, file: File, title: String, thumbUri: Uri?) {
            context.startActivity(
                Intent(context, DxfActivity::class.java)
                    .putExtra(EXTRA_PATH, file.absolutePath)
                    .putExtra(EXTRA_TITLE, title)
                    .putExtra(EXTRA_THUMB_URI, thumbUri?.toString()),
            )
        }

        /** Son okunan çizim: ekran döndürülünce yeniden okunmasın. */
        private var cache: Pair<String, DxfDrawing>? = null
    }

    private lateinit var view: DxfView
    private lateinit var progress: View
    private lateinit var info: TextView
    private lateinit var measureBtn: LinearLayout
    private val executor = Executors.newSingleThreadExecutor()
    private var title = ""
    private val prefs by lazy { getSharedPreferences("dxf", MODE_PRIVATE) }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        WindowCompat.setDecorFitsSystemWindows(window, false)
        val path = intent.getStringExtra(EXTRA_PATH)
        title = intent.getStringExtra(EXTRA_TITLE) ?: path?.substringAfterLast('/') ?: ""
        if (path == null) { finish(); return }

        val dp = resources.displayMetrics.density
        val root = FrameLayout(this)
        view = DxfView(this)
        view.dark = prefs.getBoolean("dark", true)
        root.addView(view, FrameLayout.LayoutParams(-1, -1))

        // Üst çubuk
        val top = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            gravity = Gravity.CENTER_VERTICAL
            setBackgroundColor(ContextCompat.getColor(context, R.color.scrim_top))
            setPadding((4 * dp).toInt(), 0, (8 * dp).toInt(), 0)
        }
        top.addView(iconButton(R.drawable.ic_arrow_back, getString(R.string.dxf_back)) { finish() })
        top.addView(TextView(this).apply {
            text = title
            setTextColor(ContextCompat.getColor(context, R.color.text))
            setTextSize(TypedValue.COMPLEX_UNIT_SP, 16f)
            maxLines = 1
            ellipsize = TextUtils.TruncateAt.MIDDLE
        }, LinearLayout.LayoutParams(0, -2, 1f))
        top.addView(iconButton(R.drawable.ic_info, getString(R.string.dxfv_info)) { showInfo() })
        root.addView(top, FrameLayout.LayoutParams(-1, -2, Gravity.TOP))

        // Ölçüm sonucu
        info = TextView(this).apply {
            setTextColor(Color.WHITE)
            setTextSize(TypedValue.COMPLEX_UNIT_SP, 14f)
            background = GradientDrawable().apply {
                cornerRadius = 12 * dp
                setColor(0xE6202328.toInt())
            }
            setPadding((14 * dp).toInt(), (8 * dp).toInt(), (14 * dp).toInt(), (8 * dp).toInt())
            visibility = View.GONE
        }
        root.addView(info, FrameLayout.LayoutParams(-2, -2, Gravity.TOP or Gravity.CENTER_HORIZONTAL))

        // Alt araç çubuğu
        val bar = LinearLayout(this).apply {
            orientation = LinearLayout.HORIZONTAL
            setBackgroundColor(ContextCompat.getColor(context, R.color.surface_solid))
            elevation = 8 * dp
        }
        bar.addView(toolButton(R.drawable.ic_fit, R.string.dxf_fit) { view.fit() })
        bar.addView(toolButton(R.drawable.ic_layers, R.string.dxf_layers) { showLayers() })
        measureBtn = toolButton(R.drawable.ic_ruler, R.string.dxf_measure) { toggleMeasure() }
        bar.addView(measureBtn)
        bar.addView(toolButton(R.drawable.ic_sun, R.string.dxf_background) {
            view.dark = !view.dark
            prefs.edit().putBoolean("dark", view.dark).apply()
        })
        bar.addView(toolButton(R.drawable.ic_share, R.string.dxf_share) { shareImage() })
        root.addView(bar, FrameLayout.LayoutParams(-1, -2, Gravity.BOTTOM))

        // Yükleniyor
        progress = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            gravity = Gravity.CENTER
            addView(ProgressBar(context))
            addView(TextView(context).apply {
                text = getString(R.string.dxf_loading)
                setTextColor(Color.WHITE)
                setPadding(0, (12 * dp).toInt(), 0, 0)
            })
        }
        root.addView(progress, FrameLayout.LayoutParams(-1, -1))
        setContentView(root)

        ViewCompat.setOnApplyWindowInsetsListener(root) { _, ins ->
            val s = ins.getInsets(WindowInsetsCompat.Type.systemBars() or WindowInsetsCompat.Type.displayCutout())
            top.setPadding(s.left + (4 * dp).toInt(), s.top, s.right + (8 * dp).toInt(), 0)
            bar.setPadding(s.left, 0, s.right, s.bottom)
            (info.layoutParams as FrameLayout.LayoutParams).topMargin = s.top + (64 * dp).toInt()
            info.requestLayout()
            ins
        }

        view.onMeasured = { m -> showMeasure(m) }
        load(path)
    }

    private fun load(path: String) {
        val cached = cache
        if (cached != null && cached.first == path) {
            onLoaded(cached.second, firstTime = false)
            return
        }
        executor.execute {
            val result = try {
                Result.success(DxfParser.parse(File(path)))
            } catch (e: OutOfMemoryError) {
                Result.failure(Exception("oom"))
            } catch (e: Exception) {
                Result.failure(e)
            }
            runOnUiThread {
                if (isDestroyed) return@runOnUiThread
                result.onSuccess { d ->
                    cache = path to d
                    onLoaded(d, firstTime = true)
                }.onFailure { e -> fail(e.message) }
            }
        }
    }

    private fun onLoaded(d: DxfDrawing, firstTime: Boolean) {
        progress.visibility = View.GONE
        if (d.isEmpty) {
            fail("dxf_empty")
            return
        }
        view.show(d)
        if (firstTime) {
            if (d.truncated) Toast.makeText(this, R.string.dxf_truncated, Toast.LENGTH_LONG).show()
            else if (d.paperSpace) Toast.makeText(this, R.string.dxf_paper_space, Toast.LENGTH_LONG).show()
            val uri = intent.getStringExtra(EXTRA_THUMB_URI)
            if (uri != null) {
                view.post {
                    if (isDestroyed) return@post
                    val bmp = view.renderFit(512, 826) ?: return@post
                    executor.execute {
                        Thumbs.save(this, uri, bmp)
                        bmp.recycle()
                    }
                }
            }
        }
    }

    private fun fail(code: String?) {
        progress.visibility = View.GONE
        val msg = when (code) {
            "dxf_binary" -> getString(R.string.dxf_err_binary)
            "dxf_empty" -> getString(R.string.dxf_err_empty)
            "oom" -> getString(R.string.dxf_err_memory)
            else -> getString(R.string.dxf_err_read)
        }
        MaterialAlertDialogBuilder(this)
            .setMessage(msg)
            .setPositiveButton(R.string.ok) { _, _ -> finish() }
            .setOnCancelListener { finish() }
            .show()
    }

    override fun onDestroy() {
        executor.shutdownNow()
        if (isFinishing && !isChangingConfigurations) cache = null
        super.onDestroy()
    }

    // ------------------------------------------------------------------ Araçlar

    private fun unitSuffix(): String = when (view.drawing?.insUnits) {
        1 -> " in"
        2 -> " ft"
        4 -> " mm"
        5 -> " cm"
        6 -> " m"
        else -> ""
    }

    private fun unitName(u: Int): String = when (u) {
        1 -> getString(R.string.dxf_unit_in)
        2 -> getString(R.string.dxf_unit_ft)
        4 -> "mm"
        5 -> "cm"
        6 -> "m"
        else -> getString(R.string.dxf_unit_none)
    }

    private fun toggleMeasure() {
        view.measureMode = !view.measureMode
        setActive(measureBtn, view.measureMode)
        if (view.measureMode) {
            info.text = getString(R.string.dxf_measure_hint)
            info.visibility = View.VISIBLE
        } else {
            info.visibility = View.GONE
        }
    }

    private fun showMeasure(m: DxfView.Measure?) {
        if (m == null) {
            info.text = getString(R.string.dxf_measure_second)
            return
        }
        val u = unitSuffix()
        val digits = if (abs(m.dist) >= 1000) 1 else 2
        var ang = m.angleDeg
        if (ang < 0) ang += 360.0
        info.text = getString(
            R.string.dxf_measure_result,
            fmt(m.dist, digits) + u, fmt(abs(m.dx), digits) + u, fmt(abs(m.dy), digits) + u, fmt(ang, 1) + "°",
        )
    }

    private fun showLayers() {
        val d = view.drawing ?: return
        val used = BooleanArray(d.layers.size)
        for (b in d.batches) used[b.layer] = true
        for (f in d.fills) used[f.layer] = true
        for (t in d.texts) used[t.layer] = true
        val idx = d.layers.indices.filter { used[it] }.sortedBy { d.layers[it].name.lowercase(Locale.ROOT) }
        if (idx.isEmpty()) return
        val names = idx.map { d.layers[it].name }.toTypedArray()
        val checked = BooleanArray(idx.size) { view.layerOn[idx[it]] }
        MaterialAlertDialogBuilder(this)
            .setTitle(getString(R.string.dxf_layers_title, idx.size))
            .setMultiChoiceItems(names, checked) { _, which, on ->
                checked[which] = on
                view.setLayerVisible(idx[which], on)
            }
            .setPositiveButton(R.string.ok, null)
            .setNeutralButton(R.string.dxf_layers_all) { _, _ ->
                val anyOff = checked.any { !it }
                for (i in idx) view.setLayerVisible(i, anyOff)
            }
            .show()
    }

    private fun showInfo() {
        val d = view.drawing ?: return
        val u = unitSuffix()
        val sb = StringBuilder()
        sb.append(getString(R.string.dxf_info_version, versionName(d.version))).append('\n')
        sb.append(getString(R.string.dxf_info_units, unitName(d.insUnits))).append('\n')
        sb.append(getString(R.string.dxf_info_size, fmt(d.width.toDouble(), 2) + u, fmt(d.height.toDouble(), 2) + u)).append('\n')
        sb.append(getString(R.string.dxf_info_entities, d.entityCount)).append('\n')
        sb.append(getString(R.string.dxf_info_layers, d.layers.size))
        if (d.paperSpace) sb.append("\n\n").append(getString(R.string.dxf_paper_space))
        if (d.skipped.isNotEmpty()) {
            sb.append("\n\n").append(getString(R.string.dxf_info_skipped, d.skipped.entries.joinToString(", ") { "${it.key} (${it.value})" }))
        }
        MaterialAlertDialogBuilder(this)
            .setTitle(title)
            .setMessage(sb.toString())
            .setPositiveButton(R.string.ok, null)
            .show()
    }

    private fun versionName(v: String): String = when (v) {
        "AC1009" -> "R12"
        "AC1012" -> "R13"
        "AC1014" -> "R14"
        "AC1015" -> "AutoCAD 2000"
        "AC1018" -> "AutoCAD 2004"
        "AC1021" -> "AutoCAD 2007"
        "AC1024" -> "AutoCAD 2010"
        "AC1027" -> "AutoCAD 2013"
        "AC1032" -> "AutoCAD 2018"
        "" -> "?"
        else -> v
    } + if (v.isNotEmpty()) " ($v)" else ""

    private fun shareImage() {
        val bmp = view.snapshot() ?: return
        executor.execute {
            try {
                val dir = File(cacheDir, "shared").apply { mkdirs() }
                dir.listFiles()?.forEach { it.delete() }
                val name = title.substringBeforeLast('.').replace(Regex("[^\\p{L}\\p{N}._-]+"), "_").ifBlank { "cizim" }
                val file = File(dir, "$name.png")
                file.outputStream().use { bmp.compress(Bitmap.CompressFormat.PNG, 100, it) }
                val uri = FileProvider.getUriForFile(this, "$packageName.files", file)
                runOnUiThread {
                    val send = Intent(Intent.ACTION_SEND).apply {
                        type = "image/png"
                        putExtra(Intent.EXTRA_STREAM, uri)
                        putExtra(Intent.EXTRA_TEXT, title)
                        addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
                    }
                    startActivity(Intent.createChooser(send, getString(R.string.share_title)))
                }
            } catch (_: Exception) {
                runOnUiThread { Toast.makeText(this, R.string.export_failed, Toast.LENGTH_LONG).show() }
            }
        }
    }

    // ------------------------------------------------------------------ Düğmeler

    private fun iconButton(icon: Int, desc: String, onClick: () -> Unit): ImageView {
        val dp = resources.displayMetrics.density
        return ImageView(this).apply {
            setImageResource(icon)
            imageTintList = ColorStateList.valueOf(ContextCompat.getColor(context, R.color.text))
            contentDescription = desc
            val p = (12 * dp).toInt()
            setPadding(p, p, p, p)
            layoutParams = LinearLayout.LayoutParams((48 * dp).toInt(), (48 * dp).toInt())
            background = ContextCompat.getDrawable(context, selectableBackground())
            setOnClickListener { onClick() }
        }
    }

    private fun toolButton(icon: Int, label: Int, onClick: () -> Unit): LinearLayout {
        val dp = resources.displayMetrics.density
        return LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            gravity = Gravity.CENTER
            setPadding(0, (8 * dp).toInt(), 0, (8 * dp).toInt())
            layoutParams = LinearLayout.LayoutParams(0, ViewGroup.LayoutParams.WRAP_CONTENT, 1f)
            background = ContextCompat.getDrawable(context, selectableBackground())
            addView(ImageView(context).apply {
                setImageResource(icon)
                imageTintList = ColorStateList.valueOf(ContextCompat.getColor(context, R.color.text))
            }, LinearLayout.LayoutParams((24 * dp).toInt(), (24 * dp).toInt()))
            addView(TextView(context).apply {
                setText(label)
                setTextColor(ContextCompat.getColor(context, R.color.text))
                setTextSize(TypedValue.COMPLEX_UNIT_SP, 11f)
                maxLines = 1
                gravity = Gravity.CENTER
                textAlignment = View.TEXT_ALIGNMENT_CENTER
                setPadding(0, (3 * dp).toInt(), 0, 0)
            }, LinearLayout.LayoutParams(ViewGroup.LayoutParams.WRAP_CONTENT, ViewGroup.LayoutParams.WRAP_CONTENT))
            setOnClickListener { onClick() }
        }
    }

    private fun setActive(button: LinearLayout, on: Boolean) {
        val tint = ContextCompat.getColor(this, if (on) R.color.tool_active_text else R.color.text)
        button.setBackgroundColor(if (on) ContextCompat.getColor(this, R.color.tool_active) else Color.TRANSPARENT)
        if (!on) button.background = ContextCompat.getDrawable(this, selectableBackground())
        (button.getChildAt(0) as ImageView).imageTintList = ColorStateList.valueOf(tint)
        (button.getChildAt(1) as TextView).setTextColor(tint)
    }

    private fun selectableBackground(): Int {
        val tv = TypedValue()
        theme.resolveAttribute(android.R.attr.selectableItemBackground, tv, true)
        return tv.resourceId
    }
}
