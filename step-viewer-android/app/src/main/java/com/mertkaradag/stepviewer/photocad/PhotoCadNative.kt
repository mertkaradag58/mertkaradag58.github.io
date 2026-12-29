package com.mertkaradag.stepviewer.photocad

import java.io.IOException

/** C++ photo_cad.cpp köprüsü. Arka plan iş parçacığında çağrılmalı. */
object PhotoCadNative {
    init {
        System.loadLibrary("stepviewer")
    }

    const val MODE_EXTRUDE = 0
    const val MODE_TWO_VIEW = 1
    const val MODE_REVOLVE = 2
    /** Para ile ölçülü fotoğraf (yalnız Kotlin tarafında; katı ekstrüzyonla üretilir). */
    const val MODE_COIN = 3
    /** Para ile üç yüz (üst, ön, sol yan) ve döner parça (yandan, uçtan); yalnız Kotlin tarafında. */
    const val MODE_THREE = 4
    const val MODE_TURNED = 5

    /** Çok görünüş bayrakları (C++ kFlipTop, kSideRight). */
    const val FLAG_FLIP_TOP = 1
    const val FLAG_SIDE_RIGHT = 2

    /**
     * Katı oluşturup STEP yazar.
     * @param features ekstrüzyonda döngü başına 7 sayı: derinlik, fatura çapı, fatura derinliği,
     *   havşa çapı, havşa açısı, matkap ucu (0/1), diş anma çapı; null ise bütün delikler boydan boya
     * @return [hacim mm³, x, y, z boyutları mm]
     * @throws IOException hata kodu ile (open_profile, bad_profile, build_failed, empty_result, write_failed, bad_param)
     */
    @Throws(IOException::class)
    external fun buildSolid(
        mode: Int, sketchA: DoubleArray, sketchB: DoubleArray?, sketchC: DoubleArray?, param: Double,
        axis: Int, flags: Int, features: DoubleArray?, outPath: String, name: String,
    ): DoubleArray

    /** Üç görünüşten ya da yarım profilden katı; dizilerin düzeni photo_cad_jni.cpp içinde. Dönüş [buildSolid] gibi. */
    @Throws(IOException::class)
    external fun buildViews(
        sketches: Array<DoubleArray?>, features: Array<DoubleArray?>, params: DoubleArray, outPath: String, name: String,
    ): DoubleArray
}
