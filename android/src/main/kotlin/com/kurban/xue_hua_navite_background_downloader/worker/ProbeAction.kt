package com.kurban.xue_hua_navite_background_downloader.worker

/**
 * 服务端分片探测决策动作枚举。
 *
 * Probe decision enum determining the download execution path.
 */
internal enum class ProbeAction {
    /** 启用多线程分片下载 / Start parallel multipart download. */
    USE_MULTIPART,

    /** 直接复用 200 OK 连接流进行单流下载 / Reuse open 200 OK stream for single-stream download. */
    REUSE_SINGLE_STREAM,

    /** 降级为常规单流下载 / Fall back to standard single-stream download. */
    FALLBACK_SINGLE_STREAM,

    /** 探测失败并终止本次尝试 / Fail this download attempt. */
    FAIL
}
