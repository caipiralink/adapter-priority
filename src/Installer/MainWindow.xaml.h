#pragma once
#include "MainWindow.g.h"
#include "pch.h"
#include "InstallerLogic.h"

namespace winrt::AdapterPriority::Setup::implementation {

struct MainWindow : MainWindowT<MainWindow> {
  MainWindow();

 private:
  void OnInstallClick(Windows::Foundation::IInspectable const& sender,
                      Microsoft::UI::Xaml::RoutedEventArgs const& e);
  winrt::fire_and_forget OnInstallClickAsync();
  void OnLaunchClick(Windows::Foundation::IInspectable const& sender,
                     Microsoft::UI::Xaml::RoutedEventArgs const& e);
  void SetStatus(std::wstring const& message,
                 Microsoft::UI::Xaml::Controls::InfoBarSeverity severity);

  adapter_priority::setup::InstallerLogic logic_{};
};

}  // namespace winrt::AdapterPriority::Setup::implementation

namespace winrt::AdapterPriority::Setup::factory_implementation {

struct MainWindow : MainWindowT<MainWindow, implementation::MainWindow> {};

}  // namespace winrt::AdapterPriority::Setup::factory_implementation
