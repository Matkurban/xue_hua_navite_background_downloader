package com.kurban.xue_hua_navite_background_downloader.network

import com.kurban.xue_hua_navite_background_downloader.worker.WorkerControl
import java.util.concurrent.atomic.AtomicBoolean
import kotlin.math.min

/**
 * 线程安全的令牌桶带宽限速器。
 *
 * Thread-safe token-bucket bandwidth limiter for global and per-task rate limiting.
 */
internal class BandwidthLimiter(initialBytesPerSec: Long) {
    private val lock = Any()
    @Volatile
    private var bytesPerSec: Long = initialBytesPerSec.coerceAtLeast(0L)
    private var availableTokens: Double = initialBytesPerSec.toDouble()
    private var lastRefillNs: Long = System.nanoTime()

    fun updateRate(newRate: Long) {
        synchronized(lock) {
            bytesPerSec = newRate.coerceAtLeast(0L)
            availableTokens = bytesPerSec.toDouble()
            lastRefillNs = System.nanoTime()
        }
    }

    fun consume(bytes: Long, control: WorkerControl, abortFlag: AtomicBoolean? = null) {
        val rate = bytesPerSec
        if (rate <= 0L || bytes <= 0L) return
        var sleepMs = 0L
        synchronized(lock) {
            val now = System.nanoTime()
            val elapsedSec = (now - lastRefillNs) / 1_000_000_000.0
            if (elapsedSec > 0.0) {
                availableTokens = min(rate.toDouble(), availableTokens + elapsedSec * rate)
                lastRefillNs = now
            }
            availableTokens -= bytes.toDouble()
            if (availableTokens < 0.0) {
                sleepMs = ((-availableTokens / rate) * 1000.0).toLong().coerceAtLeast(1L)
            }
        }
        var remaining = sleepMs
        while (remaining > 0L && !control.isStopped() && abortFlag?.get() != true) {
            val slice = min(50L, remaining)
            try {
                Thread.sleep(slice)
            } catch (_: InterruptedException) {
                return
            }
            remaining -= slice
        }
    }
}
