package com.kurban.xue_hua_navite_background_downloader.support

import com.kurban.xue_hua_navite_background_downloader.service.ServiceDispatcher

/**
 * 记录前台服务启停调用的测试派发器。
 *
 * Recording [ServiceDispatcher] for unit tests.
 */
internal class RecordingDispatcher : ServiceDispatcher {
    val events = mutableListOf<String>()

    override fun startService(channelId: String, channelName: String, activeCount: Int) {
        events.add("start:$activeCount")
    }

    override fun stopService() {
        events.add("stop")
    }
}
