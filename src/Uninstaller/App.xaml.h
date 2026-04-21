#pragma once
#include "App.xaml.g.h"
#include "pch.h"

namespace winrt::AdapterPriority::Uninstall::implementation {

struct App : AppT<App> {
  App();
  void OnLaunched(Microsoft::UI::Xaml::LaunchActivatedEventArgs const&);

 private:
  Microsoft::UI::Xaml::Window window_{nullptr};
};

}  // namespace winrt::AdapterPriority::Uninstall::implementation
