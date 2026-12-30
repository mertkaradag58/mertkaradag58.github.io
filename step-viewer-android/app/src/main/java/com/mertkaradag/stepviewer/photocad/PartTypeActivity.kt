package com.mertkaradag.stepviewer.photocad

import android.content.Intent
import android.content.res.ColorStateList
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
import android.widget.ScrollView
import android.widget.TextView
import androidx.appcompat.app.AppCompatActivity
import androidx.core.view.ViewCompat
import androidx.core.view.WindowCompat
import androidx.core.view.WindowInsetsCompat
import androidx.core.view.updatePadding
import com.google.android.material.bottomsheet.BottomSheetBehavior
import com.google.android.material.bottomsheet.BottomSheetDialog
import com.google.android.material.button.MaterialButton
import com.google.android.material.dialog.MaterialAlertDialogBuilder
import com.mertkaradag.stepviewer.R
import java.io.File
import java.text.DateFormat
import java.util.Date
import java.util.concurrent.Executors
import kotlin.math.max
import kotlin.math.roundToInt

/**
 * "Ne tür bir parça?": fotoğraftan ya da teknik resimden katıya her girişte sorulur; parçaya göre
 * çekim yolu değişir. Kayıtlı parçalar ve elle yöntemler de buradadır.
 */
class PartTypeActivity : AppCompatActivity() {

    private val executor = Executors.newSingleThreadExecutor()
    private lateinit var saved: LinearLayout
    private var opening = false

    private fun dp(v: Int) = (v * resources.displayMetrics.density).roundToInt()

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        buildUi()
    }

    override fun onResume() {
        super.onResume()
        opening = false
        fillSaved()
    }

    override fun onDestroy() {
        executor.shutdownNow()
        super.onDestroy()
    }

    private fun buildUi() {
        val root = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL; setBackgroundColor(getColor(R.color.background)) }
        val header = LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            background = GradientDrawable(GradientDrawable.Orientation.TL_BR, intArrayOf(0xFF27324A.toInt(), 0xFF12161F.toInt()))
            setPadding(dp(8), dp(4), dp(20), dp(18))
        }
        header.addView(ImageView(this).apply {
            setImageResource(R.drawable.ic_arrow_back); imageTintList = ColorStateList.valueOf(-1)
            setPadding(dp(12), dp(12), dp(12), dp(12))
            contentDescription = getString(R.string.pt_back)
            background = RippleDrawable(ColorStateList.valueOf(0x33FFFFFF), null, GradientDrawable().apply { shape = GradientDrawable.OVAL; setColor(-1) })
            setOnClickListener { finish() }
        }, LinearLayout.LayoutParams(dp(48), dp(48)))
        header.addView(TextView(this).apply {
            setText(R.string.pt_title); textSize = 26f; setTypeface(typeface, Typeface.BOLD); setTextColor(-1); setPadding(dp(12), dp(2), 0, 0)
        })
        header.addView(TextView(this).apply {
            setText(R.string.pt_subtitle); textSize = 14.5f; setTextColor(0xFFC9D1DE.toInt()); setPadding(dp(12), dp(4), 0, 0)
        })
        root.addView(header)

        val list = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL; setPadding(dp(16), dp(16), dp(16), dp(24)) }
        list.addView(card(PartArtView.FLAT, R.string.pt_flat, R.string.pt_flat_note, R.string.pt_photos_1) { open(Intent(this, CoinCameraActivity::class.java)) })
        list.addView(card(PartArtView.STEPPED, R.string.pt_stepped, R.string.pt_stepped_note, R.string.pt_photos_3) { multi(PhotoCadNative.MODE_THREE) })
        list.addView(card(PartArtView.TURNED, R.string.pt_turned, R.string.pt_turned_note, R.string.pt_photos_2) { multi(PhotoCadNative.MODE_TURNED) })
        list.addView(card(PartArtView.DRAWING, R.string.pt_drawing, R.string.pt_drawing_note, R.string.pt_pdf) {
            open(Intent(this, PhotoCadActivity::class.java).putExtra(PhotoCadActivity.EXTRA_START, PhotoCadActivity.START_DRAWING))
        })
        list.addView(card(PartArtView.CASTING, R.string.pt_casting, R.string.pt_casting_note, R.string.pt_rough) { castingInfo() })

        saved = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL; visibility = View.GONE }
        list.addView(saved)
        list.addView(MaterialButton(this, null, com.google.android.material.R.attr.borderlessButtonStyle).apply {
            setText(R.string.pt_manual); isAllCaps = false
            setOnClickListener { manualMethods() }
        }, LinearLayout.LayoutParams(-1, dp(52)).apply { topMargin = dp(4) })
        root.addView(ScrollView(this).apply { isFillViewport = true; addView(list) }, LinearLayout.LayoutParams(-1, 0, 1f))

        ViewCompat.setOnApplyWindowInsetsListener(root) { _, insets ->
            val b = insets.getInsets(WindowInsetsCompat.Type.systemBars() or WindowInsetsCompat.Type.displayCutout())
            header.updatePadding(top = b.top + dp(4), left = b.left + dp(8), right = b.right + dp(20))
            list.updatePadding(bottom = b.bottom + dp(24), left = b.left + dp(16), right = b.right + dp(16))
            insets
        }
        WindowCompat.setDecorFitsSystemWindows(window, false)
        setContentView(root)
        WindowCompat.getInsetsController(window, root).isAppearanceLightStatusBars = false
    }

    private fun card(kind: Int, title: Int, note: Int, badge: Int, onClick: () -> Unit): View {
        val shape = GradientDrawable().apply { cornerRadius = dp(20).toFloat(); setColor(getColor(R.color.surface_solid)); setStroke(dp(1), getColor(R.color.outline)) }
        return LinearLayout(this).apply {
            gravity = Gravity.CENTER_VERTICAL
            background = RippleDrawable(ColorStateList.valueOf(0x22E8650E), shape, null)
            elevation = dp(2).toFloat()
            setPadding(dp(10), dp(10), dp(12), dp(10))
            isClickable = true; isFocusable = true
            addView(FrameLayout(context).apply {
                background = GradientDrawable().apply { cornerRadius = dp(14).toFloat(); setColor(getColor(R.color.surface_variant)) }
                addView(PartArtView(context, kind), FrameLayout.LayoutParams(-1, -1).apply { setMargins(dp(4), dp(4), dp(4), dp(4)) })
            }, LinearLayout.LayoutParams(dp(112), dp(92)))
            addView(LinearLayout(context).apply {
                orientation = LinearLayout.VERTICAL
                setPadding(dp(14), 0, dp(4), 0)
                addView(TextView(context).apply { setText(title); textSize = 17f; setTypeface(typeface, Typeface.BOLD); setTextColor(getColor(R.color.text)) })
                addView(TextView(context).apply { setText(note); textSize = 13f; setTextColor(getColor(R.color.text_secondary)); setPadding(0, dp(2), 0, dp(6)) })
                addView(TextView(context).apply {
                    setText(badge); textSize = 12f; setTypeface(typeface, Typeface.BOLD)
                    setTextColor(getColor(R.color.on_accent_container))
                    background = GradientDrawable().apply { cornerRadius = dp(10).toFloat(); setColor(getColor(R.color.accent_container)) }
                    setPadding(dp(10), dp(3), dp(10), dp(4))
                }, LinearLayout.LayoutParams(-2, -2))
            }, LinearLayout.LayoutParams(0, -2, 1f))
            addView(ImageView(context).apply { setImageResource(R.drawable.ic_chevron_right); imageTintList = ColorStateList.valueOf(getColor(R.color.text_secondary)) },
                LinearLayout.LayoutParams(dp(22), dp(22)))
            setOnClickListener { onClick() }
        }.also { it.layoutParams = LinearLayout.LayoutParams(-1, -2).apply { bottomMargin = dp(12) } }
    }

    private fun open(i: Intent) {
        if (opening) return // çift dokunma iki ekran açmasın
        opening = true
        startActivity(i)
    }

    private fun multi(mode: Int) {
        if (opening) return
        val p = PhotoCadProject.create(this)
        p.mode = mode
        p.name = getString(R.string.cm_default_name)
        try { p.save() } catch (_: Exception) { opening = false; return }
        open(Intent(this, MultiMeasureActivity::class.java).putExtra(PhotoCadActivity.EXTRA_PROJECT, p.id))
    }

    /** Eğri yüzeyli parçada sınırı baştan söyler; istenirse kaba model yolu açılır. */
    private fun castingInfo() {
        val sheet = BottomSheetDialog(this)
        val box = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL; setPadding(dp(22), dp(22), dp(22), dp(18)) }
        box.addView(TextView(this).apply { setText(R.string.pt_casting_title); textSize = 20f; setTypeface(typeface, Typeface.BOLD); setTextColor(getColor(R.color.text)) })
        box.addView(TextView(this).apply { setText(R.string.pt_casting_body); textSize = 15f; setTextColor(getColor(R.color.text_secondary)); setPadding(0, dp(8), 0, dp(16)) })
        box.addView(MaterialButton(this).apply {
            setText(R.string.pt_casting_go); isAllCaps = false; textSize = 15f
            setOnClickListener { sheet.dismiss(); multi(PhotoCadNative.MODE_THREE) }
        }, LinearLayout.LayoutParams(-1, dp(54)))
        box.addView(MaterialButton(this, null, com.google.android.material.R.attr.borderlessButtonStyle).apply {
            setText(R.string.pt_other_type); isAllCaps = false; setOnClickListener { sheet.dismiss() }
        }, LinearLayout.LayoutParams(-1, dp(52)))
        sheet.setContentView(ScrollView(this).apply { addView(box) })
        sheet.behavior.state = BottomSheetBehavior.STATE_EXPANDED
        sheet.behavior.skipCollapsed = true
        sheet.show()
    }

    /** Parasız, elle ölçeklenen eski yöntemler. */
    private fun manualMethods() {
        MaterialAlertDialogBuilder(this).setTitle(R.string.pt_manual)
            .setItems(arrayOf(getString(R.string.pc_method_extrude), getString(R.string.pc_method_two_view), getString(R.string.pc_method_revolve))) { _, w ->
                open(Intent(this, PhotoCadActivity::class.java).putExtra(PhotoCadActivity.EXTRA_START, w))
            }
            .setNegativeButton(R.string.pc_cancel, null).show()
    }

    // -- Kayıtlı parçalar ------------------------------------------------------------------

    private fun fillSaved() {
        if (executor.isShutdown) return
        executor.execute {
            val items = PhotoCadProject.list(this).filter { p ->
                // Hiç fotoğraf çekilmeden yarım kalan parça listelenmez
                val empty = p.mode >= PhotoCadNative.MODE_THREE && (0..2).none { File(MultiMeasure.dir(p, it), "photo.jpg").exists() }
                if (empty && System.currentTimeMillis() - p.updated > 3_600_000L) p.dir.deleteRecursively()
                !empty
            }.take(30).map { p ->
                val f = listOf("rect.jpg", "v0/rect.jpg", "v1/rect.jpg", "v2/rect.jpg", "photo.jpg").map { File(p.dir, it) }
                    .plus(p.sketches.mapNotNull { s -> s.image?.let { p.imageFile(it) } }).firstOrNull { it.exists() }
                val o = BitmapFactory.Options().apply { inJustDecodeBounds = true }
                val b = f?.let {
                    BitmapFactory.decodeFile(it.absolutePath, o)
                    o.inJustDecodeBounds = false; o.inSampleSize = max(1, minOf(o.outWidth, o.outHeight) / dp(100))
                    try { BitmapFactory.decodeFile(it.absolutePath, o) } catch (_: OutOfMemoryError) { null }
                }
                p to b
            }
            runOnUiThread { if (!isDestroyed) showSaved(items) }
        }
    }

    private fun showSaved(items: List<Pair<PhotoCadProject, android.graphics.Bitmap?>>) {
        saved.removeAllViews()
        saved.visibility = if (items.isEmpty()) View.GONE else View.VISIBLE
        if (items.isEmpty()) return
        saved.addView(TextView(this).apply {
            setText(R.string.pt_saved); textSize = 16f; setTypeface(typeface, Typeface.BOLD); setTextColor(getColor(R.color.text)); setPadding(dp(4), dp(10), 0, dp(8))
        })
        val row = LinearLayout(this)
        val df = DateFormat.getDateInstance(DateFormat.SHORT)
        for ((p, b) in items) row.addView(LinearLayout(this).apply {
            orientation = LinearLayout.VERTICAL
            background = RippleDrawable(ColorStateList.valueOf(0x22000000), GradientDrawable().apply {
                cornerRadius = dp(14).toFloat(); setColor(getColor(R.color.surface_solid)); setStroke(dp(1), getColor(R.color.outline))
            }, null)
            isClickable = true; isFocusable = true
            setPadding(dp(6), dp(6), dp(6), dp(8))
            addView(ImageView(context).apply {
                scaleType = ImageView.ScaleType.CENTER_CROP
                if (b != null) setImageBitmap(b) else { setImageResource(R.drawable.ic_cube); imageTintList = ColorStateList.valueOf(getColor(R.color.accent)); scaleType = ImageView.ScaleType.CENTER }
                background = GradientDrawable().apply { cornerRadius = dp(10).toFloat(); setColor(getColor(R.color.surface_variant)) }
                clipToOutline = true
            }, LinearLayout.LayoutParams(dp(116), dp(80)))
            addView(TextView(context).apply { text = p.name; textSize = 13f; maxLines = 1; ellipsize = android.text.TextUtils.TruncateAt.END; setTextColor(getColor(R.color.text)); setPadding(dp(4), dp(6), dp(4), 0) }, LinearLayout.LayoutParams(dp(116), -2))
            addView(TextView(context).apply { text = df.format(Date(p.updated)); textSize = 11.5f; setTextColor(getColor(R.color.text_secondary)); setPadding(dp(4), 0, dp(4), 0) })
            setOnClickListener { openSaved(p) }
            setOnLongClickListener { deleteSaved(p); true }
        }, LinearLayout.LayoutParams(-2, -2).apply { marginEnd = dp(10) })
        saved.addView(HorizontalScrollView(this).apply { isHorizontalScrollBarEnabled = false; addView(row) })
    }

    private fun openSaved(p: PhotoCadProject) = open(Intent(this, when (p.mode) {
        PhotoCadNative.MODE_COIN -> MeasureActivity::class.java
        PhotoCadNative.MODE_THREE, PhotoCadNative.MODE_TURNED -> MultiMeasureActivity::class.java
        else -> PhotoCadActivity::class.java
    }).putExtra(PhotoCadActivity.EXTRA_PROJECT, p.id))

    private fun deleteSaved(p: PhotoCadProject) {
        MaterialAlertDialogBuilder(this).setTitle(p.name).setMessage(R.string.pc_delete_confirm)
            .setPositiveButton(R.string.pc_delete) { _, _ -> p.dir.deleteRecursively(); fillSaved() }
            .setNegativeButton(R.string.pc_cancel, null).show()
    }
}
