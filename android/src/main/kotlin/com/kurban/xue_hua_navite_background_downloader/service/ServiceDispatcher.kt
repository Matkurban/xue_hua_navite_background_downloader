package com.kurban.xue_hua_navite_background_downloader.service

/**
 * 前台服务启停派发器接口（便于单元测试替换系统调用）。
 *
 * Dispatcher interface for starting and stopping the foreground service (testable seam).
 */
internal interface ServiceDispatcher {
    /**
     * 请求启动前台服务。
     *
     * Requests starting the foreground service.
     *
     * @param channelId 通知渠道 ID / Notification channel identifier.
     * @param channelName 通知渠道名称 / Notification channel name.
     * @param activeCount 活跃下载任务数 / Active download task count.
     */
    fun startService(channelId: String, channelName: String, activeCount: Int)

    /**
     * 请求停止前台服务。
     *
     * Requests stopping the foreground service.
     */
    fun stopService()
}
