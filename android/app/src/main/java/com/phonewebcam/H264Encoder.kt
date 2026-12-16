package com.phonewebcam

import android.media.MediaCodec
import android.media.MediaCodecInfo
import android.media.MediaFormat
import android.os.Build
import android.os.Bundle
import android.util.Log
import android.view.Surface

/**
 * Encoder H.264 por hardware (MediaCodec) con entrada por Surface: la camara escribe
 * directamente en [inputSurface], sin copias por CPU.
 *
 * La salida es Annex-B; cada keyframe se envia precedido de SPS/PPS para que el
 * receptor pueda empezar a decodificar en cualquier momento.
 */
class H264Encoder(
    val width: Int,
    val height: Int,
    val fps: Int,
    private val onOutput: (data: ByteArray, length: Int, keyFrame: Boolean) -> Unit,
) {
    private val codec: MediaCodec = MediaCodec.createEncoderByType(MIME)
    val inputSurface: Surface
    private val drainThread: Thread
    @Volatile private var running = true
    @Volatile private var released = false
    private var csd = ByteArray(0)
    private var outBuf = ByteArray(256 * 1024)

    init {
        try {
            configure(withProfile = true)
        } catch (e: Exception) {
            Log.w(TAG, "Configuracion con perfil Baseline rechazada, reintentando sin perfil", e)
            codec.reset()
            configure(withProfile = false)
        }
        inputSurface = codec.createInputSurface()
        codec.start()
        drainThread = Thread({ drainLoop() }, "H264-drain").apply { start() }
    }

    private fun configure(withProfile: Boolean) {
        val bitrate = (width.toLong() * height * fps * BITS_PER_PIXEL).toInt().coerceIn(1_000_000, 12_000_000)
        val format = MediaFormat.createVideoFormat(MIME, width, height).apply {
            setInteger(MediaFormat.KEY_COLOR_FORMAT, MediaCodecInfo.CodecCapabilities.COLOR_FormatSurface)
            setInteger(MediaFormat.KEY_BIT_RATE, bitrate)
            setInteger(MediaFormat.KEY_FRAME_RATE, fps)
            setInteger(MediaFormat.KEY_I_FRAME_INTERVAL, 2)
            setInteger(MediaFormat.KEY_BITRATE_MODE, MediaCodecInfo.EncoderCapabilities.BITRATE_MODE_VBR)
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.M) {
                setInteger(MediaFormat.KEY_PRIORITY, 0) // tiempo real
            }
            if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.Q) {
                setInteger(MediaFormat.KEY_MAX_B_FRAMES, 0)
                // No codificar por encima de los fps pedidos aunque la camara entregue mas.
                setFloat(MediaFormat.KEY_MAX_FPS_TO_ENCODER, fps.toFloat())
            }
            if (withProfile) {
                setInteger(MediaFormat.KEY_PROFILE, MediaCodecInfo.CodecProfileLevel.AVCProfileBaseline)
                if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.M) {
                    setInteger(MediaFormat.KEY_LEVEL, MediaCodecInfo.CodecProfileLevel.AVCLevel4)
                }
            }
        }
        codec.configure(format, null, null, MediaCodec.CONFIGURE_FLAG_ENCODE)
    }

    fun requestKeyFrame() {
        if (released) return
        try {
            codec.setParameters(Bundle().apply { putInt(MediaCodec.PARAMETER_KEY_REQUEST_SYNC_FRAME, 0) })
        } catch (e: Exception) {
            Log.w(TAG, "No se pudo pedir keyframe", e)
        }
    }

    /** Libera el encoder. Llamar solo cuando la camara ya no usa [inputSurface]. Idempotente. */
    fun release() {
        if (released) return
        released = true
        running = false
        try { drainThread.join(500) } catch (_: InterruptedException) {}
        try { codec.stop() } catch (_: Exception) {}
        try { codec.release() } catch (_: Exception) {}
        try { inputSurface.release() } catch (_: Exception) {}
    }

    private fun drainLoop() {
        val info = MediaCodec.BufferInfo()
        while (running) {
            val index = try {
                codec.dequeueOutputBuffer(info, 10_000)
            } catch (e: IllegalStateException) {
                break
            }
            if (index < 0) continue
            try {
                val buf = codec.getOutputBuffer(index)
                if (buf != null && info.size > 0) {
                    buf.position(info.offset)
                    buf.limit(info.offset + info.size)
                    if (info.flags and MediaCodec.BUFFER_FLAG_CODEC_CONFIG != 0) {
                        csd = ByteArray(info.size).also { buf.get(it) }
                    } else {
                        val key = info.flags and MediaCodec.BUFFER_FLAG_KEY_FRAME != 0
                        val prefix = if (key) csd.size else 0
                        val total = prefix + info.size
                        if (outBuf.size < total) outBuf = ByteArray(total * 2)
                        if (prefix > 0) System.arraycopy(csd, 0, outBuf, 0, prefix)
                        buf.get(outBuf, prefix, info.size)
                        onOutput(outBuf, total, key)
                    }
                }
            } catch (e: Exception) {
                Log.w(TAG, "Error drenando el encoder", e)
            } finally {
                try { codec.releaseOutputBuffer(index, false) } catch (_: Exception) {}
            }
        }
    }

    companion object {
        private const val TAG = "H264Encoder"
        private const val MIME = MediaFormat.MIMETYPE_VIDEO_AVC
        private const val BITS_PER_PIXEL = 0.14
    }
}
