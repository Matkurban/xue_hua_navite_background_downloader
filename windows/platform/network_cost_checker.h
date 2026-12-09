#ifndef FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_PLATFORM_NETWORK_COST_CHECKER_H_
#define FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_PLATFORM_NETWORK_COST_CHECKER_H_

namespace xue_hua_navite_background_downloader {

/**
 * @brief Windows 网络计费状态检测器（基于 INetworkCostManager） / Windows metered-network checker via INetworkCostManager.
 */
class NetworkCostChecker {
 public:
  /**
   * @brief 检测当前活跃网络是否为按流量计费网络 / Returns true if the current network connection is metered.
   */
  static bool IsCurrentNetworkMetered();
};

}  // namespace xue_hua_navite_background_downloader

#endif  // FLUTTER_PLUGIN_XUE_HUA_NAVITE_BACKGROUND_DOWNLOADER_PLATFORM_NETWORK_COST_CHECKER_H_
