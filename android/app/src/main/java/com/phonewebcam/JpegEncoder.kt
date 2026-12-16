package com.phonewebcam

import android.graphics.ImageFormat
import android.graphics.Rect
import android.graphics.YuvImage
import androidx.camera.core.ImageProxy
import java.io.ByteArrayOutputStream

/** Convierte frames YUV_420_888 de CameraX a JPEG reutilizando buffers. */
class JpegEncoder {

    private var nv21 = ByteArray(0)
    private var rowU = ByteArray(0)
    private var rowV = ByteArray(0)
    private val output = ExposedByteArrayOutputStream(512 * 1024)

    /** Devuelve el buffer interno y el largo valido (el buffer se reutiliza en la proxima llamada). */
    fun encode(image: ImageProxy, quality: Int): Pair<ByteArray, Int> {
        val w = image.width
        val h = image.height
        val size = w * h * 3 / 2
        if (nv21.size != size) nv21 = ByteArray(size)
        toNv21(image, w, h, nv21)

        output.reset()
        YuvImage(nv21, ImageFormat.NV21, w, h, null).compressToJpeg(Rect(0, 0, w, h), quality, output)
        return output.buffer() to output.size()
    }

    private fun toNv21(image: ImageProxy, w: Int, h: Int, out: ByteArray) {
        val planes = image.planes

        // Plano Y
        val y = planes[0]
        val yBuf = y.buffer
        val yStride = y.rowStride
        if (yStride == w) {
            yBuf.position(0)
            yBuf.get(out, 0, w * h)
        } else {
            var pos = 0
            for (row in 0 until h) {
                yBuf.position(row * yStride)
                yBuf.get(out, pos, w)
                pos += w
            }
        }

        // Planos U/V -> VU intercalado (NV21)
        val u = planes[1]
        val v = planes[2]
        val uBuf = u.buffer
        val vBuf = v.buffer
        val uvRowStride = u.rowStride
        val uvPixelStride = u.pixelStride
        val cw = w / 2
        val ch = h / 2
        val rowLen = (cw - 1) * uvPixelStride + 1
        if (rowU.size < rowLen) {
            rowU = ByteArray(rowLen)
            rowV = ByteArray(rowLen)
        }

        var pos = w * h
        for (row in 0 until ch) {
            val start = row * uvRowStride
            uBuf.position(start)
            uBuf.get(rowU, 0, minOf(rowLen, uBuf.remaining()))
            vBuf.position(start)
            vBuf.get(rowV, 0, minOf(rowLen, vBuf.remaining()))
            var i = 0
            for (col in 0 until cw) {
                out[pos++] = rowV[i]
                out[pos++] = rowU[i]
                i += uvPixelStride
            }
        }
    }

    private class ExposedByteArrayOutputStream(size: Int) : ByteArrayOutputStream(size) {
        fun buffer(): ByteArray = buf
    }
}
