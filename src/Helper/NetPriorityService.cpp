#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif
#ifndef NTDDI_VERSION
#define NTDDI_VERSION 0x0A000000
#endif

#include <winsock2.h>
#include <ws2def.h>
#include <ws2ipdef.h>
#include <iphlpapi.h>
#include <netioapi.h>

#include "NetPriorityService.h"

#include <sddl.h>
#include <winerror.h>

#include <cstring>

#include "../Shared/Constants.h"
#include "../Shared/SecurityUtils.h"

namespace adapter_priority::helper {

namespace {

using shared::kAdminWriteUsersReadSddl;
using shared::kMaxPrioritizedLuids;
using shared::kPrioritizedLuidsValue;
using shared::kRulesSubkey;
using shared::kWcmMinimizeValue;
using shared::kWcmPolicyKey;

void WINAPI OnInterfaceChange(PVOID context, PMIB_IPINTERFACE_ROW /*row*/, MIB_NOTIFICATION_TYPE /*type*/) {
  static_cast<NetPriorityService*>(context)->OnMonitorCallback();
}

void WINAPI OnRouteChange(PVOID context, PMIB_IPFORWARD_ROW2 /*row*/, MIB_NOTIFICATION_TYPE /*type*/) {
  static_cast<NetPriorityService*>(context)->OnMonitorCallback();
}

// Opens/creates a registry key with a protected DACL so only SYSTEM and Administrators may write.
LSTATUS CreateProtectedRegistryKey(HKEY root, const wchar_t* subkey, REGSAM access, HKEY* outKey) {
  shared::SddlDescriptor descriptor(kAdminWriteUsersReadSddl);
  if (!descriptor.ok()) {
    return RegCreateKeyExW(root, subkey, 0, nullptr, 0, access, nullptr, outKey, nullptr);
  }
  SECURITY_ATTRIBUTES sa{};
  sa.nLength = sizeof(sa);
  sa.bInheritHandle = FALSE;
  sa.lpSecurityDescriptor = descriptor.get();
  return RegCreateKeyExW(root, subkey, 0, nullptr, 0, access, &sa, outKey, nullptr);
}

}  // namespace

NetPriorityService::NetPriorityService() {
  callbacksDrainedEvent_ = CreateEventW(nullptr, TRUE, TRUE, nullptr);
}

NetPriorityService::~NetPriorityService() {
  if (callbacksDrainedEvent_) {
    CloseHandle(callbacksDrainedEvent_);
  }
}

shared::RpcResponse NetPriorityService::Handle(const shared::RpcRequest& request) {
  shared::RpcResponse response{};

  switch (request.type) {
    case shared::RequestType::kPing:
      response.ok = true;
      response.message = L"Pong";
      return response;

    case shared::RequestType::kSetMetric: {
      if (!request.setMetric.has_value()) {
        response.win32Error = ERROR_INVALID_PARAMETER;
        response.message = L"Invalid SetMetric payload.";
        return response;
      }
      const auto& payload = request.setMetric.value();
      if (payload.ipv4Metric == 0 || payload.ipv6Metric == 0) {
        response.win32Error = ERROR_INVALID_PARAMETER;
        response.message = L"Metric value must be greater than zero.";
        return response;
      }
      const std::uint32_t status =
          core_.SetInterfaceMetric(payload.luid, payload.ipv4Metric, payload.ipv6Metric);
      response.ok = status == NO_ERROR;
      response.win32Error = status;
      response.message = response.ok ? L"Metric updated." : L"Metric update failed.";
      return response;
    }

    case shared::RequestType::kResetAutoMetric: {
      if (!request.resetAutoMetric.has_value()) {
        response.win32Error = ERROR_INVALID_PARAMETER;
        response.message = L"Invalid ResetAutoMetric payload.";
        return response;
      }
      const std::uint32_t status = core_.ResetAutoMetric(request.resetAutoMetric.value().luid);
      response.ok = status == NO_ERROR;
      response.win32Error = status;
      response.message = response.ok ? L"Auto metric restored." : L"Auto metric reset failed.";
      return response;
    }

    case shared::RequestType::kAddPriorityRoute: {
      if (!request.addPriorityRoute.has_value()) {
        response.win32Error = ERROR_INVALID_PARAMETER;
        response.message = L"Invalid AddPriorityRoute payload.";
        return response;
      }
      const auto luid = request.addPriorityRoute.value().luid;

      std::lock_guard lock(rulesMutex_);
      SetWcmMinimizePolicy(false);
      const std::uint32_t status = core_.AddPriorityRoute(luid);
      response.ok = status == NO_ERROR;
      response.win32Error = status;
      if (response.ok) {
        prioritizedLuids_.insert(luid);
        SaveRulesToRegistryLocked();
        response.message = L"Priority route added.";
      } else {
        response.message = L"Priority route add failed.";
      }
      return response;
    }

    case shared::RequestType::kRemovePriorityRoute: {
      if (!request.removePriorityRoute.has_value()) {
        response.win32Error = ERROR_INVALID_PARAMETER;
        response.message = L"Invalid RemovePriorityRoute payload.";
        return response;
      }
      const auto luid = request.removePriorityRoute.value().luid;

      std::lock_guard lock(rulesMutex_);
      const std::uint32_t status = core_.RemovePriorityRoute(luid);
      response.ok = status == NO_ERROR;
      response.win32Error = status;
      if (response.ok) {
        prioritizedLuids_.erase(luid);
        SaveRulesToRegistryLocked();
        if (prioritizedLuids_.empty()) {
          SetWcmMinimizePolicy(true);
        }
        response.message = L"Priority route removed.";
      } else {
        response.message = L"Priority route remove failed.";
      }
      return response;
    }

    default:
      response.win32Error = ERROR_NOT_SUPPORTED;
      response.message = L"Unsupported request.";
      return response;
  }
}

void NetPriorityService::CleanupStaleRoutes() {
  LoadRulesFromRegistry();
  core_.RemoveAllPriorityRoutes();

  std::lock_guard lock(rulesMutex_);
  if (!prioritizedLuids_.empty()) {
    SetWcmMinimizePolicy(false);
    for (const auto luid : prioritizedLuids_) {
      (void)core_.AddPriorityRoute(luid);
    }
  }
}

void NetPriorityService::CleanupOnStop() {
  core_.RemoveAllPriorityRoutes();
  SetWcmMinimizePolicy(true);
}

void NetPriorityService::StartNetworkMonitor(HANDLE /*stopEvent*/) {
  stopping_.store(false);
  if (callbacksDrainedEvent_) {
    SetEvent(callbacksDrainedEvent_);
  }
  NotifyIpInterfaceChange(AF_UNSPEC, OnInterfaceChange, this, FALSE, &ifChangeHandle_);
  NotifyRouteChange2(AF_INET, OnRouteChange, this, FALSE, &routeChangeHandle_);
}

void NetPriorityService::StopNetworkMonitor() {
  stopping_.store(true);

  if (ifChangeHandle_) {
    CancelMibChangeNotify2(ifChangeHandle_);
    ifChangeHandle_ = nullptr;
  }
  if (routeChangeHandle_) {
    CancelMibChangeNotify2(routeChangeHandle_);
    routeChangeHandle_ = nullptr;
  }

  // Drain any callbacks that slipped in past the cancel.
  if (callbacksDrainedEvent_) {
    while (inflightCallbacks_.load() > 0) {
      if (WaitForSingleObject(callbacksDrainedEvent_, 2000) != WAIT_OBJECT_0) {
        break;
      }
    }
  }
}

void NetPriorityService::OnMonitorCallback() {
  inflightCallbacks_.fetch_add(1);
  if (callbacksDrainedEvent_) {
    ResetEvent(callbacksDrainedEvent_);
  }

  if (!stopping_.load()) {
    if (reapplying_.exchange(true)) {
      reapplyPending_.store(true);
    } else {
      do {
        reapplyPending_.store(false);
        ReapplyRulesLocked();
      } while (reapplyPending_.exchange(false));
      reapplying_.store(false);
    }
  }

  if (inflightCallbacks_.fetch_sub(1) == 1) {
    if (callbacksDrainedEvent_) {
      SetEvent(callbacksDrainedEvent_);
    }
  }
}

void NetPriorityService::ReapplyRulesLocked() {
  std::lock_guard lock(rulesMutex_);
  for (const auto luid : prioritizedLuids_) {
    (void)core_.AddPriorityRoute(luid);
  }
}

void NetPriorityService::LoadRulesFromRegistry() {
  HKEY key = nullptr;
  if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, kRulesSubkey, 0, KEY_READ, &key) != ERROR_SUCCESS) {
    return;
  }

  DWORD dataSize = 0;
  if (RegGetValueW(key, nullptr, kPrioritizedLuidsValue, RRF_RT_REG_BINARY, nullptr, nullptr, &dataSize) !=
      ERROR_SUCCESS) {
    RegCloseKey(key);
    return;
  }
  if (dataSize == 0 || dataSize % sizeof(std::uint64_t) != 0 ||
      dataSize > kMaxPrioritizedLuids * sizeof(std::uint64_t)) {
    RegCloseKey(key);
    return;
  }

  std::vector<std::uint64_t> data(dataSize / sizeof(std::uint64_t));
  if (RegGetValueW(key, nullptr, kPrioritizedLuidsValue, RRF_RT_REG_BINARY, nullptr, data.data(),
                   &dataSize) == ERROR_SUCCESS) {
    std::lock_guard lock(rulesMutex_);
    prioritizedLuids_.clear();
    prioritizedLuids_.insert(data.begin(), data.end());
  }
  RegCloseKey(key);
}

void NetPriorityService::SaveRulesToRegistryLocked() const {
  HKEY key = nullptr;
  if (CreateProtectedRegistryKey(HKEY_LOCAL_MACHINE, kRulesSubkey, KEY_WRITE, &key) != ERROR_SUCCESS) {
    return;
  }

  std::vector<std::uint64_t> data(prioritizedLuids_.begin(), prioritizedLuids_.end());
  RegSetValueExW(key, kPrioritizedLuidsValue, 0, REG_BINARY, reinterpret_cast<const BYTE*>(data.data()),
                 static_cast<DWORD>(data.size() * sizeof(std::uint64_t)));
  RegCloseKey(key);
}

void NetPriorityService::SetWcmMinimizePolicy(bool minimize) {
  if (minimize) {
    RegDeleteKeyValueW(HKEY_LOCAL_MACHINE, kWcmPolicyKey, kWcmMinimizeValue);
    return;
  }
  HKEY key = nullptr;
  if (CreateProtectedRegistryKey(HKEY_LOCAL_MACHINE, kWcmPolicyKey, KEY_WRITE, &key) == ERROR_SUCCESS) {
    DWORD value = 0;
    RegSetValueExW(key, kWcmMinimizeValue, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&value),
                   sizeof(value));
    RegCloseKey(key);
  }
}

}  // namespace adapter_priority::helper
