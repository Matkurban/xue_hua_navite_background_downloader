/// 分片下载前的服务端 Range 能力探测策略枚举。
///
/// Strategy used to probe server byte-range support before starting a multipart download.
enum MultipartProbeStrategy {
  /// 发送 `GET` + `Range: bytes=0-0` 探测（默认）。
  ///
  /// 兼容 S3/OSS/COS/R2 预签名 GET URL（避免 `HEAD` 返回 403），真实校验
  /// `206 Partial Content` 与 `Content-Range`；若服务端返回 `200 OK` 且允许降级，
  /// 则直接复用该响应流完成单流下载，避免二次请求。
  ///
  /// Sends a `GET` request with `Range: bytes=0-0` (default).
  /// Compatible with presigned GET URLs (S3/OSS/COS/R2) where `HEAD` may return 403.
  /// If the server ignores `Range` and returns `200 OK`, the response stream is reused
  /// directly for single-stream download without issuing a second request.
  rangeGet('rangeGet'),

  /// 先发 `HEAD` 检查 `Accept-Ranges: bytes` 与 `Content-Length`；遇 `405`/`501`/`403`
  /// 或缺失范围头时自动降级为 [rangeGet] 探测。
  ///
  /// Sends a `HEAD` request first to inspect `Accept-Ranges: bytes` and `Content-Length`,
  /// automatically falling back to [rangeGet] on `405`/`501`/`403` or missing range headers.
  headFirst('headFirst'),

  /// 仅发 `HEAD` 探测；不支持分片时不降级为 [rangeGet]，直接按 `fallbackToSingleStream` 处理。
  ///
  /// Sends only a `HEAD` probe without falling back to [rangeGet]; unsupported servers
  /// follow `fallbackToSingleStream`.
  headOnly('headOnly');

  /// 创建 [MultipartProbeStrategy] 枚举实例。
  ///
  /// Creates a [MultipartProbeStrategy] enum value.
  ///
  /// - [wireValue]：平台通道传输使用的字符串值。/ Wire string exchanged over the platform channel.
  const MultipartProbeStrategy(this.wireValue);

  /// 平台通道传输使用的字符串值。
  ///
  /// Wire string value exchanged over the platform channel.
  final String wireValue;

  /// 根据线协议字符串解析 [MultipartProbeStrategy]。
  ///
  /// Parses a [MultipartProbeStrategy] from its wire string.
  ///
  /// - [value]：平台通道字符串，可为空。/ Wire string value, may be null.
  /// 返回 / Returns: 匹配的探测策略；未匹配时默认返回 [MultipartProbeStrategy.rangeGet]。/ Matching strategy, defaulting to [MultipartProbeStrategy.rangeGet].
  static MultipartProbeStrategy fromWire(String? value) {
    for (final strategy in MultipartProbeStrategy.values) {
      if (strategy.wireValue == value) {
        return strategy;
      }
    }
    return MultipartProbeStrategy.rangeGet;
  }
}
