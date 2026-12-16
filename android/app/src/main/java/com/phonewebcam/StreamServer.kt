package com.phonewebcam

import android.util.Log
import java.io.BufferedOutputStream
import java.io.IOException
import java.io.OutputStream
import java.net.InetSocketAddress
import java.net.ServerSocket
import java.net.Socket
import java.net.SocketException

/**
 * Servidor TCP que envia frames JPEG a la app de Windows (un cliente a la vez).
 *
 * Protocolo (big-endian), por frame:
 *   "PWC1" | uint32 largo | uint16 rotacion | uint8 flags | uint8 reservado | datos
 * flags: bit0 = camara frontal, bit1 = H.264 Annex-B (si no, JPEG), bit2 = keyframe
 */
class StreamServer(private val port: Int) {

    interface Listener {
        fun onClientChanged(address: String?)
    }

    var listener: Listener? = null

    private val lock = Any()
    private var serverSocket: ServerSocket? = null
    private var client: Socket? = null
    private var out: OutputStream? = null
    private var acceptThread: Thread? = null
    @Volatile private var running = false

    @Volatile var framesSent = 0L
        private set

    /** Se incrementa con cada cliente nuevo (para pedir un keyframe H.264). */
    @Volatile var clientGeneration = 0
        private set

    val hasClient: Boolean get() = synchronized(lock) { out != null }

    fun start() {
        if (running) return
        running = true
        acceptThread = Thread({ acceptLoop() }, "StreamServer-accept").apply {
            isDaemon = true
            start()
        }
    }

    fun stop() {
        running = false
        try { serverSocket?.close() } catch (_: IOException) {}
        closeClient()
        acceptThread?.interrupt()
        acceptThread = null
    }

    private fun acceptLoop() {
        while (running) {
            try {
                val ss = ServerSocket().apply {
                    reuseAddress = true
                    bind(InetSocketAddress(port))
                }
                serverSocket = ss
                while (running) {
                    val s = ss.accept()
                    s.tcpNoDelay = true
                    s.sendBufferSize = 1 shl 20
                    synchronized(lock) {
                        closeClientLocked()
                        client = s
                        out = BufferedOutputStream(s.getOutputStream(), 256 * 1024)
                        clientGeneration++
                    }
                    listener?.onClientChanged(s.inetAddress?.hostAddress)
                }
            } catch (e: SocketException) {
                if (running) Log.w(TAG, "Socket del servidor cerrado", e)
            } catch (e: IOException) {
                Log.w(TAG, "Error en el servidor", e)
            } finally {
                try { serverSocket?.close() } catch (_: IOException) {}
            }
            if (running) {
                try { Thread.sleep(1000) } catch (_: InterruptedException) { return }
            }
        }
    }

    private val header = ByteArray(12)

    /** Envia un frame. Bloquea hasta escribirlo (da contrapresion al encoder). */
    fun sendFrame(jpeg: ByteArray, length: Int, rotation: Int, flags: Int) {
        var disconnected = false
        synchronized(lock) {
            val o = out ?: return
            header[0] = 'P'.code.toByte()
            header[1] = 'W'.code.toByte()
            header[2] = 'C'.code.toByte()
            header[3] = '1'.code.toByte()
            header[4] = (length ushr 24).toByte()
            header[5] = (length ushr 16).toByte()
            header[6] = (length ushr 8).toByte()
            header[7] = length.toByte()
            header[8] = (rotation ushr 8).toByte()
            header[9] = rotation.toByte()
            header[10] = flags.toByte()
            header[11] = 0
            try {
                o.write(header)
                o.write(jpeg, 0, length)
                o.flush()
                framesSent++
            } catch (e: IOException) {
                closeClientLocked()
                disconnected = true
            }
        }
        if (disconnected) listener?.onClientChanged(null)
    }

    private fun closeClient() {
        synchronized(lock) { closeClientLocked() }
    }

    private fun closeClientLocked() {
        try { client?.close() } catch (_: IOException) {}
        client = null
        out = null
    }

    companion object {
        private const val TAG = "StreamServer"
        const val FLAG_FRONT = 1
        const val FLAG_H264 = 2
        const val FLAG_KEYFRAME = 4
    }
}
