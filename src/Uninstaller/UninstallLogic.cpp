#include "pch.h"

#include "UninstallLogic.h"

#include <ShlObj_core.h>
#include <TlHelp32.h>
#include <Windows.h>
#include <combaseapi.h>
#include <shellapi.h>
#include <winsvc.h>

#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

#include "../Shared/Constants.h"
#include "../Shared/SecurityUtils.h"

namespace adapter_priority::uninstall {

namespace fs = std::filesystem;

using shared::kAdminSystemOnlySddl;
using shared::kAppExeName;
using shared::kAppKey;
using shared::kInstallLeaf;
using shared::kPendingRebootValue;
using shared::kRulesSubkey;
using shared::kServiceName;
using shared::kStartMenuLinkName;
using shared::kUninstallExeName;
using shared::kUninstallKey;

namespace {

constexpr wchar_t kStage2Flag[]      = L"--stage2";
constexpr wchar_t kExitEventFlag[]   = L"--exit-event";
constexpr wchar_t kEventNamePrefix[] = L"Local\\AdapterPriority.Stage1Done.";
constexpr DWORD   kStage1WaitMs      = 15000;

// Keeps the stage1-exit event alive from LaunchStage2 through process exit. An atexit handler
// signals it last-thing so stage2 knows stage1 has fully released its file locks before
// attempting to delete the install directory. Static-duration so there is no ownership to pass.
HANDLE g_stage1ExitEvent = nullptr;

void CALLBACK SignalStage1Exit() {
  if (g_stage1ExitEvent) {
    SetEvent(g_stage1ExitEvent);
  }
}

std::wstring GenerateGuidString() {
  GUID guid{};
  if (FAILED(CoCreateGuid(&guid))) {
    wchar_t fallback[32]{};
    swprintf_s(fallback, L"%08X%08X", GetCurrentProcessId(), GetTickCount());
    return fallback;
  }
  wchar_t guidStr[40]{};
  StringFromGUID2(guid, guidStr, 40);
  std::wstring out(guidStr);
  if (!out.empty() && out.front() == L'{') out.erase(0, 1);
  if (!out.empty() && out.back() == L'}') out.pop_back();
  return out;
}

fs::path ProgramDataRoot() {
  PWSTR raw = nullptr;
  if (FAILED(SHGetKnownFolderPath(FOLDERID_ProgramData, 0, nullptr, &raw))) {
    return fs::path(L"C:\\ProgramData");
  }
  fs::path result = raw;
  CoTaskMemFree(raw);
  return result;
}

bool IsReparsePoint(const fs::path& p) {
  const DWORD attr = GetFileAttributesW(p.c_str());
  return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
}

bool RemoveTreeGuarded(const fs::path& root) {
  std::error_code ec;
  if (!fs::exists(root, ec)) return true;
  if (IsReparsePoint(root)) {
    return RemoveDirectoryW(root.c_str()) != FALSE || DeleteFileW(root.c_str()) != FALSE;
  }
  for (fs::directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end;
       it != end; ++it) {
    if (ec) break;
    const auto& entry = *it;
    const auto& p = entry.path();
    if (IsReparsePoint(p)) {
      if (entry.is_directory(ec)) {
        RemoveDirectoryW(p.c_str());
      } else {
        DeleteFileW(p.c_str());
      }
    } else if (entry.is_directory(ec)) {
      RemoveTreeGuarded(p);
    } else {
      SetFileAttributesW(p.c_str(), FILE_ATTRIBUTE_NORMAL);
      DeleteFileW(p.c_str());
    }
  }
  RemoveDirectoryW(root.c_str());
  return !fs::exists(root, ec);
}

bool ProcessIsFromDir(DWORD pid, const std::wstring& expectedDir, const wchar_t* expectedName) {
  HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
  if (!proc) return false;
  wchar_t buffer[MAX_PATH]{};
  DWORD size = MAX_PATH;
  const BOOL ok = QueryFullProcessImageNameW(proc, 0, buffer, &size);
  CloseHandle(proc);
  if (!ok) return false;
  const std::wstring expected = expectedDir + L"\\" + expectedName;
  return _wcsicmp(buffer, expected.c_str()) == 0;
}

std::wstring QuoteForCommandLine(const std::wstring& value) {
  std::wstring out = L"\"";
  for (wchar_t ch : value) {
    if (ch == L'"') {
      out.append(L"\\\"");
    } else {
      out.push_back(ch);
    }
  }
  out.push_back(L'"');
  return out;
}

}  // namespace

std::wstring UninstallLogic::ExePath() const {
  wchar_t path[MAX_PATH]{};
  const DWORD len = GetModuleFileNameW(nullptr, path, MAX_PATH);
  if (len == 0 || len >= MAX_PATH) {
    return {};
  }
  return std::wstring(path, len);
}

std::wstring UninstallLogic::ExeDir() const {
  const std::wstring path = ExePath();
  const std::size_t pos = path.find_last_of(L"\\/");
  return pos == std::wstring::npos ? L"." : path.substr(0, pos);
}

std::wstring UninstallLogic::InstallDirFromRegistry() const {
  HKEY key = nullptr;
  if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, kUninstallKey, 0, KEY_READ, &key) != ERROR_SUCCESS) {
    return {};
  }
  wchar_t buf[MAX_PATH]{};
  DWORD size = sizeof(buf);
  DWORD type = 0;
  RegQueryValueExW(key, L"InstallLocation", nullptr, &type, reinterpret_cast<BYTE*>(buf), &size);
  RegCloseKey(key);
  if (type != REG_SZ || size <= sizeof(wchar_t)) {
    return {};
  }
  return std::wstring(buf);
}

std::wstring UninstallLogic::StartMenuShortcutPath() const {
  PWSTR raw = nullptr;
  if (FAILED(SHGetKnownFolderPath(FOLDERID_CommonPrograms, 0, nullptr, &raw))) {
    return {};
  }
  const std::wstring path = std::wstring(raw) + L"\\" + kStartMenuLinkName;
  CoTaskMemFree(raw);
  return path;
}

bool UninstallLogic::KillAppProcesses(const std::wstring& installDir) const {
  HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
  if (snapshot == INVALID_HANDLE_VALUE) return false;

  PROCESSENTRY32W entry{};
  entry.dwSize = sizeof(entry);
  if (!Process32FirstW(snapshot, &entry)) {
    CloseHandle(snapshot);
    return false;
  }

  const DWORD selfPid = GetCurrentProcessId();
  std::vector<HANDLE> handles;
  do {
    if (entry.th32ProcessID == selfPid) continue;
    if (_wcsicmp(entry.szExeFile, kAppExeName) != 0) continue;
    if (!installDir.empty() && !ProcessIsFromDir(entry.th32ProcessID, installDir, kAppExeName)) continue;
    HANDLE proc = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, entry.th32ProcessID);
    if (!proc) continue;
    TerminateProcess(proc, 0);
    handles.push_back(proc);
  } while (Process32NextW(snapshot, &entry));
  CloseHandle(snapshot);

  for (HANDLE h : handles) {
    WaitForSingleObject(h, 5000);
    CloseHandle(h);
  }
  return true;
}

bool UninstallLogic::LaunchStage2(const std::wstring& installDir, std::wstring& error) const {
  const std::wstring guid = GenerateGuidString();
  const fs::path stageRoot = ProgramDataRoot() / kInstallLeaf / (std::wstring(L"stage2-") + guid);

  std::error_code ec;
  fs::create_directories(stageRoot, ec);
  if (ec) {
    error = L"Failed to create stage2 staging directory.";
    return false;
  }
  // Lock the staging dir down before copying anything into it.
  const DWORD aclStatus = shared::ApplyDaclFromSddl(stageRoot.wstring(), kAdminSystemOnlySddl);
  if (aclStatus != ERROR_SUCCESS) {
    error = L"Failed to apply stage2 ACL (err=" + std::to_wstring(aclStatus) + L")";
    RemoveTreeGuarded(stageRoot);
    return false;
  }

  const fs::path srcDir = fs::path(ExeDir());
  try {
    for (const auto& entry : fs::directory_iterator(srcDir)) {
      if (!entry.is_regular_file() || IsReparsePoint(entry.path())) continue;
      const auto dst = stageRoot / entry.path().filename();
      fs::copy_file(entry.path(), dst, fs::copy_options::overwrite_existing);
    }
  } catch (...) {
    error = L"Failed to copy stage2 payload.";
    RemoveTreeGuarded(stageRoot);
    return false;
  }

  const fs::path stageExe = stageRoot / kUninstallExeName;
  if (!fs::exists(stageExe)) {
    error = L"Stage2 executable missing after copy.";
    RemoveTreeGuarded(stageRoot);
    return false;
  }

  const std::wstring eventName = std::wstring(kEventNamePrefix) + guid;
  g_stage1ExitEvent = CreateEventW(nullptr, TRUE, FALSE, eventName.c_str());
  if (!g_stage1ExitEvent) {
    error = L"Failed to create stage1 exit event.";
    RemoveTreeGuarded(stageRoot);
    return false;
  }
  static bool atexitRegistered = false;
  if (!atexitRegistered) {
    std::atexit(SignalStage1Exit);
    atexitRegistered = true;
  }

  std::wstring cmd = QuoteForCommandLine(stageExe.wstring());
  cmd += L" ";
  cmd += kStage2Flag;
  cmd += L" ";
  cmd += QuoteForCommandLine(installDir);
  cmd += L" ";
  cmd += kExitEventFlag;
  cmd += L" ";
  cmd += QuoteForCommandLine(eventName);

  STARTUPINFOW si{};
  si.cb = sizeof(si);
  PROCESS_INFORMATION pi{};
  if (!CreateProcessW(nullptr, cmd.data(), nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi)) {
    error = L"Failed to launch stage2 (error=" + std::to_wstring(GetLastError()) + L")";
    RemoveTreeGuarded(stageRoot);
    return false;
  }
  CloseHandle(pi.hProcess);
  CloseHandle(pi.hThread);
  return true;
}

bool UninstallLogic::RemoveUninstallRegistry(std::wstring& error) const {
  const LONG status = RegDeleteTreeW(HKEY_LOCAL_MACHINE, kUninstallKey);
  if (status == ERROR_SUCCESS || status == ERROR_FILE_NOT_FOUND) {
    return true;
  }
  error = L"Failed to remove uninstall registry entry.";
  return false;
}

bool UninstallLogic::RemoveShortcut(std::wstring& error) const {
  const std::wstring shortcut = StartMenuShortcutPath();
  if (shortcut.empty()) return true;
  if (!DeleteFileW(shortcut.c_str())) {
    const DWORD last = GetLastError();
    if (last != ERROR_FILE_NOT_FOUND) {
      error = L"Failed to remove Start Menu shortcut.";
      return false;
    }
  }
  return true;
}

bool UninstallLogic::StopAndDeleteService(std::wstring& error) const {
  SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
  if (!scm) {
    error = L"Cannot open SCM.";
    return false;
  }

  SC_HANDLE svc = OpenServiceW(scm, kServiceName, SERVICE_STOP | SERVICE_QUERY_STATUS | DELETE);
  if (!svc) {
    const DWORD err = GetLastError();
    CloseServiceHandle(scm);
    if (err == ERROR_SERVICE_DOES_NOT_EXIST) return true;
    error = L"Cannot open service.";
    return false;
  }

  SERVICE_STATUS status{};
  if (ControlService(svc, SERVICE_CONTROL_STOP, &status)) {
    constexpr int kMaxWaitMs = 10000;
    constexpr int kPollMs = 500;
    int waited = 0;
    bool stopped = false;
    while (waited < kMaxWaitMs && !stopped) {
      SERVICE_STATUS_PROCESS ssp{};
      DWORD needed = 0;
      if (QueryServiceStatusEx(svc, SC_STATUS_PROCESS_INFO, reinterpret_cast<LPBYTE>(&ssp), sizeof(ssp),
                               &needed) &&
          ssp.dwCurrentState == SERVICE_STOPPED) {
        stopped = true;
        break;
      }
      Sleep(kPollMs);
      waited += kPollMs;
    }
    if (!stopped) {
      SERVICE_STATUS_PROCESS ssp{};
      DWORD needed = 0;
      if (QueryServiceStatusEx(svc, SC_STATUS_PROCESS_INFO, reinterpret_cast<LPBYTE>(&ssp), sizeof(ssp),
                               &needed) &&
          ssp.dwCurrentState != SERVICE_STOPPED && ssp.dwProcessId != 0) {
        HANDLE proc = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, ssp.dwProcessId);
        if (proc) {
          TerminateProcess(proc, 1);
          WaitForSingleObject(proc, 5000);
          CloseHandle(proc);
        }
      }
    }
  }

  DeleteService(svc);
  CloseServiceHandle(svc);
  CloseServiceHandle(scm);
  return true;
}

bool UninstallLogic::RemoveRulesSubkey(std::wstring& error) const {
  const LONG status = RegDeleteTreeW(HKEY_LOCAL_MACHINE, kRulesSubkey);
  if (status == ERROR_SUCCESS || status == ERROR_FILE_NOT_FOUND) {
    return true;
  }
  error = L"Failed to remove rules registry subkey.";
  return false;
}

void UninstallLogic::ScheduleDeleteOnReboot(const std::wstring& dir) {
  std::error_code ec;
  try {
    // Walk depth-first, files before directories, honoring reparse points as leaves.
    std::vector<fs::path> files;
    std::vector<fs::path> dirs;
    for (const auto& entry :
         fs::recursive_directory_iterator(dir, fs::directory_options::skip_permission_denied)) {
      const auto& p = entry.path();
      if (IsReparsePoint(p)) {
        MoveFileExW(p.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
        continue;
      }
      if (entry.is_regular_file(ec)) {
        files.push_back(p);
      } else if (entry.is_directory(ec)) {
        dirs.push_back(p);
      }
    }
    for (const auto& p : files) {
      MoveFileExW(p.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
    }
    for (auto it = dirs.rbegin(); it != dirs.rend(); ++it) {
      MoveFileExW(it->c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
    }
    MoveFileExW(dir.c_str(), nullptr, MOVEFILE_DELAY_UNTIL_REBOOT);
  } catch (...) {
  }
}

UninstallResult UninstallLogic::Run() const {
  UninstallResult result{};
  std::wstring error;

  std::wstring installRoot = InstallDirFromRegistry();
  if (installRoot.empty()) {
    installRoot = fs::path(ExeDir()).parent_path().wstring();
  }

  (void)StopAndDeleteService(error);
  (void)KillAppProcesses(installRoot);
  (void)RemoveShortcut(error);
  (void)RemoveUninstallRegistry(error);
  (void)RemoveRulesSubkey(error);

  if (!LaunchStage2(installRoot, error)) {
    result.message = error;
    return result;
  }

  result.ok = true;
  result.message = L"Uninstallation in progress...";
  return result;
}

UninstallResult UninstallLogic::RunStage2(const Stage2Args& args) const {
  UninstallResult result{};

  // Wait for the stage1-exit event so file locks are released before we try to delete.
  // Using a named event rather than the parent PID avoids the PID-reuse race.
  if (!args.exitEventName.empty()) {
    HANDLE exitEvent = OpenEventW(SYNCHRONIZE, FALSE, args.exitEventName.c_str());
    if (exitEvent) {
      WaitForSingleObject(exitEvent, kStage1WaitMs);
      CloseHandle(exitEvent);
    }
  }

  // Re-validate the install dir against the registry so a tampered command line (or a
  // stale stage2 exe rerun) cannot be coerced into deleting arbitrary directories.
  const std::wstring expected = InstallDirFromRegistry();
  if (!expected.empty() && _wcsicmp(args.installDir.c_str(), expected.c_str()) != 0) {
    result.message = L"Stage2 install path does not match registry.";
    return result;
  }

  const fs::path installDir = args.installDir;
  if (!fs::exists(installDir)) {
    RemoveAppKey();
    result.ok = true;
    result.message = L"Nothing to remove.";
    return result;
  }

  // Retry with backoff. Stage 1 may still be tearing down (CRT/DLL unload) for a few hundred
  // milliseconds after it signaled the exit event, and antivirus scanners may also briefly
  // hold newly-closed handles. We only fall back to reboot-delete after all retries fail.
  bool removed = false;
  for (int attempt = 0; attempt < 8 && !removed; ++attempt) {
    if (attempt > 0) {
      Sleep(250);
    }
    removed = RemoveTreeGuarded(installDir);
  }

  if (removed) {
    RemoveAppKey();
    result.ok = true;
    result.message = L"Uninstallation completed.";
    return result;
  }

  ScheduleDeleteOnReboot(args.installDir);
  SetRebootPendingFlag();
  result.needsReboot = true;
  result.message = L"Files are locked. Scheduled for deletion on reboot.";
  return result;
}

bool UninstallLogic::IsRebootPending() {
  HKEY key = nullptr;
  if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, kAppKey, 0, KEY_READ, &key) != ERROR_SUCCESS) {
    return false;
  }
  DWORD value = 0;
  DWORD size = sizeof(value);
  DWORD type = 0;
  const LONG status =
      RegQueryValueExW(key, kPendingRebootValue, nullptr, &type, reinterpret_cast<BYTE*>(&value), &size);
  RegCloseKey(key);
  return status == ERROR_SUCCESS && type == REG_DWORD && value != 0;
}

bool UninstallLogic::ParseStage2CommandLine(Stage2Args& out) {
  int argc = 0;
  LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
  if (!argv) return false;

  bool stage2 = false;
  for (int i = 1; i < argc; ++i) {
    const std::wstring arg = argv[i];
    if (arg == kStage2Flag) {
      stage2 = true;
      if (i + 1 < argc) {
        out.installDir = argv[++i];
      }
    } else if (arg == kExitEventFlag && i + 1 < argc) {
      out.exitEventName = argv[++i];
    }
  }
  LocalFree(argv);
  return stage2 && !out.installDir.empty();
}

void UninstallLogic::SetRebootPendingFlag() {
  HKEY key = nullptr;
  shared::SddlDescriptor descriptor(shared::kAdminWriteUsersReadSddl);
  SECURITY_ATTRIBUTES sa{};
  SECURITY_ATTRIBUTES* saPtr = nullptr;
  if (descriptor.ok()) {
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = FALSE;
    sa.lpSecurityDescriptor = descriptor.get();
    saPtr = &sa;
  }
  if (RegCreateKeyExW(HKEY_LOCAL_MACHINE, kAppKey, 0, nullptr, 0, KEY_WRITE, saPtr, &key, nullptr) !=
      ERROR_SUCCESS) {
    return;
  }
  DWORD value = 1;
  RegSetValueExW(key, kPendingRebootValue, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&value),
                 sizeof(value));
  RegCloseKey(key);
}

void UninstallLogic::RemoveAppKey() {
  // RegDeleteTreeW clears values+subkeys but leaves the key itself, so follow with
  // RegDeleteKeyW to remove the (now empty) key node.
  RegDeleteTreeW(HKEY_LOCAL_MACHINE, kAppKey);
  RegDeleteKeyW(HKEY_LOCAL_MACHINE, kAppKey);
}

}  // namespace adapter_priority::uninstall
