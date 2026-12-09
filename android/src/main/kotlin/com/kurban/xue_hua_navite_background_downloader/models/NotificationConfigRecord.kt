package com.kurban.xue_hua_navite_background_downloader.models

import org.json.JSONObject

/**
 * 单任务系统通知配置记录。
 *
 * Per-task system notification configuration record.
 */
internal data class NotificationConfigRecord(
    val enabled: Boolean,
    val title: String?,
    val runningBody: String?,
    val completedBody: String?,
    val failedBody: String?,
    val showProgress: Boolean
) {
    fun toMap(): Map<String, Any?> = mapOf(
        "enabled" to enabled,
        "title" to title,
        "runningBody" to runningBody,
        "completedBody" to completedBody,
        "failedBody" to failedBody,
        "showProgress" to showProgress
    )

    fun toJson(): JSONObject = JSONObject().apply {
        put("enabled", enabled)
        put("title", title)
        put("runningBody", runningBody)
        put("completedBody", completedBody)
        put("failedBody", failedBody)
        put("showProgress", showProgress)
    }

    companion object {
        fun fromJson(obj: JSONObject?): NotificationConfigRecord {
            if (obj == null) {
                return NotificationConfigRecord(true, null, null, null, null, true)
            }
            return NotificationConfigRecord(
                enabled = obj.optBoolean("enabled", true),
                title = obj.optString("title", "").takeIf { it.isNotEmpty() },
                runningBody = obj.optString("runningBody", "").takeIf { it.isNotEmpty() },
                completedBody = obj.optString("completedBody", "").takeIf { it.isNotEmpty() },
                failedBody = obj.optString("failedBody", "").takeIf { it.isNotEmpty() },
                showProgress = obj.optBoolean("showProgress", true)
            )
        }
    }
}
