/// 下载任务使用的 HTTP 请求方法枚举。
///
/// HTTP request method used for a download task.
enum DownloadHttpMethod {
  /// 标准 HTTP GET 请求。
  ///
  /// Standard HTTP GET request.
  get('GET'),

  /// 携带可选请求体的 HTTP POST 请求。
  ///
  /// HTTP POST request with an optional request body.
  post('POST');

  /// 创建 [DownloadHttpMethod] 枚举实例。
  ///
  /// Creates a [DownloadHttpMethod] enum value.
  ///
  /// - [wireValue]：平台通道传输使用的 HTTP 方法名。/ Wire HTTP method string.
  const DownloadHttpMethod(this.wireValue);

  /// 平台通道传输使用的字符串值。
  ///
  /// Wire string value exchanged over the platform channel.
  final String wireValue;

  /// 根据线协议字符串解析 [DownloadHttpMethod]。
  ///
  /// Parses a [DownloadHttpMethod] from its wire string.
  ///
  /// - [value]：HTTP 方法字符串。/ Wire HTTP method string.
  /// 返回 / Returns: 匹配的 HTTP 方法；非 `POST` 时默认返回 [DownloadHttpMethod.get]。/ Matching HTTP method, defaulting to [DownloadHttpMethod.get].
  static DownloadHttpMethod fromWire(String? value) {
    if (value?.toUpperCase() == 'POST') {
      return DownloadHttpMethod.post;
    }
    return DownloadHttpMethod.get;
  }
}
