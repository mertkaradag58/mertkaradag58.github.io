package com.mertkaradag.stepviewer.photocad

import android.Manifest
import android.content.Intent
import android.content.pm.PackageManager
import android.content.res.ColorStateList
import android.graphics.Typeface
import android.graphics.drawable.GradientDrawable
import android.hardware.Sensor
import android.hardware.SensorEvent
import android.hardware.SensorEventListener
import android.hardware.SensorManager
import android.hardware.camera2.CameraCharacteristics
import android.net.Uri
import android.os.Bundle
import android.os.SystemClock
import android.provider.Settings
import android.util.Size
import android.view.Gravity
import android.view.MotionEvent
import android.view.Surface
import android.view.View
import android.view.WindowManager
import android.widget.FrameLayout
import android.widget.HorizontalScrollView
import android.widget.ImageButton
import android.widget.LinearLayout
import android.widget.TextView
import android.widget.Toast
import androidx.activity.result.contract.ActivityResultContracts
import androidx.annotation.OptIn
import androidx.appcompat.app.AppCompatActivity
import androidx.camera.camera2.interop.Camera2CameraInfo
import androidx.camera.camera2.interop.ExperimentalCamera2Interop
import androidx.camera.core.Camera
import androidx.camera.core.CameraSelector
import androidx.camera.core.FocusMeteringAction
import androidx.camera.core.ImageAnalysis
import androidx.camera.core.ImageCapture
import androidx.camera.core.ImageCaptureException
import androidx.camera.core.ImageProxy
import androidx.camera.core.Preview
import androidx.camera.core.resolutionselector.AspectRatioStrategy
import androidx.camera.core.resolutionselector.ResolutionSelector
import androidx.camera.core.resolutionselector.ResolutionStrategy
import androidx.camera.lifecycle.ProcessCameraProvider
import androidx.camera.view.PreviewView
import androidx.core.content.ContextCompat
import androidx.core.view.ViewCompat
import androidx.core.view.WindowCompat
import androidx.core.view.WindowInsetsCompat
import androidx.core.view.updatePadding
import com.google.android.material.button.MaterialButton
import com.google.android.material.dialog.MaterialAlertDialogBuilder
import com.mertkaradag.stepviewer.R
import java.io.File
import java.util.concurrent.Executors
import kotlin.math.abs
import kotlin.math.acos
import kotlin.math.hypot
import kotlin.math.max
import kotlin.math.min
import kotlin.math.roundToInt
import kotlin.math.sqrt

/**
 * Para ile ölçülü çekim. Kullanıcı parçayı ve parayı aynı zemine koyar, parayı ekrandaki daireye
 * getirir; para yerinde, telefon düz ve sabitse fotoğraf kendiliğinden çekilir. Daire yalnız
 * kılavuzdur: ölçü, fotoğraftaki paranın gerçek kenarından hesaplanır.
 */
class CoinCameraActivity : AppCompatActivity(), SensorEventListener {

    private class Live(
        val found: Boolean, val x: Float, val y: Float, val r: Float, val coverage: Float,
        val brightness: Float, val clipped: Float,
    )

    private lateinit var preview: PreviewView
    private lateinit var overlay: GuideOverlay
    private lateinit var title: TextView
    private lateinit var subtitle: TextView
    private lateinit var shutter: ShutterButton
    private lateinit var coinChip: MaterialButton
    private lateinit var autoButton: MaterialButton
    private lateinit var torchButton: ImageButton
    private val sizeChips = ArrayList<MaterialButton>()

    private val analysisExecutor = Executors.newSingleThreadExecutor()
    private var camera: Camera? = null
    private var capture: ImageCapture? = null
    private var focal = 0.0 // uzun kenara oranı
    private var torch = false

    private var choice: Coins.Choice? = null
    private var sizeClass = 0
    private var auto = true
    private var busy = false
    /** Birden çok fotoğraflı parçada çekilen görünüşün projesi ve sırası; -1: tek fotoğraf. */
    private var slotProject: PhotoCadProject? = null
    private var slot = -1

    /** Çözümleme iş parçacığının okuduğu kılavuz (x, y, r; oran). */
    @Volatile private var guide = floatArrayOf(0.18f, 0.16f, 0.06f)
    private var live: Live? = null
    private var liveAt = 0L
    private var lastX = 0f
    private var lastY = 0f
    private var stableSince = 0L

    private lateinit var sensors: SensorManager
    private var gravity: Sensor? = null
    private val up = FloatArray(3)
    private var upKnown = false
    private class UpSample(val t: Long, val x: Float, val y: Float, val z: Float)
    private val upLog = ArrayDeque<UpSample>()

    private fun dp(v: Int) = (v * resources.displayMetrics.density).roundToInt()

    private val permission = registerForActivityResult(ActivityResultContracts.RequestPermission()) { ok ->
        if (ok) startCamera() else showPermissionHelp()
    }
    private val pickImage = registerForActivityResult(ActivityResultContracts.GetContent()) { uri ->
        uri?.let { useGallery(it) }
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)
        slot = intent.getIntExtra(EXTRA_SLOT, -1)
        if (slot >= 0) {
            slotProject = intent.getStringExtra(PhotoCadActivity.EXTRA_PROJECT)?.let { PhotoCadProject.load(File(PhotoCadProject.root(this), it)) }
            if (slotProject == null) { finish(); return }
        }
        val p = getSharedPreferences("coin", MODE_PRIVATE)
        sizeClass = p.getInt("size", 0).coerceIn(0, 2)
        auto = p.getBoolean("auto", true)
        choice = Coins.saved(this)
        sensors = getSystemService(SENSOR_SERVICE) as SensorManager
        gravity = sensors.getDefaultSensor(Sensor.TYPE_GRAVITY) ?: sensors.getDefaultSensor(Sensor.TYPE_ACCELEROMETER)
        buildUi()
        overlay.step = intent.getStringExtra(EXTRA_STEP) ?: ""
        applyChoice()
        if (ContextCompat.checkSelfPermission(this, Manifest.permission.CAMERA) == PackageManager.PERMISSION_GRANTED) startCamera()
        else permission.launch(Manifest.permission.CAMERA)
        // İlk kullanım: önce kısa rehber, sonra mutlaka para seçimi
        if (!p.getBoolean("guide", false)) {
            p.edit().putBoolean("guide", true).apply()
            CoinGuide.show(this) { if (choice == null) pickCoin() }
        } else if (choice == null) {
            pickCoin()
        }
    }

    override fun onResume() {
        super.onResume()
        busy = false
        stableSince = 0
        gravity?.let { sensors.registerListener(this, it, SensorManager.SENSOR_DELAY_GAME) }
    }

    override fun onPause() {
        sensors.unregisterListener(this)
        super.onPause()
    }

    override fun onDestroy() {
        analysisExecutor.shutdown()
        super.onDestroy()
    }

    // -- Arayüz ---------------------------------------------------------------------

    private fun buildUi() {
        val dark = 0xFF12161F.toInt()
        val root = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL; setBackgroundColor(dark) }

        val top = LinearLayout(this).apply {
            gravity = Gravity.CENTER_VERTICAL
            setPadding(dp(4), dp(6), dp(4), dp(8))
        }
        top.addView(iconButton(R.drawable.ic_close, R.string.pc_cancel) { finish() })
        val texts = LinearLayout(this).apply { orientation = LinearLayout.VERTICAL; setPadding(dp(6), 0, dp(6), 0) }
        title = TextView(this).apply { setTextColor(-1); textSize = 17f; setTypeface(typeface, Typeface.BOLD) }
        subtitle = TextView(this).apply { setTextColor(0xFFDFE4EC.toInt()); textSize = 13f; minLines = 2 }
        texts.addView(title); texts.addView(subtitle)
        top.addView(texts, LinearLayout.LayoutParams(0, -2, 1f))
        torchButton = iconButton(R.drawable.ic_sun, R.string.cm_torch) { toggleTorch() }
        top.addView(torchButton)
        top.addView(iconButton(R.drawable.ic_info, R.string.pc_menu_help) { CoinGuide.show(this) {} })
        root.addView(top)

        preview = PreviewView(this).apply { scaleType = PreviewView.ScaleType.FIT_CENTER }
        overlay = GuideOverlay(this)
        val frame = PhotoFrame(this).apply {
            addView(preview, FrameLayout.LayoutParams(-1, -1))
            addView(this@CoinCameraActivity.overlay, FrameLayout.LayoutParams(-1, -1))
        }
        overlay.setOnTouchListener { v, e ->
            if (e.actionMasked == MotionEvent.ACTION_UP) { v.performClick(); focusAt(e.x, e.y) }
            true
        }
        root.addView(FrameLayout(this).apply {
            addView(frame, FrameLayout.LayoutParams(-1, -1, Gravity.CENTER))
        }, LinearLayout.LayoutParams(-1, 0, 1f))

        val chips = LinearLayout(this).apply { gravity = Gravity.CENTER_VERTICAL; setPadding(dp(12), dp(10), dp(12), 0) }
        coinChip = chip("") { pickCoin() }
        chips.addView(coinChip)
        listOf(R.string.cm_size_s, R.string.cm_size_m, R.string.cm_size_l).forEachIndexed { i, res ->
            chips.addView(chip(getString(res)) { setSize(i) }.also { sizeChips.add(it) })
        }
        root.addView(HorizontalScrollView(this).apply { isHorizontalScrollBarEnabled = false; addView(chips) })

        val bar = FrameLayout(this).apply { setPadding(dp(16), dp(8), dp(16), dp(12)) }
        // Çok fotoğraflı ölçmede telefonun çekim anındaki eğimi şart: galeri fotoğrafında bu bilgi yok
        if (slot < 0) bar.addView(textButton(getString(R.string.pc_gallery)) {
            if (choice == null) pickCoin() else pickImage.launch("image/*")
        }, FrameLayout.LayoutParams(-2, -2, Gravity.START or Gravity.CENTER_VERTICAL))
        shutter = ShutterButton(this).apply {
            contentDescription = getString(R.string.pc_camera)
            setOnClickListener { shoot() }
        }
        bar.addView(shutter, FrameLayout.LayoutParams(dp(76), dp(76), Gravity.CENTER))
        autoButton = textButton("") {
            auto = !auto
            getSharedPreferences("coin", MODE_PRIVATE).edit().putBoolean("auto", auto).apply()
            stableSince = 0
            refreshAuto()
        }
        bar.addView(autoButton, FrameLayout.LayoutParams(-2, -2, Gravity.END or Gravity.CENTER_VERTICAL))
        root.addView(bar)
        refreshAuto()

        ViewCompat.setOnApplyWindowInsetsListener(root) { v, insets ->
            val bars = insets.getInsets(WindowInsetsCompat.Type.systemBars() or WindowInsetsCompat.Type.displayCutout())
            v.updatePadding(left = bars.left, top = bars.top, right = bars.right, bottom = bars.bottom)
            insets
        }
        WindowCompat.setDecorFitsSystemWindows(window, false)
        setContentView(root)
        WindowCompat.getInsetsController(window, root).apply {
            isAppearanceLightStatusBars = false; isAppearanceLightNavigationBars = false
        }
        setText(R.string.cm_place_title, R.string.cm_place_note)
    }

    private fun iconButton(icon: Int, desc: Int, onClick: () -> Unit) = ImageButton(this).apply {
        setImageResource(icon)
        imageTintList = ColorStateList.valueOf(-1)
        background = null
        contentDescription = getString(desc)
        setOnClickListener { onClick() }
        layoutParams = LinearLayout.LayoutParams(dp(48), dp(48))
    }

    private fun chip(text: String, onClick: () -> Unit) = MaterialButton(
        this, null, com.google.android.material.R.attr.materialButtonOutlinedStyle,
    ).apply {
        this.text = text
        isAllCaps = false; minWidth = 0; minimumWidth = 0; textSize = 13f
        setPadding(dp(14), 0, dp(14), 0)
        setOnClickListener { onClick() }
        layoutParams = LinearLayout.LayoutParams(-2, dp(48)).apply { marginEnd = dp(8) }
    }

    private fun textButton(text: String, onClick: () -> Unit) = MaterialButton(
        this, null, com.google.android.material.R.attr.borderlessButtonStyle,
    ).apply {
        this.text = text; isAllCaps = false; setTextColor(-1); textSize = 14f
        setOnClickListener { onClick() }
    }

    private fun tint(b: MaterialButton, on: Boolean) {
        val accent = getColor(R.color.accent)
        b.backgroundTintList = ColorStateList.valueOf(if (on) accent else 0)
        b.strokeColor = ColorStateList.valueOf(if (on) accent else 0xFF6B7588.toInt())
        b.setTextColor(-1)
    }

    private fun refreshAuto() {
        autoButton.setText(if (auto) R.string.cm_auto_on else R.string.cm_auto_off)
        autoButton.setTextColor(if (auto) 0xFF2FD27A.toInt() else 0xFFAEB6C4.toInt())
    }

    private fun setText(t: Int, s: Int) {
        val a = getString(t); val b = getString(s)
        if (title.text.toString() != a) title.text = a
        if (subtitle.text.toString() != b) subtitle.text = b
    }

    // -- Para ve parça büyüklüğü -------------------------------------------------------

    private fun pickCoin() = CoinPicker(this) { choice = it; applyChoice() }.show()

    private fun setSize(i: Int) {
        sizeClass = i
        getSharedPreferences("coin", MODE_PRIVATE).edit().putInt("size", i).apply()
        applyChoice()
    }

    private fun applyChoice() {
        val c = choice
        coinChip.text = if (c == null) getString(R.string.cm_choose_coin) else
            (Coins.flag(c.country) + " " + c.coin.label + " ▾").trim()
        tint(coinChip, true)
        sizeChips.forEachIndexed { i, b -> tint(b, i == sizeClass) }
        overlay.coinLabel = c?.coin?.label ?: ""
        // Dairenin büyüklüğü telefonun parçaya uzaklığını ayarlar: kısa kenar FIELD_MM görür
        overlay.gr = ((c?.coin?.diameter ?: 26.0) / 2 / FIELD_MM[sizeClass]).toFloat()
        guide = floatArrayOf(overlay.gx, overlay.gy, overlay.gr)
        stableSince = 0
    }

    // -- Kamera ------------------------------------------------------------------------

    private fun displayRotation(): Int = overlay.display?.rotation ?: Surface.ROTATION_0

    private fun startCamera() {
        val future = ProcessCameraProvider.getInstance(this)
        future.addListener({
            if (isDestroyed) return@addListener
            try {
                bind(future.get())
            } catch (e: Exception) {
                Toast.makeText(this, R.string.cm_camera_failed, Toast.LENGTH_LONG).show()
            }
        }, ContextCompat.getMainExecutor(this))
    }

    private fun selector(w: Int, h: Int, rule: Int) = ResolutionSelector.Builder()
        .setAspectRatioStrategy(AspectRatioStrategy.RATIO_4_3_FALLBACK_AUTO_STRATEGY)
        .setResolutionStrategy(ResolutionStrategy(Size(w, h), rule))
        .build()

    private fun bind(provider: ProcessCameraProvider) {
        val rotation = displayRotation()
        val pv = Preview.Builder()
            .setTargetRotation(rotation)
            .setResolutionSelector(selector(1600, 1200, ResolutionStrategy.FALLBACK_RULE_CLOSEST_HIGHER_THEN_LOWER))
            .build().also { it.setSurfaceProvider(preview.surfaceProvider) }
        val cap = ImageCapture.Builder()
            .setTargetRotation(rotation)
            .setCaptureMode(ImageCapture.CAPTURE_MODE_MAXIMIZE_QUALITY)
            .setJpegQuality(95)
            .setResolutionSelector(selector(4000, 3000, ResolutionStrategy.FALLBACK_RULE_CLOSEST_LOWER_THEN_HIGHER))
            .build()
        val an = ImageAnalysis.Builder()
            .setTargetRotation(rotation)
            .setBackpressureStrategy(ImageAnalysis.STRATEGY_KEEP_ONLY_LATEST)
            .setResolutionSelector(selector(1280, 960, ResolutionStrategy.FALLBACK_RULE_CLOSEST_HIGHER_THEN_LOWER))
            .build().also { it.setAnalyzer(analysisExecutor) { p -> p.use { analyze(it) } } }
        provider.unbindAll()
        val cam = provider.bindToLifecycle(this, CameraSelector.DEFAULT_BACK_CAMERA, pv, cap, an)
        camera = cam
        capture = cap
        focal = readFocal(cam)
        torchButton.visibility = if (cam.cameraInfo.hasFlashUnit()) View.VISIBLE else View.GONE
    }

    /** Odak uzaklığının fotoğrafın uzun kenarına oranı; okunamazsa 0. */
    @OptIn(ExperimentalCamera2Interop::class)
    private fun readFocal(cam: Camera): Double = try {
        val info = Camera2CameraInfo.from(cam.cameraInfo)
        val f = info.getCameraCharacteristic(CameraCharacteristics.LENS_INFO_AVAILABLE_FOCAL_LENGTHS)?.firstOrNull()
        val s = info.getCameraCharacteristic(CameraCharacteristics.SENSOR_INFO_PHYSICAL_SIZE)
        val v = if (f != null && s != null) f.toDouble() / max(s.width, s.height) else 0.0
        if (v in 0.5..1.3) v else 0.0
    } catch (_: Exception) { 0.0 }

    private fun toggleTorch() {
        torch = !torch
        camera?.cameraControl?.enableTorch(torch)
        torchButton.imageTintList = ColorStateList.valueOf(if (torch) 0xFFFFB020.toInt() else -1)
    }

    private fun focusAt(x: Float, y: Float) {
        val point = preview.meteringPointFactory.createPoint(x, y)
        camera?.cameraControl?.startFocusAndMetering(FocusMeteringAction.Builder(point).build())
    }

    /** Canlı karede parayı arar (yalnız parlaklık düzlemi). */
    private fun analyze(p: ImageProxy) {
        val rot = p.imageInfo.rotationDegrees
        val w = p.width; val h = p.height
        val turned = rot % 180 != 0
        val uw = if (turned) h else w; val uh = if (turned) w else h
        val g = guide
        val ux = g[0] * uw; val uy = g[1] * uh; val s = min(uw, uh)
        // Dik duran görüntü -> algılayıcı satır / sütunu
        val sx: Float; val sy: Float
        when (rot) {
            90 -> { sx = uy; sy = h - 1 - ux }
            180 -> { sx = w - 1 - ux; sy = h - 1 - uy }
            270 -> { sx = w - 1 - uy; sy = ux }
            else -> { sx = ux; sy = uy }
        }
        val plane = p.planes[0]
        val r = VisionNative.findCoin(plane.buffer, w, h, plane.rowStride, sx.toDouble(), sy.toDouble(), (g[2] * s).toDouble())
        val fx = r[1].toFloat(); val fy = r[2].toFloat()
        val x: Float; val y: Float
        when (rot) {
            90 -> { x = h - 1 - fy; y = fx }
            180 -> { x = w - 1 - fx; y = h - 1 - fy }
            270 -> { x = fy; y = w - 1 - fx }
            else -> { x = fx; y = fy }
        }
        val res = Live(r[0] > 0.5, x / uw, y / uh, ((r[3] + r[4]) / 2 / s).toFloat(), r[5].toFloat(), r[8].toFloat(), r[9].toFloat())
        runOnUiThread { onLive(res) }
    }

    private fun onLive(l: Live) {
        if (isDestroyed || busy) return
        live = l
        liveAt = SystemClock.elapsedRealtime()
        overlay.found = if (l.found) floatArrayOf(l.x, l.y, l.r) else null
        val moved = hypot(l.x - lastX, l.y - lastY)
        lastX = l.x; lastY = l.y
        val ready = judge(l)
        overlay.ready = ready
        shutter.ready = ready
        val now = SystemClock.elapsedRealtime()
        if (!ready || moved > 0.012f) stableSince = 0
        else if (stableSince == 0L) stableSince = now
        overlay.progress = if (auto && stableSince > 0) ((now - stableSince) / HOLD_MS.toFloat()).coerceIn(0f, 1f) else 0f
        overlay.invalidate()
        if (auto && stableSince > 0 && now - stableSince >= HOLD_MS) shoot()
    }

    /** Eksik olanı söyler; hepsi tamamsa true. */
    private fun judge(l: Live): Boolean {
        val g = guide
        val aspect = overlay.height.toFloat() / max(1, overlay.width)
        val dist = hypot(l.x - g[0], (l.y - g[1]) * aspect) * overlay.width / max(1, min(overlay.width, overlay.height))
        val ratio = l.r / g[2]
        return when {
            choice == null -> { setText(R.string.cm_choose_coin, R.string.cm_choose_coin_note); false }
            l.brightness < 75 -> { setText(R.string.cm_dark_title, R.string.cm_dark_note); false }
            !l.found || l.coverage < 0.55f || dist > 1.2f * g[2] -> { setText(R.string.cm_place_title, R.string.cm_place_note); false }
            ratio < 0.84f -> { setText(R.string.cm_closer, R.string.cm_ring_note); false }
            ratio > 1.19f -> { setText(R.string.cm_farther, R.string.cm_ring_note); false }
            dist > 0.45f * g[2] -> { setText(R.string.cm_place_title, R.string.cm_ring_note); false }
            upKnown && overlay.tiltDeg > TILT_OK -> { setText(R.string.cm_level_title, R.string.cm_level_note); false }
            else -> { setText(R.string.cm_ready_title, if (auto) R.string.cm_ready_auto else R.string.cm_ready_manual); true }
        }
    }

    // -- Eğim ---------------------------------------------------------------------------

    override fun onAccuracyChanged(sensor: Sensor?, accuracy: Int) {}

    override fun onSensorChanged(e: SensorEvent) {
        val a = e.values
        val (x, y) = when (displayRotation()) {
            Surface.ROTATION_90 -> -a[1] to a[0]
            Surface.ROTATION_180 -> -a[0] to -a[1]
            Surface.ROTATION_270 -> a[1] to -a[0]
            else -> a[0] to a[1]
        }
        val z = a[2]
        val n = sqrt(x * x + y * y + z * z)
        if (n < 1f) return
        val k = if (upKnown) 0.25f else 1f
        up[0] += k * (x / n - up[0]); up[1] += k * (y / n - up[1]); up[2] += k * (z / n - up[2])
        upKnown = true
        val now = SystemClock.elapsedRealtime()
        upLog.addLast(UpSample(now, x / n, y / n, z / n))
        while (upLog.size > 200) upLog.removeFirst()
        overlay.tiltKnown = true
        overlay.tiltX = up[0]; overlay.tiltY = up[1]
        overlay.tiltDeg = Math.toDegrees(acos(up[2].coerceIn(-1f, 1f)).toDouble()).toFloat()
        if (now - liveAt > 100) overlay.invalidate()
    }

    /** Çekim anındaki yukarı yönü (birim vektör). */
    private fun upAt(from: Long, to: Long): DoubleArray? {
        if (!upKnown) return null
        val s = upLog.filter { it.t in from..to }.ifEmpty { upLog.toList().takeLast(6) }
        val x = s.sumOf { it.x.toDouble() }; val y = s.sumOf { it.y.toDouble() }; val z = s.sumOf { it.z.toDouble() }
        val n = sqrt(x * x + y * y + z * z)
        // Telefon yere bakmıyorsa (ör. duvardaki parça) eğim bilinmiyor sayılır
        return if (n > 0 && z / n > 0.6) doubleArrayOf(x / n, y / n, z / n) else null
    }

    // -- Çekim ----------------------------------------------------------------------------

    private fun shoot() {
        val cap = capture ?: return
        val c = choice
        if (busy) return
        if (c == null) { pickCoin(); return }
        if (slot >= 0 && upKnown && overlay.tiltDeg > TILT_MAX) {
            Toast.makeText(this, getString(R.string.cm_level_title) + "\n" + getString(R.string.cm_level_note), Toast.LENGTH_LONG).show()
            return
        }
        busy = true
        setText(R.string.cm_shooting, R.string.cm_shooting_note)
        shutter.ready = false
        val project = slotProject ?: PhotoCadProject.create(this)
        val file = shotFile(project)
        val t0 = SystemClock.elapsedRealtime()
        val l = live?.takeIf { it.found && t0 - liveAt < 600 }
        val g = guide
        // Canlı bulunan para, kılavuz daireden daha iyi başlangıç
        val hint = if (l != null && abs(l.r / g[2] - 1) < 0.6f) doubleArrayOf(l.x.toDouble(), l.y.toDouble(), l.r.toDouble())
        else doubleArrayOf(g[0].toDouble(), g[1].toDouble(), g[2].toDouble())
        cap.takePicture(
            ImageCapture.OutputFileOptions.Builder(file).build(), ContextCompat.getMainExecutor(this),
            object : ImageCapture.OnImageSavedCallback {
                override fun onImageSaved(out: ImageCapture.OutputFileResults) {
                    openReview(project, hint, upAt(t0, t0 + 500), focal)
                }
                override fun onError(e: ImageCaptureException) {
                    discard(project)
                    busy = false
                    Toast.makeText(this@CoinCameraActivity, R.string.cm_shot_failed, Toast.LENGTH_LONG).show()
                }
            },
        )
    }

    private fun useGallery(uri: Uri) {
        val project = slotProject ?: PhotoCadProject.create(this)
        try {
            val f = shotFile(project)
            contentResolver.openInputStream(uri)!!.use { i -> f.outputStream().use { i.copyTo(it) } }
        } catch (_: Exception) {
            discard(project)
            Toast.makeText(this, R.string.pc_image_failed, Toast.LENGTH_LONG).show()
            return
        }
        openReview(project, null, null, 0.0)
    }

    /** Çok fotoğraflı parçada her görünüş kendi klasöründe: v0, v1, v2. Yeni çekim öncekinin yerine geçer. */
    private fun shotFile(project: PhotoCadProject): File =
        if (slot < 0) File(project.dir, "photo.jpg") else File(MultiMeasure.dir(project, slot).apply { mkdirs() }, "photo.jpg")

    private fun discard(project: PhotoCadProject) {
        if (slot < 0) project.dir.deleteRecursively()
    }

    private fun openReview(project: PhotoCadProject, hint: DoubleArray?, up: DoubleArray?, focal: Double) {
        val c = choice ?: return
        if (slot >= 0) {
            Measurement(project, MultiMeasure.dir(project, slot)).apply {
                setCoin(c)
                this.hint = hint; this.up = up; this.focal = focal
                rectFile.delete()
                save()
            }
            setResult(RESULT_OK)
            finish()
            return
        }
        val m = Measurement(project)
        project.mode = PhotoCadNative.MODE_COIN
        project.name = getString(R.string.cm_default_name)
        m.setCoin(c)
        m.hint = hint
        m.up = up
        m.focal = focal
        m.save()
        startActivity(Intent(this, MeasureActivity::class.java)
            .putExtra(PhotoCadActivity.EXTRA_PROJECT, project.id)
            .addFlags(Intent.FLAG_ACTIVITY_FORWARD_RESULT))
        finish()
    }

    private fun showPermissionHelp() {
        val d = MaterialAlertDialogBuilder(this)
            .setMessage(R.string.pc_camera_denied)
            .setPositiveButton(R.string.cm_open_settings) { _, _ ->
                startActivity(Intent(Settings.ACTION_APPLICATION_DETAILS_SETTINGS, Uri.fromParts("package", packageName, null)))
                finish()
            }
            .setNegativeButton(R.string.pc_cancel) { _, _ -> finish() }
            .setCancelable(false)
        if (slot < 0) d.setNeutralButton(R.string.pc_gallery) { _, _ -> if (choice == null) pickCoin() else pickImage.launch("image/*") }
        d.show()
    }

    /** Fotoğraf karesiyle aynı oranda (dikey 3:4, yatay 4:3) alan. */
    private class PhotoFrame(ctx: android.content.Context) : FrameLayout(ctx) {
        override fun onMeasure(ws: Int, hs: Int) {
            var w = MeasureSpec.getSize(ws); var h = MeasureSpec.getSize(hs)
            val portrait = resources.configuration.orientation != android.content.res.Configuration.ORIENTATION_LANDSCAPE
            val ratio = if (portrait) 3f / 4 else 4f / 3
            if (w > h * ratio) w = (h * ratio).toInt() else h = (w / ratio).toInt()
            super.onMeasure(MeasureSpec.makeMeasureSpec(w, MeasureSpec.EXACTLY), MeasureSpec.makeMeasureSpec(h, MeasureSpec.EXACTLY))
        }
    }

    /** Yuvarlak deklanşör; hazırken yeşil. */
    private class ShutterButton(ctx: android.content.Context) : View(ctx) {
        var ready = false
            set(v) { if (field != v) { field = v; inner.setColor(if (v) 0xFF2FAE62.toInt() else 0xFF7B8494.toInt()) } }
        private val d = ctx.resources.displayMetrics.density
        private val inner = GradientDrawable().apply { shape = GradientDrawable.OVAL; setColor(0xFF7B8494.toInt()) }
        private val outer = GradientDrawable().apply { shape = GradientDrawable.OVAL; setStroke((4 * d).toInt(), -1); setColor(0) }
        init {
            val i = (9 * d).toInt()
            background = android.graphics.drawable.LayerDrawable(arrayOf(outer, inner)).apply { setLayerInset(1, i, i, i, i) }
            isClickable = true; isFocusable = true
        }
    }

    companion object {
        /** Fotoğrafın kısa kenarının gördüğü genişlik (mm): küçük / orta / büyük parça. */
        val FIELD_MM = doubleArrayOf(210.0, 320.0, 470.0)
        const val TILT_OK = 4.5f
        /** Çok fotoğraflı ölçmede bundan eğik çekime izin verilmez. */
        const val TILT_MAX = 12f
        const val EXTRA_SLOT = "slot"
        const val EXTRA_STEP = "step"
        private const val HOLD_MS = 900L
    }
}
