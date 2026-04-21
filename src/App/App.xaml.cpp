#include "pch.h"
#include "App.xaml.h"
#include "MainWindow.xaml.h"

#include <algorithm>
#include <atomic>
#include <cwctype>
#include <functional>
#include <string>
#include <thread>

#include "../Shared/Constants.h"

struct __declspec(uuid("EECDBF0E-BAE9-4CB6-A68E-9598E1CB57BB")) IWindowNative : ::IUnknown {
  virtual HRESULT __stdcall get_WindowHandle(HWND* hWnd) = 0;
};

namespace winrt {
using namespace Microsoft::UI::Xaml;
}

namespace winrt::AdapterPriority::App::implementation {

namespace {

// Hash of the current exe path, rendered hex. Used both in the single-instance mutex name and in
// the activation pipe name so that parallel installs in different directories do not collide and
// so that squatters cannot pre-create either object under a guessable name.
std::wstring InstanceSuffix() {
  wchar_t path[MAX_PATH]{};
  const DWORD len = GetModuleFileNameW(nullptr, path, MAX_PATH);
  std::wstring normalized(path, len);
  std::transform(normalized.begin(), normalized.end(), normalized.begin(), towlower);
  const std::size_t hash = std::hash<std::wstring>{}(normalized);
  wchar_t buffer[32]{};
  swprintf_s(buffer, L"%016zX", hash);
  return buffer;
}

std::wstring MutexName(const std::wstring& suffix) {
  return L"Local\\AdapterPriority.App." + suffix + L".SingleInstance";
}

std::wstring ActivatePipeName(const std::wstring& suffix) {
  return L"\\\\.\\pipe\\AdapterPriority.App.Activate." + suffix;
}

// Listens for single-byte "activate" messages from secondary instances on a same-user pipe.
// Each message fires `onActivate` on the listener's thread; the caller is responsible for
// marshaling UI work onto the dispatcher.
class ActivationListener {
 public:
  void Start(std::wstring pipeName, std::function<void()> onActivate) {
    pipeName_ = std::move(pipeName);
    onActivate_ = std::move(onActivate);
    stopEvent_ = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    thread_ = std::thread([this] { Run(); });
  }

  void Stop() {
    if (stopEvent_) {
      SetEvent(stopEvent_);
    }
    if (thread_.joinable()) {
      thread_.join();
    }
    if (stopEvent_) {
      CloseHandle(stopEvent_);
      stopEvent_ = nullptr;
    }
  }

 private:
  void Run() {
    bool first = true;
    while (WaitForSingleObject(stopEvent_, 0) != WAIT_OBJECT_0) {
      DWORD openMode = PIPE_ACCESS_INBOUND | FILE_FLAG_OVERLAPPED;
      if (first) {
        openMode |= FILE_FLAG_FIRST_PIPE_INSTANCE;
      }
      HANDLE pipe = CreateNamedPipeW(pipeName_.c_str(), openMode,
                                     PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT,
                                     PIPE_UNLIMITED_INSTANCES, 16, 16, 0, nullptr);
      if (pipe == INVALID_HANDLE_VALUE) {
        if (first) {
          // Name conflict at first-instance time: someone is squatting. Stop listening.
          return;
        }
        Sleep(100);
        continue;
      }
      first = false;

      OVERLAPPED ov{};
      ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
      if (!ov.hEvent) {
        CloseHandle(pipe);
        continue;
      }

      bool connected = false;
      if (ConnectNamedPipe(pipe, &ov)) {
        connected = true;
      } else {
        const DWORD err = GetLastError();
        if (err == ERROR_PIPE_CONNECTED) {
          connected = true;
        } else if (err == ERROR_IO_PENDING) {
          HANDLE waits[] = {ov.hEvent, stopEvent_};
          if (WaitForMultipleObjects(2, waits, FALSE, INFINITE) == WAIT_OBJECT_0) {
            DWORD t = 0;
            connected = GetOverlappedResult(pipe, &ov, &t, FALSE) != FALSE;
          } else {
            CancelIoEx(pipe, &ov);
          }
        }
      }
      CloseHandle(ov.hEvent);

      if (connected) {
        char byte = 0;
        DWORD read = 0;
        if (ReadFile(pipe, &byte, 1, &read, nullptr) && read > 0 && onActivate_) {
          onActivate_();
        }
      }

      DisconnectNamedPipe(pipe);
      CloseHandle(pipe);
    }
  }

  std::wstring pipeName_;
  std::function<void()> onActivate_;
  HANDLE stopEvent_ = nullptr;
  std::thread thread_;
};

bool SignalExistingInstance(const std::wstring& pipeName) {
  for (int attempt = 0; attempt < 5; ++attempt) {
    HANDLE pipe = CreateFileW(pipeName.c_str(), GENERIC_WRITE, 0, nullptr, OPEN_EXISTING,
                              FILE_ATTRIBUTE_NORMAL, nullptr);
    if (pipe != INVALID_HANDLE_VALUE) {
      const char byte = 1;
      DWORD written = 0;
      WriteFile(pipe, &byte, 1, &written, nullptr);
      CloseHandle(pipe);
      return true;
    }
    if (GetLastError() != ERROR_PIPE_BUSY) {
      return false;
    }
    WaitNamedPipeW(pipeName.c_str(), 200);
  }
  return false;
}

ActivationListener g_activationListener;

}  // namespace

HANDLE g_singleInstanceMutex = nullptr;

App::App() {
  SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32 | LOAD_LIBRARY_SEARCH_USER_DIRS);

  const std::wstring suffix = InstanceSuffix();
  const std::wstring mutexName = MutexName(suffix);
  const std::wstring activatePipe = ActivatePipeName(suffix);

  g_singleInstanceMutex = CreateMutexW(nullptr, TRUE, mutexName.c_str());
  if (GetLastError() == ERROR_ALREADY_EXISTS) {
    (void)SignalExistingInstance(activatePipe);
    ExitProcess(0);
  }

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

  const std::wstring suffix = InstanceSuffix();
  const std::wstring activatePipe = ActivatePipeName(suffix);
  auto dispatcher = window_.DispatcherQueue();
  auto target = window_;
  g_activationListener.Start(activatePipe, [dispatcher, target]() mutable {
    dispatcher.TryEnqueue([target]() mutable {
      auto nativeWindow = target.try_as<::IWindowNative>();
      HWND hwnd = nullptr;
      if (nativeWindow) {
        nativeWindow->get_WindowHandle(&hwnd);
      }
      if (hwnd) {
        if (IsIconic(hwnd)) {
          ShowWindow(hwnd, SW_RESTORE);
        }
        SetForegroundWindow(hwnd);
      }
    });
  });
}

}  // namespace winrt::AdapterPriority::App::implementation
