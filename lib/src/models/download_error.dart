/// 下载任务失败时的结构化错误详情。
///
/// Structured error details when a [DownloadTask] fails.
class DownloadError {
  /// 创建 [DownloadError] 实例。
  ///
  /// Creates a [DownloadError].
  ///
  /// - [code]：机器可读错误码（如 `network_error`、`http_error`、`insufficient_storage`、`multipart_not_supported`）。/ Machine-readable error code.
  /// - [message]：人类可读的诊断错误信息。/ Human-readable diagnostic error message.
  /// - [httpStatusCode]：可选的远端服务器 HTTP 状态码。/ Optional HTTP status code returned by the remote server.
  /// - [isRecoverable]：该错误是否通常可通过 `resume` 或 `retry` 恢复，默认 `true`。/ Whether the failure can typically be recovered via `resume` or `retry` (defaults to `true`).
  const DownloadError({
    required this.code,
    required this.message,
    this.httpStatusCode,
    this.isRecoverable = true,
  });

  /// 机器可读错误码（如 `network_error`、`http_error`、`checksum_mismatch`、`file_exists`、`disk_error`、`insufficient_storage`、`multipart_not_supported`、`etag_mismatch`）。
  ///
  /// Machine-readable error code (e.g., `network_error`, `http_error`, `checksum_mismatch`, `file_exists`, `disk_error`, `insufficient_storage`, `multipart_not_supported`, `etag_mismatch`).
  final String code;

  /// 人类可读的诊断错误信息。
  ///
  /// Human-readable diagnostic error message.
  final String message;

  /// 远端服务器返回的可选 HTTP 状态码。
  ///
  /// Optional HTTP status code returned by the remote server.
  final int? httpStatusCode;

  /// 该错误是否通常可通过 `resume` 或 `retry` 恢复。
  ///
  /// Whether the failure can typically be recovered via `resume` or `retry`.
  final bool isRecoverable;

  /// 将错误详情序列化为平台通道映射。
  ///
  /// Serializes this error to a platform channel map.
  ///
  /// 返回 / Returns: 键值映射。/ A key-value map.
  Map<String, Object?> toMap() => <String, Object?>{
    'code': code,
    'message': message,
    'httpStatusCode': httpStatusCode,
    'isRecoverable': isRecoverable,
  };

  /// 从平台通道映射反序列化 [DownloadError]。
  ///
  /// Deserializes a [DownloadError] from a platform channel map.
  ///
  /// - [map]：平台通道传回的错误映射。/ Error map received over the platform channel.
  /// 返回 / Returns: 解析后的 [DownloadError]。/ The parsed [DownloadError].
  factory DownloadError.fromMap(Map<Object?, Object?> map) {
    return DownloadError(
      code: map['code'] as String? ?? 'unknown_error',
      message: map['message'] as String? ?? 'Unknown download error',
      httpStatusCode: (map['httpStatusCode'] as num?)?.toInt(),
      isRecoverable: map['isRecoverable'] as bool? ?? true,
    );
  }

  /// 返回便于调试与日志输出的错误描述字符串。
  ///
  /// Returns a debug-friendly string representation of this error.
  @override
  String toString() =>
      'DownloadError(code: $code, httpStatusCode: $httpStatusCode, message: $message)';
}
