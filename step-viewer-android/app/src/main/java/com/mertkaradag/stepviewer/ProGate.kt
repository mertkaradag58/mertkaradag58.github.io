package com.mertkaradag.stepviewer

import android.app.Activity
import android.content.Context
import android.view.View
import com.google.android.material.dialog.MaterialAlertDialogBuilder
import com.google.android.material.snackbar.Snackbar

/**
 * Cepte CAD Pro: gelişmiş araçlar Pro ile açılır.
 *
 * Pro, mevcut tek seferlik "reklamsiz" ürünüdür ([Billing.PRODUCT_AD_FREE]): onu daha önce
 * satın alan herkes otomatik olarak Pro sayılır. Pro olmayanlar her Pro aracını
 * [FREE_TRIALS] kez ücretsiz dener; sonra satın alma ekranı gösterilir.
 */
class ProGate(private val activity: Activity, private val billing: Billing) {

    private val prefs = activity.getSharedPreferences(PREFS, Context.MODE_PRIVATE)

    val isPro: Boolean get() = billing.adFree

    fun trialsLeft(id: String): Int = (FREE_TRIALS - prefs.getInt(KEY_USED + id, 0)).coerceAtLeast(0)

    /** Araç kutucuğunda gösterilecek rozet (Pro ise yok). */
    fun badge(): String? = if (isPro) null else activity.getString(R.string.pro_badge)

    /**
     * Pro aracını çalıştırır: Pro ise doğrudan, değilse deneme hakkı varsa onu kullanarak,
     * hak bittiyse satın alma ekranını gösterir.
     */
    fun run(id: String, title: String, action: () -> Unit) {
        if (isPro) {
            action()
            return
        }
        val left = trialsLeft(id)
        if (left <= 0) {
            showPaywall(title)
            return
        }
        prefs.edit().putInt(KEY_USED + id, FREE_TRIALS - left + 1).apply()
        action()
        val remaining = left - 1
        val msg = if (remaining > 0) {
            activity.getString(R.string.pro_trial_left, title, remaining)
        } else {
            activity.getString(R.string.pro_trial_last, title)
        }
        val root = activity.findViewById<View>(android.R.id.content) ?: return
        root.postDelayed({
            if (activity.isFinishing) return@postDelayed
            Snackbar.make(root, msg, Snackbar.LENGTH_LONG)
                .setAction(R.string.pro_action) { showPaywall(null) }
                .show()
        }, 400)
    }

    /** "Cepte CAD Pro" tanıtım ve satın alma penceresi. */
    fun showPaywall(featureTitle: String?) {
        val price = billing.formattedPrice
        val sb = StringBuilder()
        if (featureTitle != null) {
            sb.append(activity.getString(R.string.pro_locked_feature, featureTitle)).append("\n\n")
        }
        sb.append(activity.getString(R.string.pro_benefits))
        sb.append("\n\n")
        sb.append(
            if (price != null) activity.getString(R.string.pro_price_line, price)
            else activity.getString(R.string.pro_price_line_noprice),
        )
        MaterialAlertDialogBuilder(activity)
            .setIcon(R.drawable.ic_star)
            .setTitle(R.string.pro_title)
            .setMessage(sb.toString())
            .setPositiveButton(R.string.pro_buy) { _, _ -> billing.buyAdFree(activity) }
            .setNeutralButton(R.string.menu_restore_purchase) { _, _ -> billing.restore() }
            .setNegativeButton(R.string.pro_not_now, null)
            .show()
    }

    companion object {
        const val FREE_TRIALS = 2
        private const val PREFS = "pro"
        private const val KEY_USED = "used_"
    }
}
