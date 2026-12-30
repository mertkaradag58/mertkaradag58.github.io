package com.mertkaradag.stepviewer

import android.app.Dialog
import android.graphics.drawable.ColorDrawable
import android.os.Build
import android.view.View
import android.view.WindowManager
import androidx.core.view.ViewCompat
import androidx.core.view.WindowCompat
import androidx.core.view.WindowInsetsCompat
import androidx.core.view.updatePadding
import com.google.android.material.bottomsheet.BottomSheetDialog
import java.util.Locale

/** Sayı biçimlendirme (cihaz diline göre ondalık ayırıcı). */
fun fmt(value: Double, digits: Int = Units.decimals): String =
    String.format(Locale.getDefault(), "%.${digits.coerceIn(0, 6)}f", value)

fun fmt(value: Float, digits: Int = Units.decimals): String = fmt(value.toDouble(), digits)

/**
 * Ekranda gösterilen uzunluk birimi. Model içi hesaplar her zaman mm'dir; yalnızca ölçüm
 * paneli, kesit etiketi ve model bilgisi seçilen birimde gösterilir. Dosyaya yazılan çıktılar
 * (DXF, teknik resim, delik tablosu, parça listesi) üretim için mm kalır.
 *
 * Metin kaynakları "mm", "mm²", "mm³" yazar; [localize] bu birimleri seçilen birimle değiştirir.
 */
object Units {

    @Volatile var unit: String = Prefs.UNIT_MM
    @Volatile var decimals: Int = 2

    fun load() {
        unit = Prefs.unit
        decimals = Prefs.decimals
    }

    val isMetricMm: Boolean get() = unit == Prefs.UNIT_MM

    /** mm cinsinden uzunluğu seçilen birime çevirir. */
    fun len(mm: Double): Double = when (unit) {
        Prefs.UNIT_CM -> mm / 10.0
        Prefs.UNIT_IN -> mm / 25.4
        else -> mm
    }

    fun area(mm2: Double): Double = when (unit) {
        Prefs.UNIT_CM -> mm2 / 100.0
        Prefs.UNIT_IN -> mm2 / (25.4 * 25.4)
        else -> mm2
    }

    /** Uzunluk: seçilen birime çevrilmiş ve ayarlanan ondalıkla. İnçte en az 3 hane. */
    fun fl(mm: Double): String = fmt(len(mm), lengthDigits())

    fun fl(mm: Float): String = fl(mm.toDouble())

    fun fa(mm2: Double): String = fmt(area(mm2), lengthDigits())

    fun lengthDigits(): Int = when (unit) {
        Prefs.UNIT_IN -> maxOf(decimals, 3)
        Prefs.UNIT_CM -> maxOf(decimals, 1) + 1
        else -> decimals
    }

    val label: String
        get() = when (unit) {
            Prefs.UNIT_CM -> "cm"
            Prefs.UNIT_IN -> "in"
            else -> "mm"
        }

    private val mmRegex = Regex("(?<![\\p{L}])mm(?=[²³]|(?![\\p{L}]))")
    private val mmRuRegex = Regex("(?<![\\p{L}])мм(?=[²³]|(?![\\p{L}]))")

    private val labelRu: String
        get() = when (unit) {
            Prefs.UNIT_CM -> "см"
            Prefs.UNIT_IN -> "дюйм"
            else -> "мм"
        }

    /** Metindeki "mm" (ve Rusça "мм") birimlerini seçilen birimle değiştirir (sayılar önceden çevrilmiş olmalı). */
    fun localize(text: String): String =
        if (isMetricMm) text else text.replace(mmRegex, label).replace(mmRuRegex, labelRu)
}

/**
 * Arama için sadeleştirilmiş metin: büyük/küçük harf, Türkçe harf ve aksan farkı kaldırılır
 * ("MİL", "mil", "MIL" ve "Gövde", "govde" birbirini bulur).
 */
fun searchFold(s: String): String =
    java.text.Normalizer.normalize(s.lowercase(java.util.Locale.ROOT).replace('ı', 'i'), java.text.Normalizer.Form.NFD)
        .filter { Character.getType(it) != Character.NON_SPACING_MARK.toInt() }

/**
 * Klavye açılınca alttan açılan panelin içeriği klavyenin üstünde kalır (dosya, araç, parça arama; ölçü
 * yazma). Android sürümüne göre pencere kendisi de küçülebilir: yalnız gerçekten örtülen kadar boşluk eklenir.
 */
@Suppress("DEPRECATION")
fun BottomSheetDialog.fitKeyboard(content: View) {
    window?.setSoftInputMode(WindowManager.LayoutParams.SOFT_INPUT_ADJUST_RESIZE)
    val base = content.paddingBottom
    val at = IntArray(2)
    fun fit() {
        val ime = ViewCompat.getRootWindowInsets(content)?.getInsets(WindowInsetsCompat.Type.ime())?.bottom ?: 0
        content.getLocationInWindow(at)
        val covered = at[1] + content.height - (content.rootView.height - ime)
        val pad = base + if (ime > 0) covered.coerceIn(0, ime) else 0
        if (content.paddingBottom != pad) content.updatePadding(bottom = pad)
    }
    content.viewTreeObserver.addOnGlobalLayoutListener { fit() }
    ViewCompat.setOnApplyWindowInsetsListener(content) { v, insets -> v.post { fit() }; insets }
}

/** Tam ekran koyu pencere: çentikli ekranda üstte arkadaki ekran görünmez, renk kenara kadar uzanır. */
fun Dialog.fullBleed(color: Int) {
    val w = window ?: return
    w.setBackgroundDrawable(ColorDrawable(color))
    WindowCompat.setDecorFitsSystemWindows(w, false)
    WindowCompat.getInsetsController(w, w.decorView).run { isAppearanceLightStatusBars = false; isAppearanceLightNavigationBars = false }
    if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.P) w.attributes = w.attributes.apply {
        layoutInDisplayCutoutMode = WindowManager.LayoutParams.LAYOUT_IN_DISPLAY_CUTOUT_MODE_SHORT_EDGES
    }
}
