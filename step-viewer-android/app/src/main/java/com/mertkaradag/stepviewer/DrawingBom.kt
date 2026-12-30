package com.mertkaradag.stepviewer

import java.text.DecimalFormat
import java.text.DecimalFormatSymbols
import java.util.Locale

/**
 * Teknik resim için ürün ağacı / kesim listesi: aynı geometri (aynı ad + aynı ham ölçü) tek satır,
 * adet toplanır. Ham ölçü parçanın kendi koordinatında: blok "U × G × K", yuvarlak çubuk "Ø × U".
 */
class DrawingBom(val rows: List<Row>) {

    class Row(
        val pos: Int,
        val name: String,
        val parts: IntArray,   // örnek parça indeksleri
        val size: DoubleArray, // büyükten küçüğe
        val volume: Double,    // mm³, < 0 katı yok
        val roundD: Double,
        val roundL: Double,
    ) {
        val qty: Int get() = parts.size
        fun massKg(density: Double): Double = if (volume > 0 && density > 0) volume * density / 1e6 else -1.0
    }

    val totalQty: Int get() = rows.sumOf { it.qty }

    fun totalMassKg(density: Double): Double {
        var t = 0.0
        for (r in rows) {
            val m = r.massKg(density)
            if (m > 0) t += m * r.qty
        }
        return t
    }

    companion object {
        /** Arka planda çağrılmalı (partStocks yereldir). */
        fun build(mesh: StepMesh, partVisible: BooleanArray, partName: (Int) -> String): DrawingBom? {
            val st = StepNative.partStocks() ?: return null
            val rows = ArrayList<MutableRow>()
            val index = HashMap<String, MutableRow>()
            for (p in 0 until mesh.partCount) {
                if (p < partVisible.size && !partVisible[p]) continue
                val o = p * 7
                if (o + 6 >= st.size) break
                val name = partName(p)
                val size = doubleArrayOf(st[o + 1], st[o + 2], st[o + 3])
                val key = name + "\u0000" + size.joinToString("x") { Math.round(it * 100.0).toString() }
                val existing = index[key]
                if (existing != null) {
                    existing.parts += p
                    continue
                }
                val r = MutableRow(name, size, st[o + 4], st[o + 5], st[o + 6])
                r.parts += p
                index[key] = r
                rows += r
            }
            return DrawingBom(rows.mapIndexed { i, r ->
                Row(i + 1, r.name, r.parts.toIntArray(), r.size, r.volume, r.roundD, r.roundL)
            })
        }

        private class MutableRow(val name: String, val size: DoubleArray, val volume: Double, val roundD: Double, val roundL: Double) {
            val parts = ArrayList<Int>()
        }

        fun num(x: Double, locale: Locale = Locale.getDefault()): String =
            DecimalFormat("0.#", DecimalFormatSymbols.getInstance(locale)).format(x)

        fun mass(x: Double, locale: Locale = Locale.getDefault()): String =
            DecimalFormat(if (x < 10) "0.###" else "0.##", DecimalFormatSymbols.getInstance(locale)).format(x)

        fun stock(r: Row): String =
            if (r.roundD > 0) "Ø${num(r.roundD)} × ${num(r.roundL)}"
            else "${num(r.size[0])} × ${num(r.size[1])} × ${num(r.size[2])}"
    }

    /** Kesim listesi CSV (Excel'in Türkçe ayarında açılsın diye ';' ayırıcı). */
    fun csv(h: List<String>, material: String, density: Double, totalLabel: String): String {
        val symbols = DecimalFormatSymbols.getInstance(Locale.getDefault())
        val sep = if (symbols.decimalSeparator == ',') ';' else ','
        fun cell(s: String) =
            if (s.any { it == sep || it == '"' || it == '\n' }) "\"" + s.replace("\"", "\"\"") + "\"" else s
        val sb = StringBuilder()
        sb.append('﻿')
        sb.append(h.joinToString(sep.toString()) { cell(it) }).append("\r\n")
        for (r in rows) {
            val m = r.massKg(density)
            val cells = listOf(
                r.pos.toString(), r.name, r.qty.toString(), material, stock(r),
                num(r.size[0]), num(r.size[1]), num(r.size[2]),
                if (m > 0) mass(m) else "", if (m > 0) mass(m * r.qty) else "",
            )
            sb.append(cells.joinToString(sep.toString()) { cell(it) }).append("\r\n")
        }
        val tm = totalMassKg(density)
        sb.append(listOf("", totalLabel, totalQty.toString(), "", "", "", "", "", "", if (tm > 0) mass(tm) else "")
            .joinToString(sep.toString()) { cell(it) }).append("\r\n")
        return sb.toString()
    }
}

/** Antet ve çizim tercihleri (kalıcı). */
object DrawingPrefs {
    private val sp get() = Prefs.prefs

    var company: String
        get() = sp.getString("dw_company", "") ?: ""
        set(v) = sp.edit().putString("dw_company", v).apply()
    var drawn: String
        get() = sp.getString("dw_drawn", "") ?: ""
        set(v) = sp.edit().putString("dw_drawn", v).apply()
    var checked: String
        get() = sp.getString("dw_checked", "") ?: ""
        set(v) = sp.edit().putString("dw_checked", v).apply()
    var approved: String
        get() = sp.getString("dw_approved", "") ?: ""
        set(v) = sp.edit().putString("dw_approved", v).apply()
    /** material_names dizisindeki sıra (yoğunluk için). */
    var materialIndex: Int
        get() = sp.getInt("dw_material", 0)
        set(v) = sp.edit().putInt("dw_material", v).apply()
    /** Antette yazacak malzeme kodu (ör. S235JR); boşsa listedeki ad. */
    var materialCode: String
        get() = sp.getString("dw_material_code", "") ?: ""
        set(v) = sp.edit().putString("dw_material_code", v).apply()
    var customDensity: String
        get() = sp.getString("dw_density", "") ?: ""
        set(v) = sp.edit().putString("dw_density", v).apply()
    /** ISO 2768-1 sınıfı: f, m, c, v */
    var tolClass: String
        get() = sp.getString("dw_tol", "m") ?: "m"
        set(v) = sp.edit().putString("dw_tol", v).apply()
    var surface: String
        get() = sp.getString("dw_surface", "Ra 3,2") ?: "Ra 3,2"
        set(v) = sp.edit().putString("dw_surface", v).apply()
    var firstAngle: Boolean
        get() = sp.getBoolean("dw_first_angle", true)
        set(v) = sp.edit().putBoolean("dw_first_angle", v).apply()
    var revision: String
        get() = sp.getString("dw_rev", "A") ?: "A"
        set(v) = sp.edit().putString("dw_rev", v).apply()
    var numberPrefix: String
        get() = sp.getString("dw_prefix", "") ?: ""
        set(v) = sp.edit().putString("dw_prefix", v).apply()
    var tolHintShown: Boolean
        get() = sp.getBoolean("dw_tol_hint", false)
        set(v) = sp.edit().putBoolean("dw_tol_hint", v).apply()
    var setupDone: Boolean
        get() = sp.getBoolean("dw_setup_done", false)
        set(v) = sp.edit().putBoolean("dw_setup_done", v).apply()
}
