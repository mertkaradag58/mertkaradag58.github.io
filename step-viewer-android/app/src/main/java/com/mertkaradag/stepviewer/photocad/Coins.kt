package com.mertkaradag.stepviewer.photocad

import android.content.Context
import android.telephony.TelephonyManager
import java.text.Collator
import java.util.Locale

/** Ölçek için fotoğrafa konan madeni para. Ölçüler mm. */
class Coin(val id: String, val label: String, val diameter: Double, val thickness: Double)

/**
 * Ülkelere göre madeni paralar. Çaplar merkez bankası / darphane sayfalarından (bulunamayanlar
 * Vikipedi'den) alındı. Köşeli paralar (İngiltere 20p, 50p, £1; Kanada 1 $; Avustralya 50 c;
 * Hindistan ₹20; 20 sent) ve ortası delik olanlar bilerek yok: kenarı daire olmayan para ölçüyü bozar.
 * Kalınlığı yayımlanmayanlarda 1,8 mm varsayılır (ölçüye etkisi %0,1'in altında).
 */
object Coins {
    const val CUSTOM = "custom"
    private const val T = 1.8

    private val EURO = listOf(
        Coin("eur2", "2 €", 25.75, 2.20), Coin("eur1", "1 €", 23.25, 2.33), Coin("eur050", "50 cent", 24.25, 2.38),
        Coin("eur005", "5 cent", 21.25, 1.67), Coin("eur010", "10 cent", 19.75, 1.93),
    )

    private val EURO_COUNTRIES = listOf(
        "DE", "FR", "IT", "ES", "NL", "BE", "AT", "IE", "PT", "GR", "FI", "SK", "SI", "EE", "LV", "LT", "LU",
        "MT", "CY", "HR", "BG", "ME", "XK", "MC", "SM", "VA", "AD",
    )

    private val SWISS = listOf(
        Coin("chf5", "5 Fr.", 31.45, 2.35), Coin("chf2", "2 Fr.", 27.40, 2.15), Coin("chf1", "1 Fr.", 23.20, 1.55),
        Coin("chf050", "1/2 Fr.", 18.20, 1.25), Coin("chf020", "20 Rp.", 21.05, 1.65), Coin("chf010", "10 Rp.", 19.15, 1.45),
    )

    private val US = listOf(
        Coin("usq", "Quarter · 25 ¢", 24.26, 1.75), Coin("usn", "Nickel · 5 ¢", 21.21, 1.95),
        Coin("usp", "Penny · 1 ¢", 19.05, 1.52), Coin("usd", "Dime · 10 ¢", 17.91, 1.35),
        Coin("ush", "Half dollar · 50 ¢", 30.61, 2.15), Coin("us1", "Dollar · 1 $", 26.49, 2.00),
    )

    private val BY_COUNTRY: Map<String, List<Coin>> = LinkedHashMap<String, List<Coin>>().apply {
        put("TR", listOf(
            Coin("try1", "1 TL", 26.15, 1.90), Coin("try5", "5 TL", 28.15, 1.70),
            Coin("try050", "50 kuruş", 23.85, 1.90), Coin("try025", "25 kuruş", 20.50, 1.65),
        ))
        for (c in EURO_COUNTRIES) put(c, EURO)
        put("US", US); put("PR", US); put("EC", US); put("PA", US); put("SV", US)
        put("GB", listOf(Coin("gbp002", "2p", 25.90, 2.03), Coin("gbp010", "10p", 24.50, 1.85), Coin("gbp005", "5p", 18.00, 1.70)))
        put("CH", SWISS); put("LI", SWISS)
        put("CA", listOf(
            Coin("cad2", "2 $", 28.00, 1.80), Coin("cad025", "25 ¢", 23.88, 1.58), Coin("cad005", "5 ¢", 21.20, 1.76),
            Coin("cad010", "10 ¢", 18.03, 1.22),
        ))
        put("AU", listOf(
            Coin("aud020", "20 c", 28.65, 2.00), Coin("aud1", "1 $", 25.00, 2.80), Coin("aud010", "10 c", 23.60, 1.50),
            Coin("aud2", "2 $", 20.50, 3.00), Coin("aud005", "5 c", 19.41, 1.30),
        ))
        put("RU", listOf(
            Coin("rub5", "5 ₽", 25.00, 1.80), Coin("rub2", "2 ₽", 23.00, 1.80), Coin("rub10", "10 ₽", 22.00, 2.20),
            Coin("rub1", "1 ₽", 20.50, 1.50),
        ))
        put("AZ", listOf(Coin("azn050", "50 qəpik", 25.50, 2.24)))
        put("KZ", listOf(Coin("kzt100", "100 ₸", 24.50, 1.90), Coin("kzt50", "50 ₸", 23.00, 1.60), Coin("kzt10", "10 ₸", 19.56, 1.30)))
        put("UA", listOf(
            Coin("uah10", "10 ₴", 23.50, T), Coin("uah5", "5 ₴", 22.10, T), Coin("uah2", "2 ₴", 20.20, T),
            Coin("uah1", "1 ₴ (2018+)", 18.90, T),
        ))
        put("PL", listOf(
            Coin("pln5", "5 zł", 24.00, 2.00), Coin("pln1", "1 zł", 23.00, 1.70), Coin("pln2", "2 zł", 21.50, 2.00),
            Coin("pln050", "50 gr", 20.50, 1.70),
        ))
        put("CZ", listOf(Coin("czk10", "10 Kč", 24.50, 2.55)))
        put("RO", listOf(Coin("ron050", "50 bani", 23.75, 1.90), Coin("ron010", "10 bani", 20.50, 1.80)))
        put("SE", listOf(Coin("sek5", "5 kr (2016+)", 23.75, 1.97), Coin("sek2", "2 kr (2016+)", 22.50, 1.79), Coin("sek10", "10 kr", 20.50, 2.90)))
        put("NO", listOf(Coin("nok10", "10 kr", 24.00, 2.00)))
        put("JP", listOf(Coin("jpy500", "500 ¥", 26.50, T), Coin("jpy10", "10 ¥", 23.50, 1.5), Coin("jpy100", "100 ¥", 22.60, 1.7)))
        put("KR", listOf(Coin("krw500", "500 ₩", 26.50, 2.00)))
        put("CN", listOf(Coin("cny1n", "1 元 (2019+)", 22.25, T), Coin("cny1o", "1 元 (1999–2018)", 25.00, T)))
        put("IN", listOf(
            Coin("inr10", "₹10", 27.00, T), Coin("inr5n", "₹5 (2019+)", 25.00, T), Coin("inr5o", "₹5 (2011–2018)", 23.00, T),
            Coin("inr2n", "₹2 (2019+)", 23.00, T), Coin("inr2o", "₹2 (2011–2018)", 25.00, T),
        ))
        put("SA", listOf(
            Coin("sar2", "2 ريال", 25.00, T), Coin("sar050", "50 هللة", 24.00, T), Coin("sar1", "1 ريال", 23.00, T),
            Coin("sar025", "25 هللة", 21.50, T),
        ))
        put("BR", listOf(
            Coin("brl1", "R$ 1", 27.00, 1.95), Coin("brl025", "25 centavos", 25.00, 2.25),
            Coin("brl050", "50 centavos", 23.00, 2.85), Coin("brl005", "5 centavos", 22.00, 1.65),
            Coin("brl010", "10 centavos", 20.00, 2.23),
        ))
        put("MX", listOf(
            Coin("mxn10", "$10", 28.00, T), Coin("mxn5", "$5", 25.50, T), Coin("mxn2", "$2", 23.00, T), Coin("mxn1", "$1", 21.00, T),
        ))
    }

    /** Ülkeler, telefonun dilinde alfabetik; [first] en üstte. */
    fun countries(locale: Locale, first: String): List<String> {
        val c = Collator.getInstance(locale)
        val rest = BY_COUNTRY.keys.filter { it != first }.sortedWith { a, b -> c.compare(name(a, locale), name(b, locale)) }
        return if (first in BY_COUNTRY) listOf(first) + rest else rest
    }

    fun coins(country: String): List<Coin> = BY_COUNTRY[country] ?: emptyList()

    fun name(country: String, locale: Locale): String =
        Locale("", country).getDisplayCountry(locale).ifBlank { country }

    /** Bayrak simgesi (iki bölgesel harf). */
    fun flag(country: String): String {
        if (country.length != 2) return ""
        val base = 0x1F1E6
        return String(Character.toChars(base + (country[0] - 'A'))) + String(Character.toChars(base + (country[1] - 'A')))
    }

    // -- Seçim ----------------------------------------------------------------------

    private fun prefs(ctx: Context) = ctx.getSharedPreferences("coin", Context.MODE_PRIVATE)

    /** Telefonun ülkesi: önce şebeke / SIM, sonra dil ayarı. Listede yoksa boş. */
    fun phoneCountry(ctx: Context): String {
        val tm = ctx.getSystemService(Context.TELEPHONY_SERVICE) as? TelephonyManager
        val list = listOf(
            try { tm?.networkCountryIso } catch (_: Exception) { null },
            try { tm?.simCountryIso } catch (_: Exception) { null },
            Locale.getDefault().country,
            if (Locale.getDefault().language == "tr") "TR" else null,
        )
        for (s in list) {
            val c = s?.uppercase(Locale.ROOT) ?: continue
            if (c in BY_COUNTRY) return c
        }
        return ""
    }

    class Choice(val country: String, val coin: Coin)

    /** Kullanıcının son seçimi; hiç seçmediyse null (ilk kullanımda mutlaka sorulur). */
    fun saved(ctx: Context): Choice? {
        val p = prefs(ctx)
        val country = p.getString("country", null) ?: return null
        val id = p.getString("coin", null) ?: return null
        if (id == CUSTOM) {
            val d = p.getFloat("custom", 0f).toDouble()
            return if (d > 0) Choice(country, custom(d)) else null
        }
        val coin = coins(country).firstOrNull { it.id == id } ?: return null
        return Choice(country, coin)
    }

    fun save(ctx: Context, choice: Choice) {
        prefs(ctx).edit().apply {
            putString("country", choice.country)
            putString("coin", choice.coin.id)
            if (choice.coin.id == CUSTOM) putFloat("custom", choice.coin.diameter.toFloat())
        }.apply()
    }

    fun custom(diameter: Double) =
        Coin(CUSTOM, "Ø " + String.format(Locale.getDefault(), "%.2f", diameter), diameter, T)
}
