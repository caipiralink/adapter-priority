#pragma once

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <stringapiset.h>

#include <cstdint>
#include <limits>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

#include "nlohmann/json.hpp"

namespace adapter_priority::shared {

enum class RequestType : std::uint8_t {
  kUnknown = 0,
  kPing,
  kSetMetric,
  kResetAutoMetric,
  kAddPriorityRoute,
  kRemovePriorityRoute,
};

enum class AdapterKind : std::uint8_t {
  kUnknown = 0,
  kEthernet,
  kWifi,
  kCellular,
};

struct AdapterInfo {
  std::uint64_t luid = 0;
  std::uint32_t ifIndex = 0;
  AdapterKind kind = AdapterKind::kUnknown;
  std::wstring friendlyName;
  bool connected = false;
  std::uint32_t ipv4Metric = 0;
  std::uint32_t ipv6Metric = 0;
  bool autoMetricV4 = true;
  bool autoMetricV6 = true;
  std::uint32_t routeMetric = 0;
  bool hasDefaultRoute = false;
  bool hasPriorityRoute = false;
};

struct SetMetricPayload {
  std::uint64_t luid = 0;
  std::uint32_t ipv4Metric = 0;
  std::uint32_t ipv6Metric = 0;
};

struct ResetAutoMetricPayload {
  std::uint64_t luid = 0;
};

struct RoutePayload {
  std::uint64_t luid = 0;
};

struct RpcRequest {
  RequestType type = RequestType::kUnknown;
  std::optional<SetMetricPayload> setMetric;
  std::optional<ResetAutoMetricPayload> resetAutoMetric;
  std::optional<RoutePayload> addPriorityRoute;
  std::optional<RoutePayload> removePriorityRoute;
};

struct RpcResponse {
  bool ok = false;
  std::uint32_t win32Error = 0;
  std::wstring message;
};

inline std::string WideToUtf8(std::wstring_view input) {
  if (input.empty()) {
    return {};
  }
  const int required = WideCharToMultiByte(CP_UTF8, 0, input.data(), static_cast<int>(input.size()),
                                            nullptr, 0, nullptr, nullptr);
  if (required <= 0) {
    return {};
  }
  std::string out(static_cast<std::size_t>(required), '\0');
  WideCharToMultiByte(CP_UTF8, 0, input.data(), static_cast<int>(input.size()), out.data(), required,
                      nullptr, nullptr);
  return out;
}

inline std::wstring Utf8ToWide(std::string_view input) {
  if (input.empty()) {
    return {};
  }
  const int required =
      MultiByteToWideChar(CP_UTF8, 0, input.data(), static_cast<int>(input.size()), nullptr, 0);
  if (required <= 0) {
    return {};
  }
  std::wstring out(static_cast<std::size_t>(required), L'\0');
  MultiByteToWideChar(CP_UTF8, 0, input.data(), static_cast<int>(input.size()), out.data(), required);
  return out;
}

inline std::string RequestTypeToString(RequestType type) {
  switch (type) {
    case RequestType::kPing:               return "Ping";
    case RequestType::kSetMetric:          return "SetMetric";
    case RequestType::kResetAutoMetric:    return "ResetAutoMetric";
    case RequestType::kAddPriorityRoute:   return "AddPriorityRoute";
    case RequestType::kRemovePriorityRoute:return "RemovePriorityRoute";
    default:                               return "Unknown";
  }
}

inline RequestType RequestTypeFromString(std::string_view value) {
  if (value == "Ping")                return RequestType::kPing;
  if (value == "SetMetric")           return RequestType::kSetMetric;
  if (value == "ResetAutoMetric")     return RequestType::kResetAutoMetric;
  if (value == "AddPriorityRoute")    return RequestType::kAddPriorityRoute;
  if (value == "RemovePriorityRoute") return RequestType::kRemovePriorityRoute;
  return RequestType::kUnknown;
}

inline std::string SerializeRequest(const RpcRequest& request) {
  nlohmann::json j;
  j["type"] = RequestTypeToString(request.type);
  if (request.setMetric.has_value()) {
    const auto& p = request.setMetric.value();
    j["setMetric"] = {{"luid", p.luid}, {"ipv4Metric", p.ipv4Metric}, {"ipv6Metric", p.ipv6Metric}};
  }
  if (request.resetAutoMetric.has_value()) {
    j["resetAutoMetric"] = {{"luid", request.resetAutoMetric.value().luid}};
  }
  if (request.addPriorityRoute.has_value()) {
    j["addPriorityRoute"] = {{"luid", request.addPriorityRoute.value().luid}};
  }
  if (request.removePriorityRoute.has_value()) {
    j["removePriorityRoute"] = {{"luid", request.removePriorityRoute.value().luid}};
  }
  return j.dump();
}

namespace detail {

template <typename T>
std::optional<T> GetNumber(const nlohmann::json& obj, const char* key) {
  const auto it = obj.find(key);
  if (it == obj.end() || !it->is_number_integer()) {
    return std::nullopt;
  }
  // nlohmann's parser stores positive integers <= INT64_MAX as number_integer (signed); only
  // values > INT64_MAX become number_unsigned. Both paths map to the same wire format, so we
  // must accept either and then safely coerce to std::uint64_t.
  std::uint64_t value = 0;
  if (it->is_number_unsigned()) {
    value = it->template get<std::uint64_t>();
  } else {
    const auto signedValue = it->template get<std::int64_t>();
    if (signedValue < 0) {
      return std::nullopt;
    }
    value = static_cast<std::uint64_t>(signedValue);
  }
  if constexpr (!std::is_same_v<T, std::uint64_t>) {
    if (value > static_cast<std::uint64_t>((std::numeric_limits<T>::max)())) {
      return std::nullopt;
    }
  }
  return static_cast<T>(value);
}

}  // namespace detail

inline RpcRequest ParseRequest(std::string_view jsonText) {
  RpcRequest request{};
  nlohmann::json j;
  try {
    j = nlohmann::json::parse(jsonText, /*cb=*/nullptr, /*allow_exceptions=*/false);
  } catch (...) {
    return request;
  }
  if (j.is_discarded() || !j.is_object()) {
    return request;
  }

  const auto typeIt = j.find("type");
  if (typeIt == j.end() || !typeIt->is_string()) {
    return request;
  }
  request.type = RequestTypeFromString(typeIt->template get<std::string>());

  switch (request.type) {
    case RequestType::kSetMetric: {
      const auto it = j.find("setMetric");
      if (it == j.end() || !it->is_object()) break;
      const auto luid = detail::GetNumber<std::uint64_t>(*it, "luid");
      const auto v4   = detail::GetNumber<std::uint32_t>(*it, "ipv4Metric");
      const auto v6   = detail::GetNumber<std::uint32_t>(*it, "ipv6Metric");
      if (luid && v4 && v6) {
        request.setMetric = SetMetricPayload{*luid, *v4, *v6};
      }
      break;
    }
    case RequestType::kResetAutoMetric: {
      const auto it = j.find("resetAutoMetric");
      if (it == j.end() || !it->is_object()) break;
      if (const auto luid = detail::GetNumber<std::uint64_t>(*it, "luid")) {
        request.resetAutoMetric = ResetAutoMetricPayload{*luid};
      }
      break;
    }
    case RequestType::kAddPriorityRoute: {
      const auto it = j.find("addPriorityRoute");
      if (it == j.end() || !it->is_object()) break;
      if (const auto luid = detail::GetNumber<std::uint64_t>(*it, "luid")) {
        request.addPriorityRoute = RoutePayload{*luid};
      }
      break;
    }
    case RequestType::kRemovePriorityRoute: {
      const auto it = j.find("removePriorityRoute");
      if (it == j.end() || !it->is_object()) break;
      if (const auto luid = detail::GetNumber<std::uint64_t>(*it, "luid")) {
        request.removePriorityRoute = RoutePayload{*luid};
      }
      break;
    }
    default:
      break;
  }
  return request;
}

inline std::string SerializeResponse(const RpcResponse& response) {
  nlohmann::json j;
  j["ok"]         = response.ok;
  j["win32Error"] = response.win32Error;
  j["message"]    = WideToUtf8(response.message);
  return j.dump();
}

inline RpcResponse ParseResponse(std::string_view jsonText) {
  RpcResponse response{};
  nlohmann::json j;
  try {
    j = nlohmann::json::parse(jsonText, /*cb=*/nullptr, /*allow_exceptions=*/false);
  } catch (...) {
    return response;
  }
  if (j.is_discarded() || !j.is_object()) {
    return response;
  }
  if (const auto it = j.find("ok"); it != j.end() && it->is_boolean()) {
    response.ok = it->template get<bool>();
  }
  if (const auto err = detail::GetNumber<std::uint32_t>(j, "win32Error")) {
    response.win32Error = *err;
  }
  if (const auto it = j.find("message"); it != j.end() && it->is_string()) {
    response.message = Utf8ToWide(it->template get<std::string>());
  }
  return response;
}

}  // namespace adapter_priority::shared
