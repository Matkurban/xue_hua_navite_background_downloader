package com.kurban.xue_hua_navite_background_downloader.models

import org.json.JSONObject

/**
 * 结构化下载错误记录。
 *
 * Structured download error record.
 */
internal data class ErrorRecord(
    val code: String,
    val message: String,
    val httpStatusCode: Int?,
    val isRecoverable: Boolean
) {
    fun toMap(): Map<String, Any?> = mapOf(
        "code" to code,
        "message" to message,
        "httpStatusCode" to httpStatusCode,
        "isRecoverable" to isRecoverable
    )

    fun toJson(): JSONObject = JSONObject().apply {
        put("code", code)
        put("message", message)
        if (httpStatusCode != null) put("httpStatusCode", httpStatusCode)
        put("isRecoverable", isRecoverable)
    }

    companion object {
        fun fromJson(obj: JSONObject?): ErrorRecord? {
            if (obj == null) return null
            return ErrorRecord(
                code = obj.optString("code", "unknown_error"),
                message = obj.optString("message", "Unknown error"),
                httpStatusCode = if (obj.has("httpStatusCode")) obj.optInt("httpStatusCode") else null,
                isRecoverable = obj.optBoolean("isRecoverable", true)
            )
        }
    }
}
