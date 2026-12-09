package com.kurban.xue_hua_navite_background_downloader.service

import android.content.Context
import android.content.Intent
import android.os.Build
import com.kurban.xue_hua_navite_background_downloader.XueHuaDownloadForegroundService

/**
 * 基于 Android [Context] 的默认前台服务派发器实现。
 *
 * Default [ServiceDispatcher] implementation backed by an Android application [Context].
 *
 * @property appContext 应用级上下文 / Application context.
 */
internal class DefaultServiceDispatcher(
    private val appContext: Context
) : ServiceDispatcher {

    override fun startService(channelId: String, channelName: String, activeCount: Int) {
        val intent = Intent(appContext, XueHuaDownloadForegroundService::class.java).apply {
            action = XueHuaDownloadForegroundService.ACTION_START
            putExtra(XueHuaDownloadForegroundService.EXTRA_CHANNEL_ID, channelId)
            putExtra(XueHuaDownloadForegroundService.EXTRA_CHANNEL_NAME, channelName)
            putExtra(XueHuaDownloadForegroundService.EXTRA_ACTIVE_COUNT, activeCount)
        }
        if (Build.VERSION.SDK_INT >= Build.VERSION_CODES.O) {
            appContext.startForegroundService(intent)
        } else {
            appContext.startService(intent)
        }
    }

    override fun stopService() {
        val intent = Intent(appContext, XueHuaDownloadForegroundService::class.java)
        appContext.stopService(intent)
    }
}
