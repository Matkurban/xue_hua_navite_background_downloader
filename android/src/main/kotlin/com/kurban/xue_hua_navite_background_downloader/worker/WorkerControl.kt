package com.kurban.xue_hua_navite_background_downloader.worker

import java.net.HttpURLConnection
import java.util.concurrent.CopyOnWriteArrayList
import java.util.concurrent.CountDownLatch
import java.util.concurrent.Future
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicBoolean

/**
 * 管理单任务所有在途连接、主/分片 Future 与退出栅栏的控制句柄。
 *
 * Coordinates cancellation, active connections, chunk futures, and clean exit awaiting for a task.
 */
internal class WorkerControl(
    private val onPause: (() -> Unit)? = null
) {
    private val stopped = AtomicBoolean(false)
    private val deletePartialOnExit = AtomicBoolean(false)
    private val exitLatch = CountDownLatch(1)
    @Volatile
    var future: Future<*>? = null
        set(value) {
            field = value
            if (value != null && stopped.get()) {
                runCatching { value.cancel(true) }
            }
        }
    private val connections = CopyOnWriteArrayList<HttpURLConnection>()
    private val subFutures = CopyOnWriteArrayList<Future<*>>()

    fun registerConnection(conn: HttpURLConnection) {
        connections.add(conn)
        if (stopped.get()) {
            runCatching { conn.disconnect() }
        }
    }

    fun unregisterConnection(conn: HttpURLConnection) {
        connections.remove(conn)
    }

    fun registerSubFuture(f: Future<*>) {
        subFutures.add(f)
        if (stopped.get()) {
            runCatching { f.cancel(true) }
        }
    }

    fun unregisterSubFuture(f: Future<*>) {
        subFutures.remove(f)
    }

    fun disconnectActiveConnections() {
        for (conn in connections) {
            runCatching { conn.disconnect() }
        }
    }

    fun pause() {
        stopped.set(true)
        disconnectActiveConnections()
        for (sf in subFutures) {
            runCatching { sf.cancel(true) }
        }
        runCatching { future?.cancel(true) }
        runCatching { onPause?.invoke() }
    }

    fun cancel(deletePartial: Boolean = false) {
        if (deletePartial) {
            deletePartialOnExit.set(true)
        }
        stopped.set(true)
        disconnectActiveConnections()
        for (sf in subFutures) {
            runCatching { sf.cancel(true) }
        }
        runCatching { future?.cancel(true) }
    }

    fun shouldDeletePartialOnExit(): Boolean = deletePartialOnExit.get()

    fun markExited() {
        exitLatch.countDown()
    }

    fun isExited(): Boolean = exitLatch.count == 0L

    fun awaitExit(timeoutMs: Long): Boolean {
        return try {
            exitLatch.await(timeoutMs, TimeUnit.MILLISECONDS)
        } catch (_: InterruptedException) {
            Thread.currentThread().interrupt()
            false
        }
    }

    fun isStopped(): Boolean = stopped.get()
}
