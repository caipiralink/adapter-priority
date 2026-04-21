#pragma once

#include <string>

namespace adapter_priority::setup {

struct InstallResult {
  bool ok = false;
  std::wstring message;
};

class InstallerLogic final {
 public:
  [[nodiscard]] InstallResult Install() const;
  [[nodiscard]] static bool IsRebootPending();

 private:
  [[nodiscard]] std::wstring ExeDir() const;
  [[nodiscard]] std::wstring PayloadDir() const;
  [[nodiscard]] std::wstring InstallDir() const;
  [[nodiscard]] std::wstring StartMenuShortcutPath() const;

  [[nodiscard]] bool CopyDirectoryRecursively(const std::wstring& source, const std::wstring& dest,
                                              std::wstring& error) const;
  [[nodiscard]] bool CreateStartMenuShortcut(const std::wstring& appExe, std::wstring& error) const;
  [[nodiscard]] bool WriteUninstallRegistry(const std::wstring& installDir, std::wstring& error) const;
  [[nodiscard]] bool StopAndDeleteService(std::wstring& error) const;
  [[nodiscard]] bool InstallAndStartService(const std::wstring& installDir, std::wstring& error) const;
  [[nodiscard]] bool CleanInstallDir(const std::wstring& installDir, std::wstring& error) const;
  void KillAppProcesses() const;
};

}  // namespace adapter_priority::setup
