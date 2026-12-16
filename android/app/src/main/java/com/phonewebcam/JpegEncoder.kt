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

        if (isNv21Memory(u, v)) {
            // Camino rapido (la mayoria de los celulares): la memoria ya es VUVU...,
            // asi que se copia cada fila en bloque desde el plano V.
            var pos = w * h
            for (row in 0 until ch) {
                val start = row * uvRowStride
                vBuf.position(start)
                vBuf.get(out, pos, minOf(w - 1, vBuf.remaining()))
                out[pos + w - 1] = uBuf.get(start + w - 2) // ultimo U de la fila
                pos += w
            }
            return
        }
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

    /** True si los planos U y V comparten memoria con orden V,U,V,U (NV21). */
    private fun isNv21Memory(u: ImageProxy.PlaneProxy, v: ImageProxy.PlaneProxy): Boolean {
        if (u.pixelStride != 2 || v.pixelStride != 2 || u.rowStride != v.rowStride) return false
        val ub = u.buffer
        val vb = v.buffer
        if (vb.limit() < 2 || ub.limit() < 1) return false
        return try {
            val orig = ub.get(0)
            val probe = (orig.toInt() xor 0xFF).toByte()
            ub.put(0, probe)
            val overlaps = vb.get(1) == probe
            ub.put(0, orig)
            overlaps
        } catch (e: java.nio.ReadOnlyBufferException) {
            false
        }
    }

    private class ExposedByteArrayOutputStream(size: Int) : ByteArrayOutputStream(size) {
        fun buffer(): ByteArray = buf
    }
}
