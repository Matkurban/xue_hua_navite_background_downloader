#ifndef FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_HTTP_WINHTTP_ASYNC_REQUEST_H_
#define FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_HTTP_WINHTTP_ASYNC_REQUEST_H_

#include <atomic>
#include <cstdint>
#include <map>
#include <memory>
#include <string>

#include "concurrency/worker_control.h"

namespace xue_hua_navite_background_downloader {

/**
 * @brief 基于 WINHTTP_FLAG_ASYNC 的可立即取消 WinHTTP 异步请求包装器 / Cancellable WINHTTP_FLAG_ASYNC request wrapper.
 */
class WinHttpAsyncRequest {
 public:
  WinHttpAsyncRequest(const std::shared_ptr<WorkerControl>& control,
                      const std::atomic<bool>& shutting_down,
                      const std::atomic<bool>* abort_flag = nullptr);
  ~WinHttpAsyncRequest();

  WinHttpAsyncRequest(const WinHttpAsyncRequest&) = delete;
  WinHttpAsyncRequest& operator=(const WinHttpAsyncRequest&) = delete;

  /**
   * @brief 打开、配置并异步发送请求且等待响应头到达 / Opens, sends, and awaits response headers asynchronously.
   */
  bool OpenSendAndReceive(void* h_connect,
                          const std::string& verb,
                          const std::wstring& url_path,
                          bool is_https,
                          int max_redirects,
                          int connect_timeout_ms,
                          int read_timeout_ms,
                          const std::map<std::string, std::string>& base_headers,
                          const std::map<std::string, std::string>& extra_headers,
                          const std::string& body);

  /**
   * @brief 查询 HTTP 状态码 / Queries HTTP status code.
   */
  int QueryStatusCode() const;

  /**
   * @brief 查询 Content-Length 响应头（未知返回 -1） / Queries Content-Length header (-1 if unknown).
   */
  int64_t QueryContentLength() const;

  /**
   * @brief 查询指定自定义或标准响应头 / Queries a custom or standard response header.
   */
  std::string QueryHeader(const wchar_t* name) const;

  /**
   * @brief 异步读取一块响应体数据 / Asynchronously reads a chunk of response body data.
   * @param buffer 输出缓冲区 / Output buffer.
   * @param max_bytes 最大读取字节数 / Maximum bytes to read.
   * @param out_bytes_read 实际读取字节数（0 表示正常 EOF） / Actual bytes read (0 on EOF).
   * @return 成功读取或到达 EOF 返回 true；出错或被取消返回 false / True on data or clean EOF; false on error/cancel.
   */
  bool ReadChunk(char* buffer,
                 uint32_t max_bytes,
                 uint32_t* out_bytes_read,
                 int read_timeout_ms);

  /**
   * @brief 关闭请求句柄并等待 WinHTTP 回调彻底解绑 / Closes the request handle and awaits HANDLE_CLOSING.
   */
  void Close();

  bool IsValid() const { return request_handle_ != nullptr; }

 private:
  static void __stdcall StatusCallback(void* h_internet,
                                       uintptr_t context,
                                       unsigned long status,
                                       void* status_info,
                                       unsigned long status_info_len);

  bool WaitForEvent(int timeout_ms);
  void OnStatus(unsigned long status,
                void* status_info,
                unsigned long status_info_len);

  std::shared_ptr<WorkerControl> control_;
  const std::atomic<bool>& shutting_down_;
  const std::atomic<bool>* abort_flag_ = nullptr;
  void* request_handle_ = nullptr;
  void* op_event_ = nullptr;
  void* closing_event_ = nullptr;
  std::atomic<bool> callback_installed_{false};
  std::atomic<bool> op_failed_{false};
  std::atomic<uint32_t> last_read_bytes_{0};
  std::string request_body_;
};

}  // namespace xue_hua_navite_background_downloader

#endif  // FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_HTTP_WINHTTP_ASYNC_REQUEST_H_
