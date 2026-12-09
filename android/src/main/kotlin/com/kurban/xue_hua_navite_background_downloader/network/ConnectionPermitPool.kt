package com.kurban.xue_hua_navite_background_downloader.network

import com.kurban.xue_hua_navite_background_downloader.worker.WorkerControl
import java.util.concurrent.TimeUnit
import java.util.concurrent.atomic.AtomicBoolean
import java.util.concurrent.locks.ReentrantLock
import kotlin.concurrent.withLock

/**
 * 可中断的全局 HTTP 连接许可池。
 *
 * Interruptible global HTTP connection permit pool enforcing `maxTotalConnections`.
 */
internal class ConnectionPermitPool(initialMax: Int) {
    private val lock = ReentrantLock()
    private val available = lock.newCondition()
    private var maxPermits: Int = initialMax.coerceIn(1, 64)
    private var inUse: Int = 0

    fun updateMaxPermits(newMax: Int) {
        lock.withLock {
            maxPermits = newMax.coerceIn(1, 64)
            available.signalAll()
        }
    }

    fun acquire(
        control: WorkerControl,
        detachedProvider: () -> Boolean,
        abortFlag: AtomicBoolean? = null
    ): Boolean {
        lock.withLock {
            while (inUse >= maxPermits) {
                if (control.isStopped() || detachedProvider() || abortFlag?.get() == true) {
                    return false
                }
                try {
                    available.await(50L, TimeUnit.MILLISECONDS)
                } catch (_: InterruptedException) {
                    return false
                }
            }
            if (control.isStopped() || detachedProvider() || abortFlag?.get() == true) {
                return false
            }
            inUse++
            return true
        }
    }

    fun release() {
        lock.withLock {
            if (inUse > 0) {
                inUse--
            }
            available.signalAll()
        }
    }
}
