#pragma once

#include <windows.h>
#include <appmodel.h>
#include <securitybaseapi.h>

#include <string>
#include <vector>

namespace adapter_priority::helper {

namespace detail {

struct ScopedImpersonation {
  bool active = false;
  explicit ScopedImpersonation(HANDLE pipe) { active = ImpersonateNamedPipeClient(pipe) != FALSE; }
  ~ScopedImpersonation() {
    if (active) {
      RevertToSelf();
    }
  }
  ScopedImpersonation(const ScopedImpersonation&) = delete;
  ScopedImpersonation& operator=(const ScopedImpersonation&) = delete;
};

// True if the impersonated caller is both a member of BUILTIN\Administrators AND currently
// holds an elevated token (filtered tokens under UAC return false even if the user is in the
// admin group). Clients that set SECURITY_IDENTIFICATION in the CreateFile QOS flags still
// work here — CheckTokenMembership and TokenElevation queries only require the token to be
// queryable (Identification level), not fully impersonatable. Anonymous-level tokens fail
// the TokenElevation query on their own.
[[nodiscard]] inline bool TokenIsElevatedAdmin(HANDLE threadToken) {
  DWORD needed = 0;
  TOKEN_ELEVATION elevation{};
  if (!GetTokenInformation(threadToken, TokenElevation, &elevation, sizeof(elevation), &needed) ||
      elevation.TokenIsElevated == 0) {
    return false;
  }

  BOOL isAdmin = FALSE;
  SID_IDENTIFIER_AUTHORITY ntAuthority = SECURITY_NT_AUTHORITY;
  PSID adminGroup = nullptr;
  if (!AllocateAndInitializeSid(&ntAuthority, 2, SECURITY_BUILTIN_DOMAIN_RID,
                                DOMAIN_ALIAS_RID_ADMINS, 0, 0, 0, 0, 0, 0, &adminGroup)) {
    return false;
  }
  const BOOL checkOk = CheckTokenMembership(threadToken, adminGroup, &isAdmin);
  FreeSid(adminGroup);
  return checkOk != FALSE && isAdmin != FALSE;
}

[[nodiscard]] inline std::wstring GetOwnPackageFullName() {
  UINT32 length = 0;
  const LONG rc = GetCurrentPackageFullName(&length, nullptr);
  if (rc != ERROR_INSUFFICIENT_BUFFER || length == 0) {
    return {};
  }
  std::vector<wchar_t> buffer(length);
  if (GetCurrentPackageFullName(&length, buffer.data()) != ERROR_SUCCESS) {
    return {};
  }
  return std::wstring(buffer.data());
}

[[nodiscard]] inline std::wstring GetProcessPackageFullName(DWORD pid) {
  HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
  if (!process) {
    return {};
  }
  UINT32 length = 0;
  LONG rc = GetPackageFullName(process, &length, nullptr);
  if (rc != ERROR_INSUFFICIENT_BUFFER || length == 0) {
    CloseHandle(process);
    return {};
  }
  std::vector<wchar_t> buffer(length);
  rc = GetPackageFullName(process, &length, buffer.data());
  CloseHandle(process);
  if (rc != ERROR_SUCCESS) {
    return {};
  }
  return std::wstring(buffer.data());
}

// MSIX mode: Helper runs as a full-trust child of the packaged App. `CheckTokenMembership(BA)`
// alone is insufficient because both processes carry the same user token; instead we match
// on package full name.
[[nodiscard]] inline bool ClientBelongsToSamePackage(HANDLE pipe) {
  const std::wstring ownPackage = GetOwnPackageFullName();
  if (ownPackage.empty()) {
    return false;
  }
  ULONG clientPid = 0;
  if (!GetNamedPipeClientProcessId(pipe, &clientPid)) {
    return false;
  }
  return GetProcessPackageFullName(clientPid) == ownPackage;
}

}  // namespace detail

// Accept the request if either:
//   (a) the caller holds an elevated Administrators token (custom-exe service path), OR
//   (b) we and the caller share the same MSIX package identity (packaged channel).
[[nodiscard]] inline bool IsClientAuthorized(HANDLE pipe) {
  detail::ScopedImpersonation imp(pipe);
  if (!imp.active) {
    return false;
  }

  HANDLE token = nullptr;
  if (!OpenThreadToken(GetCurrentThread(), TOKEN_QUERY, FALSE, &token)) {
    return false;
  }
  const bool admin = detail::TokenIsElevatedAdmin(token);
  CloseHandle(token);
  if (admin) {
    return true;
  }
  return detail::ClientBelongsToSamePackage(pipe);
}

}  // namespace adapter_priority::helper
