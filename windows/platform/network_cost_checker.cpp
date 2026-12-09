#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include "platform/network_cost_checker.h"

#include <windows.h>
#include <netlistmgr.h>
#include <objbase.h>

namespace xue_hua_navite_background_downloader {

bool NetworkCostChecker::IsCurrentNetworkMetered() {
  HRESULT hr_init = ::CoInitializeEx(nullptr, COINIT_MULTITHREADED);
  const bool should_uninit = SUCCEEDED(hr_init);
  if (FAILED(hr_init) && hr_init != RPC_E_CHANGED_MODE) {
    return false;
  }

  bool is_metered = false;
  INetworkCostManager* cost_manager = nullptr;
  HRESULT hr = ::CoCreateInstance(CLSID_NetworkListManager, nullptr,
                                  CLSCTX_ALL, IID_INetworkCostManager,
                                  reinterpret_cast<void**>(&cost_manager));
  if (SUCCEEDED(hr) && cost_manager != nullptr) {
    DWORD cost = 0;
    if (SUCCEEDED(cost_manager->GetCost(&cost, nullptr))) {
      const DWORD metered_mask = NLM_CONNECTION_COST_FIXED |
                                 NLM_CONNECTION_COST_VARIABLE |
                                 NLM_CONNECTION_COST_ROAMING |
                                 NLM_CONNECTION_COST_OVERDATALIMIT;
      is_metered = (cost & metered_mask) != 0;
    }
    cost_manager->Release();
  }

  if (should_uninit) {
    ::CoUninitialize();
  }
  return is_metered;
}

}  // namespace xue_hua_navite_background_downloader
