package com.phonewebcam

import android.Manifest
import android.content.Context
import android.content.pm.PackageManager
import android.content.res.Configuration
import android.hardware.camera2.CaptureRequest
import android.hardware.display.DisplayManager
import android.os.Build
import android.os.Bundle
import android.os.PowerManager
import android.os.Handler
import android.os.Looper
import android.util.Log
import android.util.Range
import android.util.Size
import android.view.View
import android.view.WindowManager
import android.widget.Button
import android.widget.TextView
import android.widget.Toast
import androidx.activity.ComponentActivity
import androidx.activity.result.contract.ActivityResultContracts
import androidx.camera.camera2.interop.Camera2Interop
import androidx.camera.camera2.interop.ExperimentalCamera2Interop
import androidx.camera.core.AspectRatio
import androidx.camera.core.Camera
import androidx.camera.core.CameraSelector
import androidx.camera.core.ImageAnalysis
import androidx.camera.core.Preview
import androidx.camera.core.SurfaceRequest
import androidx.camera.core.UseCase
import androidx.camera.core.resolutionselector.AspectRatioStrategy
import androidx.camera.core.resolutionselector.ResolutionSelector
import androidx.camera.core.resolutionselector.ResolutionStrategy
import androidx.camera.lifecycle.ProcessCameraProvider
import androidx.camera.view.PreviewView
import androidx.core.content.ContextCompat
import java.net.Inet4Address
import java.net.NetworkInterface
import java.util.concurrent.ExecutorService
import java.util.concurrent.Executors

class MainActivity : ComponentActivity(), StreamServer.Listener {

    private data class ResolutionOption(val label: String, val size: Size, val aspect: Int)

    private val resolutions = listOf(
        ResolutionOption("480p", Size(640, 480), AspectRatio.RATIO_4_3),
        ResolutionOption("720p", Size(1280, 720), AspectRatio.RATIO_16_9),
        ResolutionOption("1080p", Size(1920, 1080), AspectRatio.RATIO_16_9),
    )
    private val qualities = listOf(60, 75, 85, 95)
    private val fpsOptions = listOf(15, 24, 30)
    private val codecNames = listOf("H.264", "JPEG")

    private lateinit var previewView: PreviewView
    private lateinit var addressText: TextView
    private lateinit var statusText: TextView
    private lateinit var resolutionButton: Button
    private lateinit var qualityButton: Button
    private lateinit var fpsButton: Button
    private lateinit var codecButton: Button
    private lateinit var torchButton: Button
    private lateinit var blackout: View
    private lateinit var topPanel: View
    private lateinit var streamingNotice: View

    private val server = StreamServer(PORT)
    private val encoder = JpegEncoder()
    private lateinit var analysisExecutor: ExecutorService
    private val mainHandler = Handler(Looper.getMainLooper())

    private var cameraProvider: ProcessCameraProvider? = null
    private var camera: Camera? = null
    private var preview: Preview? = null
    private var analysis: ImageAnalysis? = null

    private var lensFacing = CameraSelector.LENS_FACING_BACK
    private var resolutionIndex = 1
    private var qualityIndex = 1
    private var fpsIndex = 2
    @Volatile private var maxFps = 30
    @Volatile private var thermalThrottled = false
    private var lastSentNs = 0L
    private var blackoutOn = false

    // H.264 por Surface (h264 y h264Generation se usan solo en el hilo principal)
    @Volatile private var useH264 = true
    private var h264: H264Encoder? = null
    private var h264Generation = -1
    @Volatile private var waitingKeyFrame = true
    @Volatile private var currentRotation = 0
    @Volatile private var currentFlags = 0
    @Volatile private var jpegQuality = 75
    @Volatile private var isFront = false
    private var torchOn = false
    @Volatile private var clientAddress: String? = null
    private var lastFrames = 0L

    private val prefs by lazy { getSharedPreferences("settings", Context.MODE_PRIVATE) }

    private val permissionLauncher =
        registerForActivityResult(ActivityResultContracts.RequestPermission()) { granted ->
            if (granted) startCamera()
            else {
                Toast.makeText(this, R.string.no_permission, Toast.LENGTH_LONG).show()
                statusText.text = getString(R.string.no_permission)
            }
        }

    private val displayListener = object : DisplayManager.DisplayListener {
        override fun onDisplayAdded(displayId: Int) {}
        override fun onDisplayRemoved(displayId: Int) {}
        override fun onDisplayChanged(displayId: Int) = updateTargetRotation()
    }

    private val statsRunnable = object : Runnable {
        override fun run() {
            val frames = server.framesSent
            val fps = frames - lastFrames
            lastFrames = frames
            val addr = clientAddress
            statusText.text = if (addr != null) {
                "PC conectada ($addr) · $fps fps · ${resolutions[resolutionIndex].label}" +
                    if (thermalThrottled) "\n⚠ Celular caliente: limitado a $THERMAL_FPS fps" else ""
            } else {
                getString(R.string.waiting)
            }
            addressText.text = buildAddressText()
            mainHandler.postDelayed(this, 1000)
        }
    }

    override fun onCreate(savedInstanceState: Bundle?) {
        super.onCreate(savedInstanceState)
        setContentView(R.layout.activity_main)
        window.addFlags(WindowManager.LayoutParams.FLAG_KEEP_SCREEN_ON)

        previewView = findViewById(R.id.preview)
        addressText = findViewById(R.id.addressText)
        statusText = findViewById(R.id.statusText)
        resolutionButton = findViewById(R.id.resolutionButton)
        qualityButton = findViewById(R.id.qualityButton)
        fpsButton = findViewById(R.id.fpsButton)
        codecButton = findViewById(R.id.codecButton)
        torchButton = findViewById(R.id.torchButton)
        blackout = findViewById(R.id.blackout)
        topPanel = findViewById(R.id.topPanel)
        streamingNotice = findViewById(R.id.streamingNotice)

        lensFacing = prefs.getInt("lens", CameraSelector.LENS_FACING_BACK)
        resolutionIndex = prefs.getInt("resolution", 1).coerceIn(0, resolutions.lastIndex)
        qualityIndex = prefs.getInt("quality", 1).coerceIn(0, qualities.lastIndex)
        jpegQuality = qualities[qualityIndex]
        fpsIndex = prefs.getInt("fps", 2).coerceIn(0, fpsOptions.lastIndex)
        maxFps = fpsOptions[fpsIndex]
        useH264 = prefs.getBoolean("h264", true)
        updateButtons()

        findViewById<Button>(R.id.switchButton).setOnClickListener {
            lensFacing = if (lensFacing == CameraSelector.LENS_FACING_BACK)
                CameraSelector.LENS_FACING_FRONT else CameraSelector.LENS_FACING_BACK
            torchOn = false
            savePrefs()
            bindCamera()
        }
        resolutionButton.setOnClickListener {
            resolutionIndex = (resolutionIndex + 1) % resolutions.size
            savePrefs()
            updateButtons()
            bindCamera()
        }
        qualityButton.setOnClickListener {
            qualityIndex = (qualityIndex + 1) % qualities.size
            jpegQuality = qualities[qualityIndex]
            savePrefs()
            updateButtons()
        }
        fpsButton.setOnClickListener {
            fpsIndex = (fpsIndex + 1) % fpsOptions.size
            maxFps = fpsOptions[fpsIndex]
            savePrefs()
            updateButtons()
            bindCamera()
        }
        codecButton.setOnClickListener {
            useH264 = !useH264
            savePrefs()
            updateButtons()
            bindCamera()
        }
        torchButton.setOnClickListener {
            val cam = camera ?: return@setOnClickListener
            if (!cam.cameraInfo.hasFlashUnit()) {
                Toast.makeText(this, "Esta cámara no tiene flash", Toast.LENGTH_SHORT).show()
                return@setOnClickListener
            }
            torchOn = !torchOn
            cam.cameraControl.enableTorch(torchOn)
            updateButtons()
        }
        findViewById<Button>(R.id.blackoutButton).setOnClickListener { setBlackout(true) }
        blackout.setOnClickListener { setBlackout(false) }

        analysisExecutor = Executors.newSingleThreadExecutor()
        server.listener = this
        server.start()

        (getSystemService(Context.DISPLAY_SERVICE) as DisplayManager)
            .registerDisplayListener(displayListener, mainHandler)
        registerThermalListener()

        if (ContextCompat.checkSelfPermission(this, Manifest.permission.CAMERA) == PackageManager.PERMISSION_GRANTED) {
            startCamera()
        } else {
            permissionLauncher.launch(Manifest.permission.CAMERA)
        }
    }

    override fun onResume() {
        super.onResume()
        mainHandler.post(statsRunnable)
    }

    override fun onPause() {
        super.onPause()
        mainHandler.removeCallbacks(statsRunnable)
    }

    override fun onDestroy() {
        super.onDestroy()
        (getSystemService(Context.DISPLAY_SERVICE) as DisplayManager).unregisterDisplayListener(displayListener)
        unregisterThermalListener()
        server.listener = null
        server.stop()
        analysisExecutor.shutdown()
    }

    override fun onConfigurationChanged(newConfig: Configuration) {
        super.onConfigurationChanged(newConfig)
        updateTargetRotation()
    }

    override fun onClientChanged(address: String?) {
        clientAddress = address
        mainHandler.post {
            if (address != null) Toast.makeText(this, "PC conectada", Toast.LENGTH_SHORT).show()
            onStreamingStateChanged()
        }
    }

    /** Casos de uso vinculados a la camara. */
    private enum class Mode { PREVIEW_ONLY, H264_SURFACE, JPEG }
    private var boundMode: Mode? = null
    private var boundFps = 0

    private fun desiredMode(): Mode = when {
        !useH264 -> Mode.JPEG
        server.hasClient -> Mode.H264_SURFACE
        else -> Mode.PREVIEW_ONLY
    }

    private fun effectiveFps(): Int = if (thermalThrottled) minOf(maxFps, THERMAL_FPS) else maxFps

    /** Revincula la camara si cambio el modo (PC conectada/desconectada, codec, fps). */
    private fun onStreamingStateChanged() {
        val mode = desiredMode()
        if (mode != boundMode || effectiveFps() != boundFps) {
            bindCamera()
        } else if (mode == Mode.H264_SURFACE && h264Generation != server.clientGeneration) {
            // Se conecto otra PC con el encoder andando: necesita un keyframe.
            h264Generation = server.clientGeneration
            waitingKeyFrame = true
            h264?.requestKeyFrame()
        }
    }

    private fun startCamera() {
        val future = ProcessCameraProvider.getInstance(this)
        future.addListener({
            cameraProvider = future.get()
            bindCamera()
        }, ContextCompat.getMainExecutor(this))
    }

    private fun bindCamera() {
        val provider = cameraProvider ?: return

        val available = listOf(CameraSelector.LENS_FACING_BACK, CameraSelector.LENS_FACING_FRONT).filter {
            try {
                provider.hasCamera(CameraSelector.Builder().requireLensFacing(it).build())
            } catch (e: Exception) {
                false
            }
        }
        if (available.isEmpty()) {
            statusText.text = "No se encontró ninguna cámara"
            return
        }
        if (lensFacing !in available) lensFacing = available.first()
        isFront = lensFacing == CameraSelector.LENS_FACING_FRONT
        currentFlags = if (isFront) StreamServer.FLAG_FRONT else 0

        val option = resolutions[resolutionIndex]
        val selector = ResolutionSelector.Builder()
            .setAspectRatioStrategy(AspectRatioStrategy(option.aspect, AspectRatioStrategy.FALLBACK_RULE_AUTO))
            .setResolutionStrategy(
                ResolutionStrategy(option.size, ResolutionStrategy.FALLBACK_RULE_CLOSEST_HIGHER_THEN_LOWER)
            )
            .build()

        val mode = desiredMode()
        val fps = effectiveFps()
        val rotation = displayRotation()
        val fpsRange = chooseFpsRange(provider, fps)
        val useCases = mutableListOf<UseCase>()
        var newPreview: Preview? = null
        var newAnalysis: ImageAnalysis? = null

        if (mode == Mode.H264_SURFACE) {
            // La camara escribe directo en la Surface del encoder (sin copias por CPU).
            newPreview = Preview.Builder()
                .setResolutionSelector(selector)
                .setTargetRotation(rotation)
                .also { applyFpsRange(it, fpsRange) }
                .build()
                .also { p -> p.setSurfaceProvider(ContextCompat.getMainExecutor(this)) { provideEncoderSurface(it, fps) } }
            useCases += newPreview
        } else {
            // Con la pantalla apagada no se dibuja la vista previa (ahorra GPU y bateria).
            if (!blackoutOn) {
                newPreview = Preview.Builder()
                    .setResolutionSelector(selector)
                    .setTargetRotation(rotation)
                    .also { applyFpsRange(it, fpsRange) }
                    .build()
                    .also { it.setSurfaceProvider(previewView.surfaceProvider) }
                useCases += newPreview
            }
            if (mode == Mode.JPEG) {
                newAnalysis = ImageAnalysis.Builder()
                    .setResolutionSelector(selector)
                    .setTargetRotation(rotation)
                    .setBackpressureStrategy(ImageAnalysis.STRATEGY_KEEP_ONLY_LATEST)
                    .setOutputImageFormat(ImageAnalysis.OUTPUT_IMAGE_FORMAT_YUV_420_888)
                    .also { applyFpsRange(it, fpsRange) }
                    .build()
                newAnalysis.setAnalyzer(analysisExecutor) { image ->
                    try {
                        if (server.hasClient && shouldSendFrame(image.imageInfo.timestamp)) {
                            val (data, len) = encoder.encode(image, jpegQuality)
                            server.sendFrame(data, len, image.imageInfo.rotationDegrees, currentFlags)
                        }
                    } catch (e: Exception) {
                        Log.w(TAG, "Error codificando frame", e)
                    } finally {
                        image.close()
                    }
                }
                useCases += newAnalysis
            }
        }

        try {
            provider.unbindAll()
            camera = if (useCases.isEmpty()) {
                null // pantalla apagada y sin PC: la camara queda apagada
            } else {
                val cameraSelector = CameraSelector.Builder().requireLensFacing(lensFacing).build()
                provider.bindToLifecycle(this, cameraSelector, *useCases.toTypedArray())
            }
            preview = newPreview
            analysis = newAnalysis
            boundMode = mode
            boundFps = fps
            streamingNotice.visibility = if (mode == Mode.H264_SURFACE && !blackoutOn) View.VISIBLE else View.GONE
            // Sin vista previa local en H.264: ocultarla para que no quede un frame congelado.
            previewView.visibility = if (mode == Mode.H264_SURFACE) View.INVISIBLE else View.VISIBLE
            torchOn = false
            updateButtons()
        } catch (e: Exception) {
            Log.e(TAG, "No se pudo iniciar la cámara", e)
            statusText.text = "Error al iniciar la cámara: ${e.message}"
        }
    }

    /** Crea el encoder H.264 con el tamano que eligio CameraX y le da su Surface a la camara. */
    private fun provideEncoderSurface(request: SurfaceRequest, fps: Int) {
        val size = request.resolution
        val enc = try {
            H264Encoder(size.width, size.height, fps) { data, len, key ->
                if (waitingKeyFrame && !key) return@H264Encoder
                waitingKeyFrame = false
                val flags = currentFlags or StreamServer.FLAG_H264 or (if (key) StreamServer.FLAG_KEYFRAME else 0)
                server.sendFrame(data, len, currentRotation, flags)
            }
        } catch (e: Exception) {
            Log.e(TAG, "No se pudo crear el encoder H.264, usando JPEG", e)
            request.willNotProvideSurface()
            useH264 = false
            savePrefs()
            updateButtons()
            Toast.makeText(this, "H.264 no disponible en este celular: usando JPEG", Toast.LENGTH_LONG).show()
            mainHandler.post { bindCamera() }
            return
        }
        h264 = enc
        h264Generation = server.clientGeneration
        waitingKeyFrame = true
        val main = ContextCompat.getMainExecutor(this)
        request.setTransformationInfoListener(main) { info -> currentRotation = info.rotationDegrees }
        request.provideSurface(enc.inputSurface, main) {
            // La camara ya no usa la Surface: ahora si se puede liberar el encoder.
            enc.release()
            if (h264 === enc) h264 = null
        }
    }

    @Suppress("DEPRECATION")
    private fun displayRotation(): Int = windowManager.defaultDisplay.rotation

    private fun updateTargetRotation() {
        val rotation = displayRotation()
        analysis?.targetRotation = rotation
        preview?.targetRotation = rotation
    }

    @androidx.annotation.OptIn(ExperimentalCamera2Interop::class)
    private fun <T> applyFpsRange(builder: androidx.camera.core.ExtendableBuilder<T>, range: Range<Int>?) {
        if (range == null) return
        Camera2Interop.Extender(builder).setCaptureRequestOption(CaptureRequest.CONTROL_AE_TARGET_FPS_RANGE, range)
    }

    /** Limita los fps enviados (config. del usuario y proteccion termica). */
    private fun shouldSendFrame(timestampNs: Long): Boolean {
        val fps = if (thermalThrottled) minOf(maxFps, THERMAL_FPS) else maxFps
        val minInterval = 1_000_000_000L / fps * 9 / 10
        if (lastSentNs != 0L && timestampNs - lastSentNs in 0 until minInterval) return false
        lastSentNs = timestampNs
        return true
    }

    /** Elige un rango de fps soportado para que el sensor no capture de mas. */
    private fun chooseFpsRange(provider: ProcessCameraProvider, fps: Int): Range<Int>? = try {
        val selector = CameraSelector.Builder().requireLensFacing(lensFacing).build()
        val ranges = provider.getCameraInfo(selector).supportedFrameRateRanges
        ranges.filter { it.upper == fps }.maxByOrNull { it.lower }
            ?: ranges.filter { it.upper >= fps }.minByOrNull { it.upper }
    } catch (e: Exception) {
        null
    }

    private var thermalListener: Any? = null

    private fun registerThermalListener() {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.Q) return
        val pm = getSystemService(Context.POWER_SERVICE) as PowerManager
        val listener = PowerManager.OnThermalStatusChangedListener { status ->
            val hot = status >= PowerManager.THERMAL_STATUS_MODERATE
            if (hot != thermalThrottled) {
                thermalThrottled = hot
                if (hot) Toast.makeText(this, "Celular caliente: bajando a $THERMAL_FPS fps", Toast.LENGTH_LONG).show()
                onStreamingStateChanged()
            }
        }
        pm.addThermalStatusListener(ContextCompat.getMainExecutor(this), listener)
        thermalListener = listener
    }

    private fun unregisterThermalListener() {
        if (Build.VERSION.SDK_INT < Build.VERSION_CODES.Q) return
        val l = thermalListener as? PowerManager.OnThermalStatusChangedListener ?: return
        (getSystemService(Context.POWER_SERVICE) as PowerManager).removeThermalStatusListener(l)
        thermalListener = null
    }

    private fun setBlackout(on: Boolean) {
        if (blackoutOn != on) {
            blackoutOn = on
            bindCamera()
        }
        blackout.visibility = if (on) View.VISIBLE else View.GONE
        topPanel.visibility = if (on) View.GONE else View.VISIBLE
        val lp = window.attributes
        lp.screenBrightness = if (on) 0.01f else WindowManager.LayoutParams.BRIGHTNESS_OVERRIDE_NONE
        window.attributes = lp
    }

    private fun updateButtons() {
        resolutionButton.text = "Resolución: ${resolutions[resolutionIndex].label}"
        qualityButton.text = "Calidad: ${qualities[qualityIndex]}"
        fpsButton.text = "FPS: ${fpsOptions[fpsIndex]}"
        codecButton.text = "Códec: ${if (useH264) codecNames[0] else codecNames[1]}"
        qualityButton.visibility = if (useH264) View.GONE else View.VISIBLE
        torchButton.text = if (torchOn) "Linterna: ON" else getString(R.string.torch)
    }

    private fun savePrefs() {
        prefs.edit()
            .putInt("lens", lensFacing)
            .putInt("resolution", resolutionIndex)
            .putInt("quality", qualityIndex)
            .putInt("fps", fpsIndex)
            .putBoolean("h264", useH264)
            .apply()
    }

    private fun buildAddressText(): String {
        val ips = localIpv4Addresses()
        return if (ips.isEmpty()) {
            "Sin WiFi · USB: puerto $PORT"
        } else {
            ips.joinToString("  ") { "$it:$PORT" }
        }
    }

    private fun localIpv4Addresses(): List<String> = try {
        NetworkInterface.getNetworkInterfaces().toList()
            .filter { it.isUp && !it.isLoopback }
            .sortedBy { if (it.name.startsWith("wlan")) 0 else 1 }
            .flatMap { it.inetAddresses.toList() }
            .filterIsInstance<Inet4Address>()
            .filter { it.isSiteLocalAddress }
            .mapNotNull { it.hostAddress }
            .distinct()
    } catch (e: Exception) {
        emptyList()
    }

    companion object {
        private const val TAG = "PhoneWebcam"
        const val PORT = 4747
        private const val THERMAL_FPS = 15
    }
}
