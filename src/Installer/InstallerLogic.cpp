#include "pch.h"

#include "InstallerLogic.h"

#include <ShlObj_core.h>
#include <TlHelp32.h>
#include <Windows.h>
#include <objbase.h>
#include <shobjidl.h>
#include <winsvc.h>

#include <filesystem>
#include <string>
#include <vector>

#include "../Shared/Constants.h"
#include "../Shared/SecurityUtils.h"

namespace adapter_priority::setup {

namespace fs = std::filesystem;

using shared::kAppExeName;
using shared::kAppKey;
using shared::kDisplayName;
using shared::kHelperExeName;
using shared::kInstallDirSddl;
using shared::kInstallLeaf;
using shared::kPendingRebootValue;
using shared::kServiceDisplayName;
using shared::kServiceName;
using shared::kStartMenuLinkName;
using shared::kUninstallExeName;
using shared::kUninstallKey;

namespace {

std::wstring LastErrorMessage(const wchar_t* prefix) {
  return std::wstring(prefix) + L" (error=" + std::to_wstring(GetLastError()) + L")";
}

void SetRegSz(HKEY key, const wchar_t* name, const std::wstring& value) {
  const DWORD bytes = static_cast<DWORD>((value.size() + 1) * sizeof(wchar_t));
  RegSetValueExW(key, name, 0, REG_SZ, reinterpret_cast<const BYTE*>(value.c_str()), bytes);
}

void SetRegDword(HKEY key, const wchar_t* name, DWORD value) {
  RegSetValueExW(key, name, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&value), sizeof(value));
}

LSTATUS CreateProtectedRegistryKey(HKEY root, const wchar_t* subkey, REGSAM access, HKEY* outKey) {
  shared::SddlDescriptor descriptor(shared::kAdminWriteUsersReadSddl);
  if (!descriptor.ok()) {
    return RegCreateKeyExW(root, subkey, 0, nullptr, 0, access, nullptr, outKey, nullptr);
  }
  SECURITY_ATTRIBUTES sa{};
  sa.nLength = sizeof(sa);
  sa.bInheritHandle = FALSE;
  sa.lpSecurityDescriptor = descriptor.get();
  return RegCreateKeyExW(root, subkey, 0, nullptr, 0, access, &sa, outKey, nullptr);
}

bool IsReparsePoint(const fs::path& p) {
  const DWORD attr = GetFileAttributesW(p.c_str());
  return attr != INVALID_FILE_ATTRIBUTES && (attr & FILE_ATTRIBUTE_REPARSE_POINT) != 0;
}

// Recursively deletes `root`, skipping the inside of any reparse point (only the link is removed).
bool RemoveTreeGuarded(const fs::path& root) {
  std::error_code ec;
  if (!fs::exists(root, ec)) return true;
  if (IsReparsePoint(root)) {
    return RemoveDirectoryW(root.c_str()) != FALSE || DeleteFileW(root.c_str()) != FALSE;
  }
  for (fs::directory_iterator it(root, fs::directory_options::skip_permission_denied, ec), end; it != end; ++it) {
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

// OpenProcess + QueryFullProcessImageName: true iff the image path is in `expectedDir` with name `expectedName`.
bool ProcessIsFromDir(DWORD pid, const std::wstring& expectedDir, const wchar_t* expectedName) {
  HANDLE proc = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
  if (!proc) {
    return false;
  }
  wchar_t buffer[MAX_PATH]{};
  DWORD size = MAX_PATH;
  const BOOL ok = QueryFullProcessImageNameW(proc, 0, buffer, &size);
  CloseHandle(proc);
  if (!ok) {
    return false;
  }
  const std::wstring expected = expectedDir + L"\\" + expectedName;
  return _wcsicmp(buffer, expected.c_str()) == 0;
}

}  // namespace

std::wstring InstallerLogic::ExeDir() const {
  wchar_t path[MAX_PATH]{};
  const DWORD len = GetModuleFileNameW(nullptr, path, MAX_PATH);
  if (len == 0 || len >= MAX_PATH) {
    return L".";
  }
  std::wstring full(path, len);
  const std::size_t last = full.find_last_of(L"\\/");
  return (last == std::wstring::npos) ? L"." : full.substr(0, last);
}

std::wstring InstallerLogic::PayloadDir() const {
  return ExeDir() + L"\\payload";
}

std::wstring InstallerLogic::InstallDir() const {
  wchar_t programFiles[MAX_PATH]{};
  if (!GetEnvironmentVariableW(L"ProgramFiles", programFiles, MAX_PATH)) {
    return std::wstring(L"C:\\Program Files\\") + kInstallLeaf;
  }
  return std::wstring(programFiles) + L"\\" + kInstallLeaf;
}

std::wstring InstallerLogic::StartMenuShortcutPath() const {
  PWSTR startMenuRaw = nullptr;
  if (FAILED(SHGetKnownFolderPath(FOLDERID_CommonPrograms, 0, nullptr, &startMenuRaw))) {
    return L"";
  }
  const std::wstring path = std::wstring(startMenuRaw) + L"\\" + kStartMenuLinkName;
  CoTaskMemFree(startMenuRaw);
  return path;
}

bool InstallerLogic::CopyDirectoryRecursively(const std::wstring& source, const std::wstring& dest,
                                              std::wstring& error) const {
  try {
    if (!fs::exists(source)) {
      error = L"Installer payload folder is missing.";
      return false;
    }
    fs::create_directories(dest);
    for (const auto& entry : fs::recursive_directory_iterator(source)) {
      if (IsReparsePoint(entry.path())) {
        continue;  // refuse to follow symlinks/junctions in payload
      }
      const auto rel = fs::relative(entry.path(), source);
      const auto out = fs::path(dest) / rel;
      if (entry.is_directory()) {
        fs::create_directories(out);
      } else if (entry.is_regular_file()) {
        fs::create_directories(out.parent_path());
        fs::copy_file(entry.path(), out, fs::copy_options::overwrite_existing);
      }
    }
  } catch (...) {
    error = L"Failed to copy application payload.";
    return false;
  }
  return true;
}

bool InstallerLogic::CreateStartMenuShortcut(const std::wstring& appExe, std::wstring& error) const {
  const std::wstring shortcut = StartMenuShortcutPath();
  if (shortcut.empty()) {
    error = L"Could not resolve Start Menu path.";
    return false;
  }

  HRESULT hr = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
  if (FAILED(hr) && hr != RPC_E_CHANGED_MODE) {
    error = L"COM initialization failed.";
    return false;
  }
  // Only match Uninitialize to the single successful CoInitializeEx call. S_FALSE means the
  // apartment was already initialized by someone else (we must NOT uninit), RPC_E_CHANGED_MODE
  // means we never incremented the count.
  const bool didInit = (hr == S_OK);

  IShellLinkW* link = nullptr;
  hr = CoCreateInstance(CLSID_ShellLink, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(&link));
  if (FAILED(hr)) {
    if (didInit) CoUninitialize();
    error = L"Could not create shell link.";
    return false;
  }

  link->SetPath(appExe.c_str());
  link->SetWorkingDirectory(InstallDir().c_str());
  link->SetDescription(kDisplayName);

  IPersistFile* persist = nullptr;
  hr = link->QueryInterface(IID_PPV_ARGS(&persist));
  if (FAILED(hr)) {
    link->Release();
    if (didInit) CoUninitialize();
    error = L"Could not persist shell link.";
    return false;
  }

  hr = persist->Save(shortcut.c_str(), TRUE);
  persist->Release();
  link->Release();
  if (didInit) CoUninitialize();

  if (FAILED(hr)) {
    error = L"Failed to create Start Menu shortcut.";
    return false;
  }
  return true;
}

bool InstallerLogic::WriteUninstallRegistry(const std::wstring& installDir, std::wstring& error) const {
  HKEY key = nullptr;
  const LONG status = CreateProtectedRegistryKey(HKEY_LOCAL_MACHINE, kUninstallKey, KEY_WRITE, &key);
  if (status != ERROR_SUCCESS) {
    error = L"Failed to write uninstall registry entry.";
    return false;
  }

  const std::wstring uninstallExe = installDir + L"\\uninstall\\" + kUninstallExeName;
  const std::wstring uninstallCmd = L"\"" + uninstallExe + L"\"";

  SetRegSz(key, L"DisplayName", kDisplayName);
  SetRegSz(key, L"Publisher", L"Adapter Priority");
  SetRegSz(key, L"DisplayVersion", L"1.0.0");
  SetRegSz(key, L"InstallLocation", installDir);
  SetRegSz(key, L"UninstallString", uninstallCmd);
  SetRegSz(key, L"DisplayIcon", installDir + L"\\" + kAppExeName);
  SetRegDword(key, L"NoModify", 1);
  SetRegDword(key, L"NoRepair", 1);
  RegCloseKey(key);
  return true;
}

InstallResult InstallerLogic::Install() const {
  InstallResult result{};
  const std::wstring payload = PayloadDir();
  const std::wstring installDir = InstallDir();
  std::wstring error;

  if (IsRebootPending()) {
    result.message = L"A previous uninstallation requires a reboot to complete. Please restart your computer first.";
    return result;
  }

  (void)StopAndDeleteService(error);
  KillAppProcesses();

  if (!CleanInstallDir(installDir, error)) {
    result.message = error;
    return result;
  }

  if (!CopyDirectoryRecursively(payload, installDir, error)) {
    result.message = error;
    return result;
  }

  // Force install-dir DACL regardless of inherited ACEs from the payload source directory.
  const DWORD aclStatus = shared::ApplyDaclFromSddl(installDir, kInstallDirSddl);
  if (aclStatus != ERROR_SUCCESS) {
    result.message = L"Failed to apply install directory ACL (err=" + std::to_wstring(aclStatus) + L")";
    return result;
  }

  const std::wstring appExe = installDir + L"\\" + kAppExeName;
  if (!fs::exists(appExe)) {
    result.message = L"Payload copy completed, but app executable is missing.";
    return result;
  }

  if (!InstallAndStartService(installDir, error)) {
    result.message = error;
    return result;
  }

  if (!CreateStartMenuShortcut(appExe, error)) {
    result.message = error;
    return result;
  }

  if (!WriteUninstallRegistry(installDir, error)) {
    result.message = error;
    return result;
  }

  result.ok = true;
  result.message = L"Installation completed successfully.";
  return result;
}

bool InstallerLogic::IsRebootPending() {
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
  if (status != ERROR_SUCCESS || type != REG_DWORD || value == 0) {
    return false;
  }

  // The flag is set, but if the install dir is gone or empty, the MoveFileEx schedule has
  // already been processed by a reboot — the pending state is effectively resolved. Clear
  // the stale flag and proceed, so the user is not blocked forever.
  wchar_t programFiles[MAX_PATH]{};
  std::wstring installDir;
  if (GetEnvironmentVariableW(L"ProgramFiles", programFiles, MAX_PATH)) {
    installDir = std::wstring(programFiles) + L"\\" + kInstallLeaf;
  } else {
    installDir = std::wstring(L"C:\\Program Files\\") + kInstallLeaf;
  }
  std::error_code ec;
  const bool cleared = !fs::exists(installDir, ec) || fs::is_empty(installDir, ec);
  if (cleared) {
    HKEY writeKey = nullptr;
    if (RegOpenKeyExW(HKEY_LOCAL_MACHINE, kAppKey, 0, KEY_WRITE, &writeKey) == ERROR_SUCCESS) {
      RegDeleteValueW(writeKey, kPendingRebootValue);
      RegCloseKey(writeKey);
    }
    return false;
  }
  return true;
}

bool InstallerLogic::StopAndDeleteService(std::wstring& error) const {
  SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT);
  if (!scm) {
    error = LastErrorMessage(L"Cannot open SCM");
    return false;
  }

  SC_HANDLE svc = OpenServiceW(scm, kServiceName, SERVICE_STOP | SERVICE_QUERY_STATUS | DELETE);
  if (!svc) {
    const DWORD err = GetLastError();
    CloseServiceHandle(scm);
    if (err == ERROR_SERVICE_DOES_NOT_EXIST) {
      return true;
    }
    error = LastErrorMessage(L"Cannot open service");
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

bool InstallerLogic::InstallAndStartService(const std::wstring& installDir, std::wstring& error) const {
  SC_HANDLE scm = OpenSCManagerW(nullptr, nullptr, SC_MANAGER_CONNECT | SC_MANAGER_CREATE_SERVICE);
  if (!scm) {
    error = LastErrorMessage(L"Cannot open SCM");
    return false;
  }

  const std::wstring svcExe = L"\"" + installDir + L"\\" + kHelperExeName + L"\"";
  SC_HANDLE svc =
      CreateServiceW(scm, kServiceName, kServiceDisplayName, SERVICE_START | SERVICE_CHANGE_CONFIG,
                     SERVICE_WIN32_OWN_PROCESS, SERVICE_AUTO_START, SERVICE_ERROR_NORMAL, svcExe.c_str(),
                     nullptr, nullptr, nullptr, nullptr, nullptr);
  if (!svc) {
    const DWORD err = GetLastError();
    if (err == ERROR_SERVICE_EXISTS) {
      svc = OpenServiceW(scm, kServiceName, SERVICE_START | SERVICE_CHANGE_CONFIG);
      if (!svc) {
        CloseServiceHandle(scm);
        error = LastErrorMessage(L"Cannot open existing service");
        return false;
      }
      if (!ChangeServiceConfigW(svc, SERVICE_NO_CHANGE, SERVICE_AUTO_START, SERVICE_NO_CHANGE,
                                svcExe.c_str(), nullptr, nullptr, nullptr, nullptr, nullptr,
                                kServiceDisplayName)) {
        error = LastErrorMessage(L"Cannot reconfigure service");
        CloseServiceHandle(svc);
        CloseServiceHandle(scm);
        return false;
      }
    } else {
      CloseServiceHandle(scm);
      error = LastErrorMessage(L"Cannot create service");
      return false;
    }
  }

  if (!StartServiceW(svc, 0, nullptr)) {
    const DWORD err = GetLastError();
    if (err != ERROR_SERVICE_ALREADY_RUNNING) {
      error = LastErrorMessage(L"Cannot start service");
      CloseServiceHandle(svc);
      CloseServiceHandle(scm);
      return false;
    }
  }

  CloseServiceHandle(svc);
  CloseServiceHandle(scm);
  return true;
}

bool InstallerLogic::CleanInstallDir(const std::wstring& installDir, std::wstring& error) const {
  if (!RemoveTreeGuarded(installDir)) {
    error = L"Failed to clean previous installation directory.";
    return false;
  }
  return true;
}

void InstallerLogic::KillAppProcesses() const {
  const std::wstring installDir = InstallDir();

  HANDLE snapshot = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
  if (snapshot == INVALID_HANDLE_VALUE) {
    return;
  }

  PROCESSENTRY32W entry{};
  entry.dwSize = sizeof(entry);
  if (!Process32FirstW(snapshot, &entry)) {
    CloseHandle(snapshot);
    return;
  }

  std::vector<HANDLE> handles;
  do {
    if (_wcsicmp(entry.szExeFile, kAppExeName) != 0) continue;
    if (!ProcessIsFromDir(entry.th32ProcessID, installDir, kAppExeName)) continue;
    HANDLE process = OpenProcess(PROCESS_TERMINATE | SYNCHRONIZE, FALSE, entry.th32ProcessID);
    if (!process) continue;
    TerminateProcess(process, 0);
    handles.push_back(process);
  } while (Process32NextW(snapshot, &entry));
  CloseHandle(snapshot);

  for (HANDLE h : handles) {
    WaitForSingleObject(h, 5000);
    CloseHandle(h);
  }
}

}  // namespace adapter_priority::setup
