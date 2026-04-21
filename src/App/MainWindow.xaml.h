#pragma once
#include "MainWindow.g.h"
#include "pch.h"

#include <vector>

#include "NetApiCore.h"
#include "UnlockController.h"

namespace winrt::AdapterPriority::App::implementation {

struct MainWindow : MainWindowT<MainWindow> {
  MainWindow();

 private:
  void OnUnlockClick(Windows::Foundation::IInspectable const& sender,
                     Microsoft::UI::Xaml::RoutedEventArgs const& e);
  void OnRefreshClick(Windows::Foundation::IInspectable const& sender,
                      Microsoft::UI::Xaml::RoutedEventArgs const& e);
  void OnAboutClick(Windows::Foundation::IInspectable const& sender,
                    Microsoft::UI::Xaml::RoutedEventArgs const& e);
  winrt::fire_and_forget OnPreferClick(Windows::Foundation::IInspectable const& sender,
                                       Microsoft::UI::Xaml::RoutedEventArgs const& e);
  winrt::fire_and_forget OnAutoClick(Windows::Foundation::IInspectable const& sender,
                                     Microsoft::UI::Xaml::RoutedEventArgs const& e);
  void OnAdapterSelectionChanged(Windows::Foundation::IInspectable const& sender,
                                 Microsoft::UI::Xaml::Controls::SelectionChangedEventArgs const& e);

  void LoadInterfaces();
  void UpdateAdapterActionState();
  void SetStatus(std::wstring const& message, Microsoft::UI::Xaml::Controls::InfoBarSeverity severity);
  void UpdateTitleBarLayout();

  adapter_priority::app::NetApiCore core_{};
  adapter_priority::app::UnlockController unlock_{};
  std::vector<adapter_priority::shared::AdapterInfo> interfaces_{};
};

}  // namespace winrt::AdapterPriority::App::implementation

namespace winrt::AdapterPriority::App::factory_implementation {

struct MainWindow : MainWindowT<MainWindow, implementation::MainWindow> {};

}  // namespace winrt::AdapterPriority::App::factory_implementation
