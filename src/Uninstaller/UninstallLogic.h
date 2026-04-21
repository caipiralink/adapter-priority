#pragma once

#include <Windows.h>

#include <string>

namespace adapter_priority::uninstall {

struct UninstallResult {
  bool ok = false;
  bool needsReboot = false;
  std::wstring message;
};

struct Stage2Args {
  std::wstring installDir;
  std::wstring exitEventName;
};

class UninstallLogic final {
 public:
  [[nodiscard]] UninstallResult Run() const;
  [[nodiscard]] UninstallResult RunStage2(const Stage2Args& args) const;

  static bool IsRebootPending();
  // Parses the current process command line. Returns true and fills `out` when the
  // `--stage2` flag is present; otherwise returns false.
  static bool ParseStage2CommandLine(Stage2Args& out);

 private:
  [[nodiscard]] std::wstring ExePath() const;
  [[nodiscard]] std::wstring ExeDir() const;
  [[nodiscard]] std::wstring InstallDirFromRegistry() const;
  [[nodiscard]] std::wstring StartMenuShortcutPath() const;

  [[nodiscard]] bool LaunchStage2(const std::wstring& installDir, std::wstring& error) const;
  [[nodiscard]] bool RemoveUninstallRegistry(std::wstring& error) const;
  [[nodiscard]] bool RemoveShortcut(std::wstring& error) const;
  [[nodiscard]] bool KillAppProcesses(const std::wstring& installDir) const;
  [[nodiscard]] bool StopAndDeleteService(std::wstring& error) const;
  [[nodiscard]] bool RemoveRulesSubkey(std::wstring& error) const;

  static void ScheduleDeleteOnReboot(const std::wstring& dir);
  static void SetRebootPendingFlag();
  static void RemoveAppKey();
};

}  // namespace adapter_priority::uninstall
