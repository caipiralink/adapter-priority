#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "../Shared/Contracts.h"

namespace adapter_priority::app {

class NetApiCore final {
 public:
  NetApiCore() = default;

  // `outStatus` (when non-null) receives the underlying Win32 status. NO_ERROR on success, or
  // the GetAdaptersAddresses return code on failure. On failure the returned vector is empty.
  [[nodiscard]] std::vector<shared::AdapterInfo> EnumerateInterfaces(
      std::uint32_t* outStatus = nullptr) const;
  [[nodiscard]] std::uint32_t SetInterfaceMetric(std::uint64_t luid, std::uint32_t ipv4Metric,
                                                 std::uint32_t ipv6Metric) const;
  [[nodiscard]] std::uint32_t ResetAutoMetric(std::uint64_t luid) const;

  [[nodiscard]] std::uint32_t GetDefaultRouteMetric(std::uint64_t luid, std::uint32_t* outMetric) const;
  [[nodiscard]] bool HasPriorityRoute(std::uint64_t luid) const;
  [[nodiscard]] std::uint32_t AddPriorityRoute(std::uint64_t luid) const;
  [[nodiscard]] std::uint32_t RemovePriorityRoute(std::uint64_t luid) const;
  void RemoveAllPriorityRoutes() const;

 private:
  [[nodiscard]] static shared::AdapterKind DetectAdapterKind(std::uint32_t ifType, std::uint32_t tunnelType);
};

}  // namespace adapter_priority::app
