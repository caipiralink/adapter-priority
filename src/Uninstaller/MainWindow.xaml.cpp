#include "pch.h"
#include "MainWindow.xaml.h"
#if __has_include("MainWindow.g.cpp")
#include "MainWindow.g.cpp"
#endif

namespace winrt {
using namespace Microsoft::UI::Xaml;
using namespace Microsoft::UI::Xaml::Controls;
}

namespace winrt::AdapterPriority::Uninstall::implementation {

MainWindow::MainWindow() {
  InitializeComponent();

  ExtendsContentIntoTitleBar(true);
  SetTitleBar(appTitleBar());

  try {
    SystemBackdrop(winrt::Media::MicaBackdrop());
  } catch (...) {
  }

  uninstallButton().Click({this, &MainWindow::OnUninstallClick});
}

void MainWindow::SetStatus(std::wstring const& message, winrt::InfoBarSeverity severity) {
  statusBar().Severity(severity);
  statusBar().Message(hstring(message));
}

void MainWindow::OnUninstallClick(IInspectable const&, winrt::RoutedEventArgs const&) {
  uninstallButton().IsEnabled(false);
  SetStatus(L"Uninstalling...", winrt::InfoBarSeverity::Informational);
  const auto result = logic_.Run();
  if (result.ok) {
    this->Close();
    return;
  }
  SetStatus(result.message, winrt::InfoBarSeverity::Error);
  uninstallButton().IsEnabled(true);
}

}  // namespace winrt::AdapterPriority::Uninstall::implementation
