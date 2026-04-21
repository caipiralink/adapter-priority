#include "pch.h"
#include "UnlockController.h"

#include <windows.h>
#include <appmodel.h>
#include <shellapi.h>

#include <cwchar>
#include <string>
#include <vector>

#include "../Shared/Constants.h"

namespace winrt::AdapterPriority::App::implementation {
extern HANDLE g_singleInstanceMutex;
}

namespace adapter_priority::app {

namespace {

using shared::kHelperExeName;
using shared::kPipeClientTimeoutMs;
using shared::kPipeName;

bool IsProcessElevated() {
  HANDLE token = nullptr;
  if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
    return false;
  }
  TOKEN_ELEVATION elevation{};
  DWORD size = sizeof(elevation);
  const BOOL ok = GetTokenInformation(token, TokenElevation, &elevation, sizeof(elevation), &size);
  CloseHandle(token);
  return ok != FALSE && elevation.TokenIsElevated != 0;
}

std::wstring GetOwnExePath() {
  wchar_t buffer[MAX_PATH]{};
  const DWORD len = GetModuleFileNameW(nullptr, buffer, MAX_PATH);
  if (len == 0 || len >= MAX_PATH) {
    return {};
  }
  return std::wstring(buffer, len);
}

std::wstring DirOf(const std::wstring& path) {
  const auto pos = path.find_last_of(L"\\/");
  return pos == std::wstring::npos ? std::wstring() : path.substr(0, pos);
}

std::wstring GetServerProcessPath(HANDLE pipe) {
  ULONG pid = 0;
  if (!GetNamedPipeServerProcessId(pipe, &pid) || pid == 0) {
    return {};
  }
  HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
  if (!proc) {
    return {};
  }
  wchar_t buffer[MAX_PATH]{};
  DWORD size = MAX_PATH;
  const BOOL ok = QueryFullProcessImageNameW(proc, 0, buffer, &size);
  CloseHandle(proc);
  if (!ok) {
    return {};
  }
  return std::wstring(buffer, size);
}

std::wstring GetServerPackageFullName(HANDLE pipe) {
  ULONG pid = 0;
  if (!GetNamedPipeServerProcessId(pipe, &pid) || pid == 0) {
    return {};
  }
  HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
  if (!proc) {
    return {};
  }
  UINT32 length = 0;
  LONG rc = GetPackageFullName(proc, &length, nullptr);
  if (rc != ERROR_INSUFFICIENT_BUFFER || length == 0) {
    CloseHandle(proc);
    return {};
  }
  std::vector<wchar_t> buffer(length);
  rc = GetPackageFullName(proc, &length, buffer.data());
  CloseHandle(proc);
  if (rc != ERROR_SUCCESS) {
    return {};
  }
  return std::wstring(buffer.data());
}

std::wstring GetOwnPackageFullName() {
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

// Accept the pipe server only if it is either our sibling Helper exe (custom-exe install)
// or a process sharing our MSIX package identity (packaged channel).
bool VerifyPipeServer(HANDLE pipe) {
  const std::wstring ownPackage = GetOwnPackageFullName();
  if (!ownPackage.empty()) {
    return GetServerPackageFullName(pipe) == ownPackage;
  }

  const std::wstring ownExe = GetOwnExePath();
  if (ownExe.empty()) {
    return false;
  }
  const std::wstring expected = DirOf(ownExe) + L"\\" + kHelperExeName;
  const std::wstring serverPath = GetServerProcessPath(pipe);
  if (serverPath.empty() || serverPath.size() != expected.size()) {
    return false;
  }
  return _wcsicmp(serverPath.c_str(), expected.c_str()) == 0;
}

shared::RpcResponse MakeFailure(DWORD win32Err, const wchar_t* message) {
  shared::RpcResponse r{};
  r.ok = false;
  r.win32Error = win32Err;
  r.message = message;
  return r;
}

bool OverlappedWait(HANDLE pipe, OVERLAPPED& ov, DWORD timeoutMs, DWORD& transferred) {
  const DWORD wait = WaitForSingleObject(ov.hEvent, timeoutMs);
  if (wait != WAIT_OBJECT_0) {
    CancelIoEx(pipe, &ov);
    return false;
  }
  return GetOverlappedResult(pipe, &ov, &transferred, FALSE) != FALSE;
}

}  // namespace

bool UnlockController::Unlock() {
  if (IsUnlocked()) {
    return true;
  }

  const std::wstring exePath = GetOwnExePath();
  if (exePath.empty()) {
    return false;
  }
  const std::wstring exeDir = DirOf(exePath);

  SHELLEXECUTEINFOW sei{};
  sei.cbSize = sizeof(sei);
  sei.fMask = SEE_MASK_NOCLOSEPROCESS;
  sei.lpVerb = L"runas";
  sei.lpFile = exePath.c_str();
  sei.lpDirectory = exeDir.c_str();
  sei.nShow = SW_SHOWNORMAL;

  if (winrt::AdapterPriority::App::implementation::g_singleInstanceMutex) {
    ReleaseMutex(winrt::AdapterPriority::App::implementation::g_singleInstanceMutex);
    CloseHandle(winrt::AdapterPriority::App::implementation::g_singleInstanceMutex);
    winrt::AdapterPriority::App::implementation::g_singleInstanceMutex = nullptr;
  }

  if (!ShellExecuteExW(&sei)) {
    return false;
  }

  if (sei.hProcess) {
    AllowSetForegroundWindow(GetProcessId(sei.hProcess));
    CloseHandle(sei.hProcess);
  }

  ExitProcess(0);
}

bool UnlockController::IsUnlocked() const {
  return IsProcessElevated();
}

void UnlockController::Lock() {
  // No-op: elevation is process-level, cannot be reverted.
}

shared::RpcResponse UnlockController::SendRaw(std::string_view jsonPayload) const {
  HANDLE pipe = CreateFileW(kPipeName, GENERIC_READ | GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                            FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OVERLAPPED |
                                SECURITY_SQOS_PRESENT | SECURITY_IDENTIFICATION,
                            nullptr);
  if (pipe == INVALID_HANDLE_VALUE) {
    return MakeFailure(GetLastError(), L"Service not available.");
  }

  if (!VerifyPipeServer(pipe)) {
    CloseHandle(pipe);
    return MakeFailure(ERROR_ACCESS_DENIED, L"Pipe server identity rejected.");
  }

  DWORD mode = PIPE_READMODE_MESSAGE;
  SetNamedPipeHandleState(pipe, &mode, nullptr, nullptr);

  OVERLAPPED ov{};
  ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  if (!ov.hEvent) {
    CloseHandle(pipe);
    return MakeFailure(GetLastError(), L"Pipe init failed.");
  }

  DWORD transferred = 0;
  BOOL ok = WriteFile(pipe, jsonPayload.data(), static_cast<DWORD>(jsonPayload.size()), &transferred, &ov);
  if (!ok && GetLastError() != ERROR_IO_PENDING) {
    const DWORD err = GetLastError();
    CloseHandle(ov.hEvent);
    CloseHandle(pipe);
    return MakeFailure(err, L"Pipe write failed.");
  }
  if (!ok && !OverlappedWait(pipe, ov, kPipeClientTimeoutMs, transferred)) {
    const DWORD err = GetLastError();
    CloseHandle(ov.hEvent);
    CloseHandle(pipe);
    return MakeFailure(err == 0 ? ERROR_TIMEOUT : err, L"Pipe write timed out.");
  }

  std::vector<char> responseBytes;
  responseBytes.reserve(4096);
  std::vector<char> chunk(4096);

  for (;;) {
    ResetEvent(ov.hEvent);
    DWORD readBytes = 0;
    ok = ReadFile(pipe, chunk.data(), static_cast<DWORD>(chunk.size()), &readBytes, &ov);
    const DWORD err = ok ? ERROR_SUCCESS : GetLastError();
    if (!ok && err != ERROR_IO_PENDING && err != ERROR_MORE_DATA) {
      CloseHandle(ov.hEvent);
      CloseHandle(pipe);
      return MakeFailure(err, L"Pipe read failed.");
    }
    if (!ok && err == ERROR_IO_PENDING) {
      if (!OverlappedWait(pipe, ov, kPipeClientTimeoutMs, readBytes)) {
        const DWORD waitErr = GetLastError();
        if (waitErr != ERROR_MORE_DATA) {
          CloseHandle(ov.hEvent);
          CloseHandle(pipe);
          return MakeFailure(waitErr == 0 ? ERROR_TIMEOUT : waitErr, L"Pipe read timed out.");
        }
      }
    }

    responseBytes.insert(responseBytes.end(), chunk.begin(), chunk.begin() + readBytes);
    if (ok || GetLastError() != ERROR_MORE_DATA) {
      break;
    }
  }

  CloseHandle(ov.hEvent);
  CloseHandle(pipe);

  return shared::ParseResponse(std::string_view(responseBytes.data(), responseBytes.size()));
}

shared::RpcResponse UnlockController::Send(const shared::RpcRequest& request) const {
  return SendRaw(shared::SerializeRequest(request));
}

}  // namespace adapter_priority::app
