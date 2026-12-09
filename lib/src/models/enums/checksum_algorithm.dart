/// 下载完成后用于文件完整性校验的哈希算法枚举。
///
/// Supported cryptographic hash algorithms for post-download file integrity verification.
enum ChecksumAlgorithm {
  /// MD5 摘要算法（32 位十六进制字符串）。
  ///
  /// MD5 message-digest algorithm (32-character hex string).
  md5('md5'),

  /// SHA-256 安全哈希算法（64 位十六进制字符串）。
  ///
  /// SHA-256 cryptographic hash algorithm (64-character hex string).
  sha256('sha256');

  /// 创建 [ChecksumAlgorithm] 枚举实例。
  ///
  /// Creates a [ChecksumAlgorithm] enum value.
  ///
  /// - [wireValue]：平台通道传输使用的字符串值。/ Wire string exchanged over the platform channel.
  const ChecksumAlgorithm(this.wireValue);

  /// 平台通道传输使用的字符串值。
  ///
  /// Wire string value exchanged over the platform channel.
  final String wireValue;

  /// 根据线协议字符串解析 [ChecksumAlgorithm]。
  ///
  /// Parses a [ChecksumAlgorithm] from its wire string.
  ///
  /// - [value]：平台通道字符串，大小写不敏感。/ Case-insensitive wire string value.
  /// 返回 / Returns: 匹配的校验算法；未匹配时默认返回 [ChecksumAlgorithm.sha256]。/ Matching algorithm, defaulting to [ChecksumAlgorithm.sha256].
  static ChecksumAlgorithm fromWire(String? value) {
    for (final algo in ChecksumAlgorithm.values) {
      if (algo.wireValue.toLowerCase() == value?.toLowerCase()) {
        return algo;
      }
    }
    return ChecksumAlgorithm.sha256;
  }
}
