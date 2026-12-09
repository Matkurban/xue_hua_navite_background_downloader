package com.kurban.xue_hua_navite_background_downloader.support

import java.net.InetSocketAddress
import java.net.ServerSocket
import java.util.concurrent.ExecutorService
import java.util.concurrent.atomic.AtomicBoolean

/**
 * 轻量级本地循环测试 HTTP 服务器。
 *
 * Lightweight loopback test HTTP server exposing [address] and [stop].
 */
internal class LocalTestHttpServer(
    private val serverSocket: ServerSocket,
    private val executor: ExecutorService
) {
    val address: InetSocketAddress =
        InetSocketAddress("127.0.0.1", serverSocket.localPort)
    private val running = AtomicBoolean(true)

    fun isRunning(): Boolean = running.get()

    fun stop() {
        running.set(false)
        runCatching { serverSocket.close() }
        runCatching { executor.shutdownNow() }
    }
}
