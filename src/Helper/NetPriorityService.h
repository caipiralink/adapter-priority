#pragma once

#include <windows.h>

#include <atomic>
#include <mutex>
#include <set>

#include "../App/NetApiCore.h"
#include "../Shared/Contracts.h"

namespace adapter_priority::helper {

class NetPriorityService final {
 public:
  NetPriorityService();
  ~NetPriorityService();

  NetPriorityService(const NetPriorityService&) = delete;
  NetPriorityService& operator=(const NetPriorityService&) = delete;

  [[nodiscard]] shared::RpcResponse Handle(const shared::RpcRequest& request);

  void CleanupStaleRoutes();
  void CleanupOnStop();
  void StartNetworkMonitor(HANDLE stopEvent);
  void StopNetworkMonitor();

  void OnMonitorCallback();

 private:
  void ReapplyRulesLocked();
  void LoadRulesFromRegistry();
  void SaveRulesToRegistryLocked() const;
  static void SetWcmMinimizePolicy(bool minimize);

  app::NetApiCore core_{};
  HANDLE ifChangeHandle_ = nullptr;
  HANDLE routeChangeHandle_ = nullptr;
  std::mutex rulesMutex_;
  std::set<std::uint64_t> prioritizedLuids_;
  std::atomic<bool> reapplying_{false};
  std::atomic<bool> reapplyPending_{false};
  std::atomic<bool> stopping_{false};
  std::atomic<int> inflightCallbacks_{0};
  HANDLE callbacksDrainedEvent_ = nullptr;
};

}  // namespace adapter_priority::helper
