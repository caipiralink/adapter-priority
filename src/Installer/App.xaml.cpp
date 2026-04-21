#include "pch.h"
#include "App.xaml.h"
#include "MainWindow.xaml.h"

namespace winrt {
using namespace Microsoft::UI::Xaml;
}

namespace winrt::AdapterPriority::Setup::implementation {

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
  window_ = make<MainWindow>();
  window_.Activate();
}

}  // namespace winrt::AdapterPriority::Setup::implementation
