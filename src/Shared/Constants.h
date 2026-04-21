#pragma once

namespace adapter_priority::shared {

inline constexpr wchar_t kServiceName[] = L"AdapterPrioritySvc";
inline constexpr wchar_t kServiceDisplayName[] = L"Adapter Priority Service";
inline constexpr wchar_t kPipeName[] = L"\\\\.\\pipe\\AdapterPriority.Svc.v1";
inline constexpr wchar_t kActivatePipeFormat[] = L"\\\\.\\pipe\\AdapterPriority.App.Activate.%08X";
inline constexpr wchar_t kAppKey[] = L"SOFTWARE\\AdapterPriority";
inline constexpr wchar_t kRulesSubkey[] = L"SOFTWARE\\AdapterPriority\\Rules";
inline constexpr wchar_t kUninstallKey[] =
    L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\AdapterPriority.Manager";
inline constexpr wchar_t kPendingRebootValue[] = L"PendingReboot";
inline constexpr wchar_t kPrioritizedLuidsValue[] = L"PrioritizedLuids";
inline constexpr wchar_t kWcmPolicyKey[] =
    L"SOFTWARE\\Policies\\Microsoft\\Windows\\WcmSvc\\GroupPolicy";
inline constexpr wchar_t kWcmMinimizeValue[] = L"fMinimizeConnections";
inline constexpr wchar_t kInstallLeaf[] = L"AdapterPriority";
inline constexpr wchar_t kDisplayName[] = L"Adapter Priority Manager";
inline constexpr wchar_t kHelperExeName[] = L"AdapterPriority.Helper.exe";
inline constexpr wchar_t kAppExeName[] = L"AdapterPriority.App.exe";
inline constexpr wchar_t kUninstallExeName[] = L"AdapterPriority.Uninstall.exe";
inline constexpr wchar_t kStartMenuLinkName[] = L"Adapter Priority Manager.lnk";

inline constexpr unsigned int kMaxRpcMessageBytes = 64 * 1024;
inline constexpr unsigned int kMaxPrioritizedLuids = 1024;
inline constexpr unsigned int kPipeClientTimeoutMs = 5000;
inline constexpr unsigned int kPipeServerReadTimeoutMs = 30000;

}  // namespace adapter_priority::shared
