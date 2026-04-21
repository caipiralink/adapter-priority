#include "pch.h"
#include "App.xaml.h"
#include "MainWindow.xaml.h"
#include "UninstallLogic.h"

namespace winrt {
using namespace Microsoft::UI::Xaml;
using namespace Microsoft::UI::Xaml::Controls;
using namespace Microsoft::UI::Xaml::Media;
}

namespace winrt::AdapterPriority::Uninstall::implementation {

namespace {

void TriggerReboot() {
  HANDLE token = nullptr;
  if (OpenProcessToken(GetCurrentProcess(), TOKEN_ADJUST_PRIVILEGES | TOKEN_QUERY, &token)) {
    TOKEN_PRIVILEGES tp{};
    LookupPrivilegeValueW(nullptr, SE_SHUTDOWN_NAME, &tp.Privileges[0].Luid);
    tp.PrivilegeCount = 1;
    tp.Privileges[0].Attributes = SE_PRIVILEGE_ENABLED;
    AdjustTokenPrivileges(token, FALSE, &tp, 0, nullptr, nullptr);
    CloseHandle(token);
  }
  ExitWindowsEx(EWX_REBOOT | EWX_FORCEIFHUNG, SHTDN_REASON_MAJOR_APPLICATION);
}

winrt::fire_and_forget ShowRebootDialog(winrt::Window window) {
  winrt::ContentDialog dialog;
  dialog.XamlRoot(window.Content().XamlRoot());
  dialog.Title(winrt::box_value(L"Restart Required"));
  dialog.Content(winrt::box_value(
      L"Some files could not be removed and are scheduled for deletion on reboot.\n\n"
      L"Restart now to complete uninstallation?"));
  dialog.PrimaryButtonText(L"Restart Now");
  dialog.CloseButtonText(L"Later");
  dialog.DefaultButton(winrt::ContentDialogButton::Primary);

  const auto result = co_await dialog.ShowAsync();
  if (result == winrt::ContentDialogResult::Primary) {
    TriggerReboot();
  }
  winrt::Application::Current().Exit();
}

winrt::fire_and_forget ShowFailureDialog(winrt::Window window, hstring message) {
  winrt::ContentDialog dialog;
  dialog.XamlRoot(window.Content().XamlRoot());
  dialog.Title(winrt::box_value(L"Uninstallation Failed"));
  dialog.Content(winrt::box_value(message));
  dialog.CloseButtonText(L"Close");
  dialog.DefaultButton(winrt::ContentDialogButton::Close);
  co_await dialog.ShowAsync();
  winrt::Application::Current().Exit();
}

}  // namespace

App::App() {
  SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32 | LOAD_LIBRARY_SEARCH_USER_DIRS);

  InitializeComponent();

#if defined _DEBUG && !defined DISABLE_XAML_GENERATED_BREAK_ON_UNHANDLED_EXCEPTION
  UnhandledException([](IInspectable const&, UnhandledExceptionEventArgs const& e) {
    if (IsDebuggerPresent()) {
      auto errorMessage = e.Message();
      __debugbreak();
    }
  });
#endif
}

void App::OnLaunched(winrt::LaunchActivatedEventArgs const&) {
  adapter_priority::uninstall::Stage2Args stage2;
  if (adapter_priority::uninstall::UninstallLogic::ParseStage2CommandLine(stage2)) {
    adapter_priority::uninstall::UninstallLogic logic;
    const auto result = logic.RunStage2(stage2);

    if (result.needsReboot) {
      window_ = winrt::Window();
      window_.Title(L"Adapter Priority Uninstaller");
      auto grid = winrt::Grid();
      window_.Content(grid);
      try {
        window_.SystemBackdrop(winrt::MicaBackdrop());
      } catch (...) {
      }
      window_.AppWindow().Resize({450, 200});
      window_.Activate();
      grid.Loaded([window = window_](auto&&, auto&&) { ShowRebootDialog(window); });
      return;
    }

    if (!result.ok) {
      window_ = winrt::Window();
      window_.Title(L"Adapter Priority Uninstaller");
      auto grid = winrt::Grid();
      window_.Content(grid);
      try {
        window_.SystemBackdrop(winrt::MicaBackdrop());
      } catch (...) {
      }
      window_.AppWindow().Resize({450, 200});
      window_.Activate();
      auto msg = hstring(result.message);
      grid.Loaded([window = window_, msg](auto&&, auto&&) { ShowFailureDialog(window, msg); });
      return;
    }

    Application::Current().Exit();
    return;
  }

  window_ = make<MainWindow>();
  window_.Activate();
}

}  // namespace winrt::AdapterPriority::Uninstall::implementation
