#pragma once
#include "MainWindow.g.h"
#include "pch.h"
#include "UninstallLogic.h"

namespace winrt::AdapterPriority::Uninstall::implementation {

struct MainWindow : MainWindowT<MainWindow> {
  MainWindow();

 private:
  void OnUninstallClick(Windows::Foundation::IInspectable const& sender,
                        Microsoft::UI::Xaml::RoutedEventArgs const& e);
  void SetStatus(std::wstring const& message,
                 Microsoft::UI::Xaml::Controls::InfoBarSeverity severity);

  adapter_priority::uninstall::UninstallLogic logic_{};
};

}  // namespace winrt::AdapterPriority::Uninstall::implementation

namespace winrt::AdapterPriority::Uninstall::factory_implementation {

struct MainWindow : MainWindowT<MainWindow, implementation::MainWindow> {};

}  // namespace winrt::AdapterPriority::Uninstall::factory_implementation
