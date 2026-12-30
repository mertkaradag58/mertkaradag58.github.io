package com.mertkaradag.stepviewer.photocad

import android.content.Context
import android.graphics.Canvas
import android.graphics.Paint
import android.graphics.RadialGradient
import android.graphics.Shader
import android.graphics.Typeface
import android.graphics.drawable.GradientDrawable
import android.graphics.drawable.RippleDrawable
import android.content.res.ColorStateList
import android.text.Editable
import android.text.InputType
import android.text.TextWatcher
import android.view.Gravity
import android.view.View
import android.widget.ArrayAdapter
import android.widget.EditText
import android.widget.LinearLayout
import android.widget.ListView
import android.widget.ScrollView
import android.widget.TextView
import com.google.android.material.bottomsheet.BottomSheetBehavior
import com.google.android.material.bottomsheet.BottomSheetDialog
import com.google.android.material.button.MaterialButton
import com.google.android.material.dialog.MaterialAlertDialogBuilder
import com.google.android.material.textfield.TextInputEditText
import com.google.android.material.textfield.TextInputLayout
import com.mertkaradag.stepviewer.searchFold
import com.mertkaradag.stepviewer.R
import java.util.Locale
import kotlin.math.min
import kotlin.math.roundToInt

/** "Hangi parayı koydunuz?": önce ülke, sonra o ülkenin yuvarlak paraları. */
class CoinPicker(private val ctx: Context, private val onChosen: (Coins.Choice) -> Unit) {

    private val density = ctx.resources.displayMetrics.density
    private fun dp(v: Int) = (v * density).roundToInt()
    private val locale: Locale get() = ctx.resources.configuration.locales[0] ?: Locale.getDefault()

    private val saved = Coins.saved(ctx)
    private var country = saved?.country ?: Coins.phoneCountry(ctx).ifEmpty { "TR" }
    private lateinit var dialog: BottomSheetDialog
    private lateinit var countryButton: MaterialButton
    private lateinit var grid: LinearLayout

    fun show() {
        dialog = BottomSheetDialog(ctx)
        val box = LinearLayout(ctx).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(dp(20), dp(20), dp(20), dp(20))
        }
        box.addView(TextView(ctx).apply {
            setText(R.string.cm_coin_title); textSize = 20f
            setTypeface(typeface, Typeface.BOLD)
            setTextColor(ctx.getColor(R.color.text))
        })
        box.addView(TextView(ctx).apply {
            setText(R.string.cm_coin_note); textSize = 14f
            setTextColor(ctx.getColor(R.color.text_secondary))
            setPadding(0, dp(4), 0, dp(12))
        })
        countryButton = MaterialButton(ctx, null, com.google.android.material.R.attr.materialButtonOutlinedStyle).apply {
            isAllCaps = false
            gravity = Gravity.START or Gravity.CENTER_VERTICAL
            textSize = 15f
            setTextColor(ctx.getColor(R.color.text))
            setOnClickListener { chooseCountry() }
        }
        box.addView(countryButton, LinearLayout.LayoutParams(-1, dp(56)))
        grid = LinearLayout(ctx).apply { orientation = LinearLayout.VERTICAL; setPadding(0, dp(8), 0, 0) }
        box.addView(grid)
        box.addView(MaterialButton(ctx, null, com.google.android.material.R.attr.borderlessButtonStyle).apply {
            setText(R.string.cm_coin_custom); isAllCaps = false
            setOnClickListener { askCustom() }
        }, LinearLayout.LayoutParams(-1, -2))
        box.addView(TextView(ctx).apply {
            setText(R.string.cm_coin_round_only); textSize = 12f
            setTextColor(ctx.getColor(R.color.text_secondary))
        })
        redraw()
        dialog.setContentView(ScrollView(ctx).apply { addView(box) })
        dialog.behavior.state = BottomSheetBehavior.STATE_EXPANDED
        dialog.behavior.skipCollapsed = true
        dialog.show()
    }

    private fun label(c: String) = Coins.flag(c) + "  " + Coins.name(c, locale)

    private fun redraw() {
        countryButton.text = label(country) + "  ▾"
        grid.removeAllViews()
        val list = Coins.coins(country)
        val biggest = list.maxOfOrNull { it.diameter } ?: 30.0
        var row: LinearLayout? = null
        list.forEachIndexed { i, coin ->
            if (i % 3 == 0) {
                row = LinearLayout(ctx).also { grid.addView(it, LinearLayout.LayoutParams(-1, -2)) }
            }
            row!!.addView(card(coin, biggest), LinearLayout.LayoutParams(0, -2, 1f).apply { setMargins(dp(4), dp(4), dp(4), dp(4)) })
        }
        val fill = (3 - list.size % 3) % 3
        repeat(fill) { row?.addView(View(ctx), LinearLayout.LayoutParams(0, 1, 1f).apply { setMargins(dp(4), 0, dp(4), 0) }) }
    }

    private fun card(coin: Coin, biggest: Double): View {
        val on = saved?.country == country && saved.coin.id == coin.id
        val shape = GradientDrawable().apply {
            cornerRadius = 16 * density
            setColor(ctx.getColor(if (on) R.color.accent_container else R.color.surface_variant))
            if (on) setStroke(dp(2), ctx.getColor(R.color.accent))
        }
        return LinearLayout(ctx).apply {
            orientation = LinearLayout.VERTICAL
            gravity = Gravity.CENTER_HORIZONTAL
            setPadding(dp(6), dp(10), dp(6), dp(10))
            background = RippleDrawable(ColorStateList.valueOf(0x22000000), shape, null)
            isClickable = true; isFocusable = true
            contentDescription = coin.label
            addView(CoinIcon(ctx, coin.diameter / biggest), LinearLayout.LayoutParams(dp(64), dp(64)))
            addView(TextView(ctx).apply {
                text = coin.label; textSize = 14f; gravity = Gravity.CENTER
                setTypeface(typeface, Typeface.BOLD)
                setTextColor(ctx.getColor(R.color.text))
                setPadding(0, dp(6), 0, 0)
            })
            addView(TextView(ctx).apply {
                text = String.format(Locale.getDefault(), "Ø %.2f mm", coin.diameter); textSize = 12f; gravity = Gravity.CENTER
                setTextColor(ctx.getColor(R.color.text_secondary))
            })
            setOnClickListener { choose(coin) }
        }
    }

    private fun choose(coin: Coin) {
        val c = Coins.Choice(country, coin)
        Coins.save(ctx, c)
        dialog.dismiss()
        onChosen(c)
    }

    private fun chooseCountry() {
        val codes = Coins.countries(locale, Coins.phoneCountry(ctx))
        val labels = codes.map { label(it) }
        val adapter = ArrayAdapter(ctx, android.R.layout.simple_list_item_1, ArrayList(labels))
        val search = EditText(ctx).apply {
            setHint(R.string.cm_country_search); setSingleLine()
            inputType = InputType.TYPE_CLASS_TEXT or InputType.TYPE_TEXT_FLAG_NO_SUGGESTIONS
        }
        val list = ListView(ctx).apply { this.adapter = adapter; divider = null }
        val box = LinearLayout(ctx).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(dp(20), dp(8), dp(20), 0)
            addView(search, LinearLayout.LayoutParams(-1, -2))
            addView(list, LinearLayout.LayoutParams(-1, dp(360)))
        }
        val d = MaterialAlertDialogBuilder(ctx).setTitle(R.string.cm_country_title).setView(box)
            .setNegativeButton(R.string.pc_cancel, null).create()
        search.addTextChangedListener(object : TextWatcher {
            override fun beforeTextChanged(s: CharSequence?, a: Int, b: Int, c: Int) {}
            override fun onTextChanged(s: CharSequence?, a: Int, b: Int, c: Int) {}
            override fun afterTextChanged(s: Editable?) {
                val q = searchFold(s?.toString()?.trim().orEmpty())
                adapter.clear()
                adapter.addAll(labels.filter { q.isEmpty() || searchFold(it).contains(q) })
            }
        })
        list.setOnItemClickListener { _, _, pos, _ ->
            val i = labels.indexOf(adapter.getItem(pos))
            if (i >= 0) { country = codes[i]; redraw() }
            d.dismiss()
        }
        d.show()
    }

    private fun askCustom() {
        val edit = TextInputEditText(ctx).apply {
            inputType = InputType.TYPE_CLASS_NUMBER or InputType.TYPE_NUMBER_FLAG_DECIMAL
            saved?.coin?.takeIf { it.id == Coins.CUSTOM }?.let { setText(String.format(Locale.getDefault(), "%.2f", it.diameter)) }
        }
        val field = TextInputLayout(ctx).apply {
            hint = ctx.getString(R.string.cm_coin_custom_hint); suffixText = "mm"; addView(edit)
        }
        val box = LinearLayout(ctx).apply {
            orientation = LinearLayout.VERTICAL
            setPadding(dp(20), dp(8), dp(20), 0)
            addView(TextView(ctx).apply { setText(R.string.cm_coin_custom_note); textSize = 13f; setPadding(0, 0, 0, dp(8)) })
            addView(field)
        }
        val d = MaterialAlertDialogBuilder(ctx).setTitle(R.string.cm_coin_custom).setView(box)
            .setPositiveButton(android.R.string.ok, null).setNegativeButton(R.string.pc_cancel, null).create()
        d.setOnShowListener {
            d.getButton(android.content.DialogInterface.BUTTON_POSITIVE).setOnClickListener {
                val v = edit.text?.toString()?.trim()?.replace(',', '.')?.toDoubleOrNull()
                if (v == null || v < 10 || v > 60) {
                    field.error = ctx.getString(R.string.cm_coin_custom_range)
                } else {
                    d.dismiss()
                    choose(Coins.custom(v))
                }
            }
        }
        d.show()
    }

    /** Paralar kendi aralarında gerçek oranlarıyla çizilir; hangisi büyük, gözle görülür. */
    private class CoinIcon(ctx: Context, private val ratio: Double) : View(ctx) {
        private val body = Paint(Paint.ANTI_ALIAS_FLAG)
        private val rim = Paint(Paint.ANTI_ALIAS_FLAG).apply {
            style = Paint.Style.STROKE; color = 0xFF8B7A45.toInt()
            strokeWidth = 1.5f * ctx.resources.displayMetrics.density
        }
        override fun onDraw(canvas: Canvas) {
            val cx = width / 2f; val cy = height / 2f
            val r = (min(width, height) / 2f - rim.strokeWidth) * ratio.toFloat()
            if (r <= 0) return
            body.shader = RadialGradient(cx - r * 0.3f, cy - r * 0.35f, r * 1.5f,
                intArrayOf(0xFFF3E7BE.toInt(), 0xFFD9C27C.toInt(), 0xFFB79A4E.toInt()), floatArrayOf(0f, 0.55f, 1f), Shader.TileMode.CLAMP)
            canvas.drawCircle(cx, cy, r, body)
            canvas.drawCircle(cx, cy, r, rim)
            canvas.drawCircle(cx, cy, r * 0.84f, rim)
        }
    }
}
