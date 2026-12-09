package com.kurban.xue_hua_navite_background_downloader.support

import android.app.Notification
import com.kurban.xue_hua_navite_background_downloader.XueHuaDownloadForegroundService
import org.mockito.Mockito

/**
 * 可测试的 Android 前台服务子类。
 *
 * Testable subclass of [XueHuaDownloadForegroundService] for JVM unit tests.
 */
internal class TestableForegroundService(
    private val throwOnStartForeground: Boolean = false
) : XueHuaDownloadForegroundService() {
    val lifecycleCalls = mutableListOf<String>()

    override fun ensureChannel(channelId: String, channelName: String) {
        // No-op in JVM unit test.
    }

    override fun buildSummaryNotification(channelId: String, activeCount: Int): Notification {
        return Mockito.mock(Notification::class.java)
    }

    override fun startForegroundCompat(notification: Notification) {
        if (throwOnStartForeground) {
            lifecycleCalls.add("startForeground:throws")
            throw SecurityException("Simulated foreground service start restriction")
        }
        lifecycleCalls.add("startForeground")
    }

    override fun updateSummaryNotification(
        channelId: String,
        channelName: String,
        activeCount: Int
    ) {
        lifecycleCalls.add("updateNotification($activeCount)")
    }

    override fun stopForegroundCompat() {
        lifecycleCalls.add("stopForeground")
    }

    override fun stopSelfWithStartId(startId: Int) {
        lifecycleCalls.add("stopSelf($startId)")
    }
}
