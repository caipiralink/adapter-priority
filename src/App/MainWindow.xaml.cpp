#include "pch.h"
#include "MainWindow.xaml.h"
#if __has_include("MainWindow.g.cpp")
#include "MainWindow.g.cpp"
#endif

#include <winrt/Microsoft.UI.Input.h>
#include <winrt/Microsoft.UI.Windowing.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Graphics.h>

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

namespace winrt {
using namespace Microsoft::UI::Xaml;
using namespace Microsoft::UI::Xaml::Controls;
using namespace Microsoft::UI::Xaml::Media;
}

namespace winrt::AdapterPriority::App::implementation {

namespace {

std::wstring KindLabel(adapter_priority::shared::AdapterKind kind) {
  switch (kind) {
    case adapter_priority::shared::AdapterKind::kCellular: return L"Cellular";
    case adapter_priority::shared::AdapterKind::kWifi:     return L"Wi-Fi";
    case adapter_priority::shared::AdapterKind::kEthernet: return L"Ethernet";
    default:                                               return L"Other";
  }
}

winrt::Brush GetThemeBrush(hstring const& key) {
  return Application::Current().Resources().Lookup(box_value(key)).as<winrt::Brush>();
}

}  // namespace

MainWindow::MainWindow() {
  InitializeComponent();

  ExtendsContentIntoTitleBar(true);
  SetTitleBar(appTitleBar());

  // Opt into the WinUI 3 "Tall" title bar (48px caption button region) so the custom title
  // bar matches the height/appearance of modern apps like Windows Settings. Requires
  // Windows 11 22H2+; ignore the call on older OS builds.
  try {
    AppWindow().TitleBar().PreferredHeightOption(
        winrt::Microsoft::UI::Windowing::TitleBarHeightOption::Tall);
  } catch (...) {
  }

  try {
    SystemBackdrop(winrt::MicaBackdrop());
  } catch (...) {
  }

  unlockButton().Click({this, &MainWindow::OnUnlockClick});
  refreshButton().Click({this, &MainWindow::OnRefreshClick});
  aboutButton().Click({this, &MainWindow::OnAboutClick});
  preferButton().Click({this, &MainWindow::OnPreferClick});
  autoButton().Click({this, &MainWindow::OnAutoClick});
  adaptersList().SelectionChanged({this, &MainWindow::OnAdapterSelectionChanged});

  // Title bar layout depends on system caption-button widths (DPI / RTL / maximize state).
  // Recompute on every relevant change so the About button stays pinned just inside the
  // right edge of the drag region.
  appTitleBar().SizeChanged([this](auto&&, auto&&) { UpdateTitleBarLayout(); });
  aboutButton().SizeChanged([this](auto&&, auto&&) { UpdateTitleBarLayout(); });
  appTitleBar().Loaded([this](auto&&, auto&&) { UpdateTitleBarLayout(); });

  LoadInterfaces();

  if (unlock_.IsUnlocked()) {
    unlockButton().Visibility(winrt::Visibility::Collapsed);
  }
}

void MainWindow::SetStatus(std::wstring const& message, winrt::InfoBarSeverity severity) {
  statusBar().Severity(severity);
  statusBar().Message(hstring(message));
}

void MainWindow::UpdateTitleBarLayout() {
  try {
    auto xamlRoot = appTitleBar().XamlRoot();
    if (!xamlRoot) return;
    const double scale = xamlRoot.RasterizationScale();
    if (scale <= 0) return;

    auto tb = AppWindow().TitleBar();
    const double leftPadDips = static_cast<double>(tb.LeftInset()) / scale;
    const double rightPadDips = static_cast<double>(tb.RightInset()) / scale;
    LeftPaddingColumn().Width(winrt::Microsoft::UI::Xaml::GridLengthHelper::FromPixels(leftPadDips));
    RightPaddingColumn().Width(winrt::Microsoft::UI::Xaml::GridLengthHelper::FromPixels(rightPadDips));

    // Register the about button's rect as a passthrough region so clicks reach the XAML
    // element instead of being consumed by the drag handler.
    if (aboutButton().ActualWidth() > 0 && aboutButton().ActualHeight() > 0) {
      auto transform = aboutButton().TransformToVisual(nullptr);
      auto bounds = transform.TransformBounds(winrt::Windows::Foundation::Rect{
          0.0f, 0.0f,
          static_cast<float>(aboutButton().ActualWidth()),
          static_cast<float>(aboutButton().ActualHeight())});
      winrt::Windows::Graphics::RectInt32 rect{
          static_cast<int32_t>(std::round(bounds.X * scale)),
          static_cast<int32_t>(std::round(bounds.Y * scale)),
          static_cast<int32_t>(std::round(bounds.Width * scale)),
          static_cast<int32_t>(std::round(bounds.Height * scale))};
      auto source = winrt::Microsoft::UI::Input::InputNonClientPointerSource::GetForWindowId(
          AppWindow().Id());
      std::vector<winrt::Windows::Graphics::RectInt32> rects{rect};
      source.SetRegionRects(winrt::Microsoft::UI::Input::NonClientRegionKind::Passthrough, rects);
    }
  } catch (...) {
  }
}

void MainWindow::LoadInterfaces() {
  std::uint32_t enumStatus = 0;
  interfaces_ = core_.EnumerateInterfaces(&enumStatus);
  adaptersList().Items().Clear();

  for (const auto& adapter : interfaces_) {
    auto grid = winrt::Grid();
    grid.Padding({4, 6, 8, 6});

    auto col0 = winrt::ColumnDefinition();
    col0.Width({3, winrt::GridUnitType::Pixel});
    auto col1 = winrt::ColumnDefinition();
    col1.Width({1, winrt::GridUnitType::Star});
    auto col2 = winrt::ColumnDefinition();
    col2.Width(winrt::GridLengthHelper::Auto());
    grid.ColumnDefinitions().Append(col0);
    grid.ColumnDefinitions().Append(col1);
    grid.ColumnDefinitions().Append(col2);

    auto indicator = winrt::Border();
    indicator.Width(3);
    indicator.CornerRadius({1.5, 1.5, 1.5, 1.5});
    indicator.VerticalAlignment(winrt::VerticalAlignment::Stretch);
    indicator.Margin({0, 2, 10, 2});
    if (adapter.hasPriorityRoute) {
      indicator.Background(GetThemeBrush(L"AccentFillColorDefaultBrush"));
    }
    winrt::Grid::SetColumn(indicator, 0);
    grid.Children().Append(indicator);

    auto textStack = winrt::StackPanel();
    textStack.VerticalAlignment(winrt::VerticalAlignment::Center);

    auto titleText = winrt::TextBlock();
    titleText.Text(hstring(KindLabel(adapter.kind) + L" \u00B7 " + adapter.friendlyName));
    titleText.FontWeight({600});

    auto detailText = winrt::TextBlock();
    std::wstring detail = L"v4: " + std::to_wstring(adapter.ipv4Metric);
    if (adapter.autoMetricV4) detail += L" (auto)";
    if (adapter.hasDefaultRoute) detail += L" \u00B7 route: " + std::to_wstring(adapter.routeMetric);
    detailText.Text(hstring(detail));
    detailText.Foreground(GetThemeBrush(L"TextFillColorSecondaryBrush"));
    detailText.FontSize(12);

    textStack.Children().Append(titleText);
    textStack.Children().Append(detailText);
    winrt::Grid::SetColumn(textStack, 1);
    grid.Children().Append(textStack);

    if (adapter.hasPriorityRoute) {
      auto badge = winrt::Border();
      badge.CornerRadius({4, 4, 4, 4});
      badge.Padding({8, 3, 8, 3});
      badge.VerticalAlignment(winrt::VerticalAlignment::Center);
      badge.Background(GetThemeBrush(L"AccentFillColorDefaultBrush"));

      auto badgeText = winrt::TextBlock();
      badgeText.Text(L"Preferred");
      badgeText.FontSize(11);
      badgeText.Foreground(GetThemeBrush(L"TextOnAccentFillColorPrimaryBrush"));
      badge.Child(badgeText);

      winrt::Grid::SetColumn(badge, 2);
      grid.Children().Append(badge);
    } else if (!adapter.connected) {
      auto badge = winrt::Border();
      badge.CornerRadius({4, 4, 4, 4});
      badge.Padding({8, 3, 8, 3});
      badge.VerticalAlignment(winrt::VerticalAlignment::Center);
      badge.Background(GetThemeBrush(L"SubtleFillColorSecondaryBrush"));

      auto badgeText = winrt::TextBlock();
      badgeText.Text(L"Disconnected");
      badgeText.FontSize(11);
      badge.Child(badgeText);

      winrt::Grid::SetColumn(badge, 2);
      grid.Children().Append(badge);
    }

    adaptersList().Items().Append(grid);
  }

  if (enumStatus != 0) {
    SetStatus(L"Adapter enumeration failed (err=" + std::to_wstring(enumStatus) + L").",
              winrt::InfoBarSeverity::Error);
  } else {
    SetStatus(unlock_.IsUnlocked() ? L"Elevated" : L"Ready (elevate for write operations)",
              winrt::InfoBarSeverity::Informational);
  }
  UpdateAdapterActionState();
}

void MainWindow::UpdateAdapterActionState() {
  const bool unlocked = unlock_.IsUnlocked();
  const int selected = adaptersList().SelectedIndex();
  const bool hasSelection = selected >= 0 && selected < static_cast<int>(interfaces_.size());

  bool anyPreferred = false;
  bool selectedIsPreferred = false;
  for (const auto& a : interfaces_) {
    if (a.hasPriorityRoute) {
      anyPreferred = true;
      break;
    }
  }
  if (hasSelection) {
    selectedIsPreferred = interfaces_[selected].hasPriorityRoute;
  }

  preferButton().IsEnabled(unlocked && hasSelection && !selectedIsPreferred &&
                           interfaces_[hasSelection ? selected : 0].connected && hasSelection);
  autoButton().IsEnabled(unlocked && anyPreferred);
}

void MainWindow::OnUnlockClick(IInspectable const&, winrt::RoutedEventArgs const&) {
  if (unlock_.IsUnlocked()) {
    SetStatus(L"Already elevated.", winrt::InfoBarSeverity::Informational);
    return;
  }
  (void)unlock_.Unlock();
}

void MainWindow::OnRefreshClick(IInspectable const&, winrt::RoutedEventArgs const&) {
  LoadInterfaces();
}

void MainWindow::OnAboutClick(IInspectable const&, winrt::RoutedEventArgs const&) {
  winrt::ContentDialog dialog;
  dialog.XamlRoot(Content().XamlRoot());
  dialog.Title(winrt::box_value(L"About Adapter Priority Manager"));

  winrt::StackPanel panel;
  panel.Spacing(12);

  auto version = winrt::TextBlock();
  version.Text(L"Adapter Priority Manager 1.0.0");
  version.FontWeight({600});
  panel.Children().Append(version);

  auto copyright = winrt::TextBlock();
  copyright.Text(L"\u00A9 2026 Caipira Link. Licensed under the MIT License.");
  copyright.Foreground(GetThemeBrush(L"TextFillColorSecondaryBrush"));
  copyright.FontSize(12);
  panel.Children().Append(copyright);

  // Third-party notices in a collapsed-by-default Expander. Clicking reveals the full MIT
  // license text per MIT's "permission notice shall be included" requirement.
  auto noticeBody = winrt::StackPanel();
  noticeBody.Spacing(6);

  auto libName = winrt::TextBlock();
  libName.Text(L"JSON for Modern C++ (nlohmann/json) v3.12.0");
  libName.FontWeight({600});
  noticeBody.Children().Append(libName);

  auto libSource = winrt::TextBlock();
  libSource.Text(L"Source: https://github.com/nlohmann/json");
  libSource.Foreground(GetThemeBrush(L"TextFillColorSecondaryBrush"));
  libSource.FontSize(12);
  noticeBody.Children().Append(libSource);

  auto libLicense = winrt::TextBlock();
  libLicense.TextWrapping(winrt::TextWrapping::Wrap);
  libLicense.IsTextSelectionEnabled(true);
  libLicense.FontSize(12);
  libLicense.Text(
      L"MIT License\n\n"
      L"Copyright (c) 2013-2025 Niels Lohmann\n\n"
      L"Permission is hereby granted, free of charge, to any person obtaining a copy of this "
      L"software and associated documentation files (the \"Software\"), to deal in the Software "
      L"without restriction, including without limitation the rights to use, copy, modify, merge, "
      L"publish, distribute, sublicense, and/or sell copies of the Software, and to permit "
      L"persons to whom the Software is furnished to do so, subject to the following conditions:\n\n"
      L"The above copyright notice and this permission notice shall be included in all copies or "
      L"substantial portions of the Software.\n\n"
      L"THE SOFTWARE IS PROVIDED \"AS IS\", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR IMPLIED, "
      L"INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY, FITNESS FOR A PARTICULAR "
      L"PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE AUTHORS OR COPYRIGHT HOLDERS BE LIABLE "
      L"FOR ANY CLAIM, DAMAGES OR OTHER LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR "
      L"OTHERWISE, ARISING FROM, OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER "
      L"DEALINGS IN THE SOFTWARE.");
  noticeBody.Children().Append(libLicense);

  winrt::ScrollViewer noticeScroll;
  noticeScroll.MaxHeight(280);
  noticeScroll.Content(noticeBody);

  winrt::Expander expander;
  expander.Header(winrt::box_value(L"Third-party notices"));
  expander.HorizontalAlignment(winrt::HorizontalAlignment::Stretch);
  expander.HorizontalContentAlignment(winrt::HorizontalAlignment::Stretch);
  expander.Content(noticeScroll);
  panel.Children().Append(expander);

  dialog.Content(panel);
  dialog.CloseButtonText(L"Close");
  dialog.DefaultButton(winrt::ContentDialogButton::Close);
  (void)dialog.ShowAsync();
}

void MainWindow::OnAdapterSelectionChanged(IInspectable const&, winrt::SelectionChangedEventArgs const&) {
  UpdateAdapterActionState();
}

winrt::fire_and_forget MainWindow::OnPreferClick(IInspectable const&, winrt::RoutedEventArgs const&) {
  const int selected = adaptersList().SelectedIndex();
  if (selected < 0 || selected >= static_cast<int>(interfaces_.size())) {
    co_return;
  }

  auto strongThis = get_strong();
  const std::uint64_t luid = interfaces_[selected].luid;

  preferButton().IsEnabled(false);
  autoButton().IsEnabled(false);
  SetStatus(L"Applying preference...", winrt::InfoBarSeverity::Informational);

  auto dispatcher = DispatcherQueue();
  co_await winrt::resume_background();

  adapter_priority::shared::RpcRequest request{};
  request.type = adapter_priority::shared::RequestType::kAddPriorityRoute;
  request.addPriorityRoute = adapter_priority::shared::RoutePayload{luid};
  const auto response = unlock_.Send(request);

  dispatcher.TryEnqueue([strongThis, response]() {
    strongThis->LoadInterfaces();
    if (response.ok) {
      strongThis->SetStatus(L"Adapter preferred.", winrt::InfoBarSeverity::Success);
    } else {
      strongThis->SetStatus(L"Prefer failed: " + response.message +
                                L" (err=" + std::to_wstring(response.win32Error) + L")",
                            winrt::InfoBarSeverity::Error);
    }
  });
}

winrt::fire_and_forget MainWindow::OnAutoClick(IInspectable const&, winrt::RoutedEventArgs const&) {
  std::vector<std::uint64_t> targets;
  for (const auto& adapter : interfaces_) {
    if (adapter.hasPriorityRoute) {
      targets.push_back(adapter.luid);
    }
  }
  if (targets.empty()) {
    co_return;
  }

  auto strongThis = get_strong();
  preferButton().IsEnabled(false);
  autoButton().IsEnabled(false);
  SetStatus(L"Restoring automatic routing...", winrt::InfoBarSeverity::Informational);

  auto dispatcher = DispatcherQueue();
  co_await winrt::resume_background();

  std::size_t success = 0;
  std::size_t failure = 0;
  std::uint32_t lastErr = 0;
  std::wstring lastMsg;
  for (const auto luid : targets) {
    adapter_priority::shared::RpcRequest request{};
    request.type = adapter_priority::shared::RequestType::kRemovePriorityRoute;
    request.removePriorityRoute = adapter_priority::shared::RoutePayload{luid};
    const auto response = unlock_.Send(request);
    if (response.ok) {
      ++success;
    } else {
      ++failure;
      lastErr = response.win32Error;
      lastMsg = response.message;
    }
  }

  dispatcher.TryEnqueue([strongThis, success, failure, lastErr, lastMsg]() {
    strongThis->LoadInterfaces();
    if (failure == 0) {
      strongThis->SetStatus(L"Automatic routing restored (" + std::to_wstring(success) + L").",
                            winrt::InfoBarSeverity::Success);
    } else {
      strongThis->SetStatus(L"Restore finished with errors. " + std::to_wstring(success) +
                                L" ok, " + std::to_wstring(failure) + L" failed (" + lastMsg +
                                L" err=" + std::to_wstring(lastErr) + L")",
                            winrt::InfoBarSeverity::Error);
    }
  });
}

}  // namespace winrt::AdapterPriority::App::implementation
