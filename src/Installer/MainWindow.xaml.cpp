#include "pch.h"
#include "MainWindow.xaml.h"
#if __has_include("MainWindow.g.cpp")
#include "MainWindow.g.cpp"
#endif

#include <shellapi.h>

#include <string>

#include "../Shared/Constants.h"

namespace winrt {
using namespace Microsoft::UI::Xaml;
using namespace Microsoft::UI::Xaml::Controls;
}

namespace winrt::AdapterPriority::Setup::implementation {

namespace {

std::wstring InstallPath() {
  wchar_t programFiles[MAX_PATH]{};
  if (!GetEnvironmentVariableW(L"ProgramFiles", programFiles, MAX_PATH)) {
    return std::wstring(L"C:\\Program Files\\") + adapter_priority::shared::kInstallLeaf;
  }
  return std::wstring(programFiles) + L"\\" + adapter_priority::shared::kInstallLeaf;
}

}  // namespace

MainWindow::MainWindow() {
  InitializeComponent();

  ExtendsContentIntoTitleBar(true);
  SetTitleBar(appTitleBar());

  try {
    SystemBackdrop(winrt::Media::MicaBackdrop());
  } catch (...) {
  }

  installButton().Click({this, &MainWindow::OnInstallClick});
  launchButton().Click({this, &MainWindow::OnLaunchClick});
}

void MainWindow::SetStatus(std::wstring const& message, winrt::InfoBarSeverity severity) {
  statusBar().Severity(severity);
  statusBar().Message(hstring(message));
}

void MainWindow::OnInstallClick(IInspectable const&, winrt::RoutedEventArgs const&) {
  OnInstallClickAsync();
}

winrt::fire_and_forget MainWindow::OnInstallClickAsync() {
  if (adapter_priority::setup::InstallerLogic::IsRebootPending()) {
    winrt::ContentDialog dialog;
    dialog.XamlRoot(Content().XamlRoot());
    dialog.Title(winrt::box_value(L"Reboot Required"));
    dialog.Content(winrt::box_value(
        L"A previous uninstallation requires a reboot to complete.\n"
        L"Please restart your computer before installing."));
    dialog.CloseButtonText(L"OK");
    co_await dialog.ShowAsync();
    co_return;
  }

  SetStatus(L"Installing...", winrt::InfoBarSeverity::Informational);
  const auto result = logic_.Install();
  SetStatus(result.message,
            result.ok ? winrt::InfoBarSeverity::Success : winrt::InfoBarSeverity::Error);
  launchButton().IsEnabled(result.ok);
}

void MainWindow::OnLaunchClick(IInspectable const&, winrt::RoutedEventArgs const&) {
  const std::wstring appExe = InstallPath() + L"\\" + adapter_priority::shared::kAppExeName;
  const std::wstring workDir = InstallPath();
  HINSTANCE launched =
      ShellExecuteW(nullptr, L"open", appExe.c_str(), nullptr, workDir.c_str(), SW_SHOWNORMAL);
  if (reinterpret_cast<INT_PTR>(launched) <= 32) {
    SetStatus(L"Launch failed.", winrt::InfoBarSeverity::Error);
    return;
  }
  SetStatus(L"App launched.", winrt::InfoBarSeverity::Success);
}

}  // namespace winrt::AdapterPriority::Setup::implementation
