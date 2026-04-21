#include "NetApiCore.h"

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif

#ifndef NTDDI_VERSION
#define NTDDI_VERSION 0x0A000000
#endif

#include <winsock2.h>
#include <ws2def.h>
#include <ws2ipdef.h>
#include <ifdef.h>
#include <iphlpapi.h>
#include <iprtrmib.h>
#include <netiodef.h>
#include <netioapi.h>
#include <winerror.h>

#include <algorithm>
#include <vector>

#pragma comment(lib, "iphlpapi.lib")
#pragma comment(lib, "ws2_32.lib")

namespace adapter_priority::app {

namespace {

std::uint32_t ReadMetricForFamily(const NET_LUID& luid, ADDRESS_FAMILY family, bool* automaticMetric) {
  MIB_IPINTERFACE_ROW row{};
  InitializeIpInterfaceEntry(&row);
  row.Family = family;
  row.InterfaceLuid = luid;

  const ULONG status = GetIpInterfaceEntry(&row);
  if (status != NO_ERROR) {
    return 0;
  }

  if (automaticMetric != nullptr) {
    *automaticMetric = row.UseAutomaticMetric != FALSE;
  }
  return row.Metric;
}

ULONG SetMetricForFamily(const NET_LUID& luid, ADDRESS_FAMILY family, std::uint32_t metric) {
  MIB_IPINTERFACE_ROW row{};
  InitializeIpInterfaceEntry(&row);
  row.Family = family;
  row.InterfaceLuid = luid;

  ULONG status = GetIpInterfaceEntry(&row);
  if (status != NO_ERROR) {
    return status;
  }

  row.SitePrefixLength = 0;
  row.UseAutomaticMetric = FALSE;
  row.Metric = metric;
  status = SetIpInterfaceEntry(&row);
  return status;
}

}  // namespace

shared::AdapterKind NetApiCore::DetectAdapterKind(std::uint32_t ifType, std::uint32_t tunnelType) {
  if (ifType == IF_TYPE_IEEE80211) {
    return shared::AdapterKind::kWifi;
  }
  if (ifType == IF_TYPE_WWANPP || ifType == IF_TYPE_WWANPP2) {
    return shared::AdapterKind::kCellular;
  }
  if (tunnelType != TUNNEL_TYPE_NONE) {
    return shared::AdapterKind::kUnknown;
  }
  if (ifType == IF_TYPE_ETHERNET_CSMACD || ifType == IF_TYPE_GIGABITETHERNET ||
      ifType == IF_TYPE_FASTETHER || ifType == IF_TYPE_FASTETHER_FX) {
    return shared::AdapterKind::kEthernet;
  }
  return shared::AdapterKind::kUnknown;
}

std::vector<shared::AdapterInfo> NetApiCore::EnumerateInterfaces(std::uint32_t* outStatus) const {
  std::vector<shared::AdapterInfo> result;

  ULONG bufferLength = 15 * 1024;
  std::vector<unsigned char> buffer(bufferLength);
  PIP_ADAPTER_ADDRESSES addresses = reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buffer.data());

  constexpr ULONG flags = GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER;
  ULONG status = GetAdaptersAddresses(AF_UNSPEC, flags, nullptr, addresses, &bufferLength);

  // Retry on buffer-size races (adapter appeared between the size query and the fill).
  for (int attempt = 0; attempt < 3 && status == ERROR_BUFFER_OVERFLOW; ++attempt) {
    buffer.resize(bufferLength);
    addresses = reinterpret_cast<PIP_ADAPTER_ADDRESSES>(buffer.data());
    status = GetAdaptersAddresses(AF_UNSPEC, flags, nullptr, addresses, &bufferLength);
  }

  if (outStatus) {
    *outStatus = static_cast<std::uint32_t>(status);
  }
  if (status != NO_ERROR) {
    return result;
  }

  for (PIP_ADAPTER_ADDRESSES current = addresses; current != nullptr; current = current->Next) {
    if (current->IfType == IF_TYPE_SOFTWARE_LOOPBACK) {
      continue;
    }
    if (current->TunnelType != TUNNEL_TYPE_NONE) {
      continue;
    }

    shared::AdapterInfo info{};
    info.luid = static_cast<std::uint64_t>(current->Luid.Value);
    info.ifIndex = current->IfIndex;
    info.kind = DetectAdapterKind(current->IfType, current->TunnelType);
    info.friendlyName = current->FriendlyName == nullptr ? L"" : current->FriendlyName;
    info.connected = current->OperStatus == IfOperStatusUp;
    info.ipv4Metric = ReadMetricForFamily(current->Luid, AF_INET, &info.autoMetricV4);
    info.ipv6Metric = ReadMetricForFamily(current->Luid, AF_INET6, &info.autoMetricV6);
    info.hasDefaultRoute = (GetDefaultRouteMetric(info.luid, &info.routeMetric) == NO_ERROR);
    info.hasPriorityRoute = HasPriorityRoute(info.luid);
    result.emplace_back(std::move(info));
  }

  std::sort(result.begin(), result.end(), [](const shared::AdapterInfo& lhs, const shared::AdapterInfo& rhs) {
    return lhs.ipv4Metric < rhs.ipv4Metric;
  });
  return result;
}

std::uint32_t NetApiCore::SetInterfaceMetric(std::uint64_t luid, std::uint32_t ipv4Metric,
                                             std::uint32_t ipv6Metric) const {
  NET_LUID netLuid{};
  netLuid.Value = luid;

  const ULONG v4 = SetMetricForFamily(netLuid, AF_INET, ipv4Metric);
  if (v4 != NO_ERROR) {
    return v4;
  }

  const ULONG v6 = SetMetricForFamily(netLuid, AF_INET6, ipv6Metric);
  if (v6 != NO_ERROR) {
    return v6;
  }
  return NO_ERROR;
}

namespace {

ULONG ResetAutoMetricForFamily(const NET_LUID& luid, ADDRESS_FAMILY family) {
  MIB_IPINTERFACE_ROW row{};
  InitializeIpInterfaceEntry(&row);
  row.Family = family;
  row.InterfaceLuid = luid;

  ULONG status = GetIpInterfaceEntry(&row);
  if (status != NO_ERROR) {
    return status;
  }

  row.SitePrefixLength = 0;
  row.UseAutomaticMetric = TRUE;
  row.Metric = 0;
  return SetIpInterfaceEntry(&row);
}

}  // namespace

std::uint32_t NetApiCore::ResetAutoMetric(std::uint64_t luid) const {
  NET_LUID netLuid{};
  netLuid.Value = luid;

  const ULONG v4 = ResetAutoMetricForFamily(netLuid, AF_INET);
  if (v4 != NO_ERROR) {
    return v4;
  }

  const ULONG v6 = ResetAutoMetricForFamily(netLuid, AF_INET6);
  if (v6 != NO_ERROR) {
    return v6;
  }
  return NO_ERROR;
}

namespace {

bool IsOurSplitRoute(const MIB_IPFORWARD_ROW2& row) {
  if (row.DestinationPrefix.PrefixLength != 1) return false;
  if (row.DestinationPrefix.Prefix.si_family != AF_INET) return false;
  const ULONG addr = ntohl(row.DestinationPrefix.Prefix.Ipv4.sin_addr.S_un.S_addr);
  return addr == 0x00000000 || addr == 0x80000000;
}

}  // namespace

std::uint32_t NetApiCore::GetDefaultRouteMetric(std::uint64_t luid, std::uint32_t* outMetric) const {
  PMIB_IPFORWARD_TABLE2 table = nullptr;
  ULONG status = GetIpForwardTable2(AF_INET, &table);
  if (status != NO_ERROR) {
    return status;
  }

  NET_LUID netLuid{};
  netLuid.Value = luid;

  for (ULONG i = 0; i < table->NumEntries; ++i) {
    const auto& row = table->Table[i];
    if (row.DestinationPrefix.PrefixLength == 0 && row.InterfaceLuid.Value == netLuid.Value) {
      if (outMetric) {
        *outMetric = row.Metric;
      }
      FreeMibTable(table);
      return NO_ERROR;
    }
  }

  FreeMibTable(table);
  return ERROR_NOT_FOUND;
}

bool NetApiCore::HasPriorityRoute(std::uint64_t luid) const {
  PMIB_IPFORWARD_TABLE2 table = nullptr;
  if (GetIpForwardTable2(AF_INET, &table) != NO_ERROR) {
    return false;
  }

  NET_LUID netLuid{};
  netLuid.Value = luid;

  for (ULONG i = 0; i < table->NumEntries; ++i) {
    const auto& row = table->Table[i];
    if (IsOurSplitRoute(row) && row.InterfaceLuid.Value == netLuid.Value) {
      FreeMibTable(table);
      return true;
    }
  }

  FreeMibTable(table);
  return false;
}

std::uint32_t NetApiCore::AddPriorityRoute(std::uint64_t luid) const {
  if (HasPriorityRoute(luid)) {
    return NO_ERROR;
  }

  PMIB_IPFORWARD_TABLE2 table = nullptr;
  ULONG status = GetIpForwardTable2(AF_INET, &table);
  if (status != NO_ERROR) {
    return status;
  }

  NET_LUID netLuid{};
  netLuid.Value = luid;

  MIB_IPFORWARD_ROW2 templateRoute{};
  bool found = false;
  for (ULONG i = 0; i < table->NumEntries; ++i) {
    const auto& row = table->Table[i];
    if (row.DestinationPrefix.PrefixLength == 0 && row.InterfaceLuid.Value == netLuid.Value) {
      templateRoute = row;
      found = true;
      break;
    }
  }
  FreeMibTable(table);

  if (!found) {
    return ERROR_NOT_FOUND;
  }

  // Remove any existing split routes from other interfaces first
  RemoveAllPriorityRoutes();

  MIB_IPFORWARD_ROW2 route1 = templateRoute;
  route1.DestinationPrefix.PrefixLength = 1;
  route1.DestinationPrefix.Prefix.Ipv4.sin_addr.S_un.S_addr = 0;
  route1.Metric = 0;
  route1.Protocol = MIB_IPPROTO_NETMGMT;

  ULONG r1 = CreateIpForwardEntry2(&route1);
  if (r1 != NO_ERROR && r1 != ERROR_OBJECT_ALREADY_EXISTS) {
    return r1;
  }

  MIB_IPFORWARD_ROW2 route2 = templateRoute;
  route2.DestinationPrefix.PrefixLength = 1;
  route2.DestinationPrefix.Prefix.Ipv4.sin_addr.S_un.S_addr = htonl(0x80000000UL);
  route2.Metric = 0;
  route2.Protocol = MIB_IPPROTO_NETMGMT;

  ULONG r2 = CreateIpForwardEntry2(&route2);
  if (r2 != NO_ERROR && r2 != ERROR_OBJECT_ALREADY_EXISTS) {
    DeleteIpForwardEntry2(&route1);
    return r2;
  }

  return NO_ERROR;
}

std::uint32_t NetApiCore::RemovePriorityRoute(std::uint64_t luid) const {
  PMIB_IPFORWARD_TABLE2 table = nullptr;
  ULONG status = GetIpForwardTable2(AF_INET, &table);
  if (status != NO_ERROR) {
    return status;
  }

  NET_LUID netLuid{};
  netLuid.Value = luid;

  for (ULONG i = 0; i < table->NumEntries; ++i) {
    const auto& row = table->Table[i];
    if (IsOurSplitRoute(row) && row.InterfaceLuid.Value == netLuid.Value) {
      DeleteIpForwardEntry2(&row);
    }
  }

  FreeMibTable(table);
  return NO_ERROR;
}

void NetApiCore::RemoveAllPriorityRoutes() const {
  PMIB_IPFORWARD_TABLE2 table = nullptr;
  if (GetIpForwardTable2(AF_INET, &table) != NO_ERROR) {
    return;
  }

  for (ULONG i = 0; i < table->NumEntries; ++i) {
    const auto& row = table->Table[i];
    if (IsOurSplitRoute(row)) {
      DeleteIpForwardEntry2(&row);
    }
  }

  FreeMibTable(table);
}

}  // namespace adapter_priority::app
