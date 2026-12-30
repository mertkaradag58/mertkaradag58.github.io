package com.mertkaradag.stepviewer.photocad

import android.graphics.Bitmap
import java.nio.ByteBuffer

/** C++ photo_vision.cpp köprüsü. [findCoin] dışındakiler arka plan iş parçacığında çağrılmalı. */
object VisionNative {
    init {
        System.loadLibrary("stepviewer")
    }

    const val OK = 0
    const val NO_COIN = 1
    const val NO_POSE = 2
    const val NO_PART = 3

    // photo_vision_jni.cpp içindeki Meta sırası
    const val M_STATUS = 0
    const val M_COIN_A = 3
    const val M_COVERAGE = 6
    const val M_BLUR = 8
    const val M_BRIGHTNESS = 9
    const val M_CLIPPED = 10
    const val M_HEIGHT = 17
    const val M_TILT = 18
    const val M_MM = 23
    const val M_FOOT_X = 25
    const val M_FOOT_Y = 26
    const val M_RECT_COIN_X = 27
    const val M_RECT_COIN_Y = 28
    const val M_RECT_COIN_R = 29
    const val M_TOUCHES = 32

    /** @return bulundu, cx, cy, a, b, kapsama, kontrast, bulanıklık, parlaklık, patlama oranı */
    external fun findCoin(y: ByteBuffer, w: Int, h: Int, stride: Int, hx: Double, hy: Double, hr: Double): DoubleArray

    /** @return { DoubleArray meta, Bitmap? düzeltilmiş görüntü, DoubleArray? ham kontur } */
    external fun analyze(photo: Bitmap, params: DoubleArray): Array<Any?>?

    external fun segment(rect: Bitmap, meta: DoubleArray, sensitivity: Double, seedX: Double, seedY: Double): DoubleArray?

    external fun fit(raw: DoubleArray, options: DoubleArray): DoubleArray?

    external fun estimate(
        meta: DoubleArray, length: Double, coinDistance: Double, thickness: Double, noise: Double, calibrated: Boolean,
    ): Double

    external fun writeDxf(sketch: DoubleArray, features: DoubleArray, path: String): Boolean

    /**
     * Birden çok fotoğraftan tek parça (photo_views.cpp). Döner parçada 1: yandan, 0: uçtan görünüş.
     * Dizilerin düzeni photo_vision_jni.cpp içinde anlatılmıştır; çözümü [MultiMeasure] yapar.
     */
    external fun fuse(turned: Boolean, raws: Array<DoubleArray?>, metas: Array<DoubleArray?>, options: DoubleArray): DoubleArray?
}
