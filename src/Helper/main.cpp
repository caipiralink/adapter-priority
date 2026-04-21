#include <windows.h>
#include <libloaderapi.h>
#include <sddl.h>

#include <atomic>
#include <exception>
#include <string>
#include <vector>

#include "NetPriorityService.h"
#include "PipeAuth.h"
#include "../Shared/Constants.h"
#include "../Shared/Contracts.h"
#include "../Shared/SecurityUtils.h"

namespace {

using adapter_priority::shared::kMaxRpcMessageBytes;
using adapter_priority::shared::kPipeName;
using adapter_priority::shared::kPipeServerReadTimeoutMs;
using adapter_priority::shared::kServiceName;

// D:(A;;GA;;;BA)(A;;GA;;;SY) — Administrators and SYSTEM get full control. Authenticated Users
// have no access, which blocks pipe-squatting by standard-user processes and avoids granting
// unused read paths to arbitrary callers.
constexpr wchar_t kPipeSddl[] = L"D:(A;;GA;;;BA)(A;;GA;;;SY)";

SERVICE_STATUS g_svcStatus{};
SERVICE_STATUS_HANDLE g_svcStatusHandle = nullptr;
HANDLE g_stopEvent = nullptr;

void ReportSvcStatus(DWORD currentState, DWORD exitCode, DWORD waitHint) {
  static DWORD checkPoint = 1;
  g_svcStatus.dwCurrentState = currentState;
  g_svcStatus.dwWin32ExitCode = exitCode;
  g_svcStatus.dwWaitHint = waitHint;
  g_svcStatus.dwCheckPoint = (currentState == SERVICE_RUNNING || currentState == SERVICE_STOPPED) ? 0 : checkPoint++;
  g_svcStatus.dwControlsAccepted = (currentState == SERVICE_START_PENDING) ? 0 : SERVICE_ACCEPT_STOP;
  SetServiceStatus(g_svcStatusHandle, &g_svcStatus);
}

bool IsReadRequest(adapter_priority::shared::RequestType type) {
  return type == adapter_priority::shared::RequestType::kPing;
}

// Reads one message-mode RPC payload from `pipe`, honoring ERROR_MORE_DATA. Aborts and returns
// false on client disconnect, stop-event signal, size overrun, or read timeout.
bool ReadMessage(HANDLE pipe, HANDLE stopEvent, std::vector<char>& out) {
  out.clear();
  out.reserve(4096);

  std::vector<char> chunk(4096);
  OVERLAPPED ov{};
  ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  if (ov.hEvent == nullptr) {
    return false;
  }

  for (;;) {
    DWORD transferred = 0;
    ResetEvent(ov.hEvent);
    const BOOL ok = ReadFile(pipe, chunk.data(), static_cast<DWORD>(chunk.size()), &transferred, &ov);
    const DWORD err = ok ? ERROR_SUCCESS : GetLastError();
    if (!ok && err != ERROR_IO_PENDING && err != ERROR_MORE_DATA) {
      CloseHandle(ov.hEvent);
      return false;
    }

    if (!ok && err == ERROR_IO_PENDING) {
      HANDLE waits[] = {ov.hEvent, stopEvent};
      const DWORD wr = WaitForMultipleObjects(2, waits, FALSE, kPipeServerReadTimeoutMs);
      if (wr != WAIT_OBJECT_0) {
        CancelIoEx(pipe, &ov);
        CloseHandle(ov.hEvent);
        return false;
      }
      if (!GetOverlappedResult(pipe, &ov, &transferred, FALSE)) {
        const DWORD getErr = GetLastError();
        if (getErr != ERROR_MORE_DATA) {
          CloseHandle(ov.hEvent);
          return false;
        }
      }
    }

    if (out.size() + transferred > kMaxRpcMessageBytes) {
      CloseHandle(ov.hEvent);
      return false;
    }
    out.insert(out.end(), chunk.begin(), chunk.begin() + transferred);

    // Peek whether there is more to read in this same message.
    if (ok || GetLastError() != ERROR_MORE_DATA) {
      break;
    }
  }

  CloseHandle(ov.hEvent);
  return !out.empty();
}

bool WriteMessage(HANDLE pipe, std::string_view payload) {
  DWORD written = 0;
  return WriteFile(pipe, payload.data(), static_cast<DWORD>(payload.size()), &written, nullptr) != FALSE;
}

bool ServeClient(HANDLE pipe, HANDLE stopEvent, adapter_priority::helper::NetPriorityService& service) {
  std::vector<char> messageBytes;
  if (!ReadMessage(pipe, stopEvent, messageBytes)) {
    return false;
  }

  adapter_priority::shared::RpcResponse response{};
  try {
    const std::string_view jsonText(messageBytes.data(), messageBytes.size());
    const auto request = adapter_priority::shared::ParseRequest(jsonText);

    if (request.type == adapter_priority::shared::RequestType::kUnknown) {
      response.ok = false;
      response.win32Error = ERROR_INVALID_PARAMETER;
      response.message = L"Malformed or unsupported request.";
    } else if (!IsReadRequest(request.type) && !adapter_priority::helper::IsClientAuthorized(pipe)) {
      response.ok = false;
      response.win32Error = ERROR_ACCESS_DENIED;
      response.message = L"Elevation required.";
    } else {
      response = service.Handle(request);
    }
  } catch (const std::exception&) {
    response.ok = false;
    response.win32Error = ERROR_INTERNAL_ERROR;
    response.message = L"Internal error while handling request.";
  } catch (...) {
    response.ok = false;
    response.win32Error = ERROR_INTERNAL_ERROR;
    response.message = L"Internal error while handling request.";
  }

  return WriteMessage(pipe, adapter_priority::shared::SerializeResponse(response));
}

HANDLE CreatePipeInstance(SECURITY_ATTRIBUTES* sa, bool first) {
  DWORD openMode = PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED;
  if (first) {
    openMode |= FILE_FLAG_FIRST_PIPE_INSTANCE;
  }
  return CreateNamedPipeW(kPipeName, openMode,
                          PIPE_TYPE_MESSAGE | PIPE_READMODE_MESSAGE | PIPE_WAIT,
                          PIPE_UNLIMITED_INSTANCES, 4096, 4096, 0, sa);
}

void PipeServerLoop(adapter_priority::helper::NetPriorityService& service) {
  adapter_priority::shared::SddlDescriptor descriptor(kPipeSddl);
  if (!descriptor.ok()) {
    ReportSvcStatus(SERVICE_STOPPED, GetLastError(), 0);
    return;
  }
  SECURITY_ATTRIBUTES sa{};
  sa.nLength = sizeof(sa);
  sa.bInheritHandle = FALSE;
  sa.lpSecurityDescriptor = descriptor.get();

  bool first = true;
  while (WaitForSingleObject(g_stopEvent, 0) != WAIT_OBJECT_0) {
    HANDLE pipe = CreatePipeInstance(&sa, first);
    if (pipe == INVALID_HANDLE_VALUE) {
      if (first) {
        // Someone is squatting on our pipe name. Refuse to start.
        ReportSvcStatus(SERVICE_STOPPED, GetLastError(), 0);
        return;
      }
      Sleep(100);
      continue;
    }
    first = false;

    OVERLAPPED ov{};
    ov.hEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
    if (ov.hEvent == nullptr) {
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
        HANDLE waits[] = {ov.hEvent, g_stopEvent};
        const DWORD wr = WaitForMultipleObjects(2, waits, FALSE, INFINITE);
        if (wr == WAIT_OBJECT_0) {
          DWORD transferred = 0;
          connected = GetOverlappedResult(pipe, &ov, &transferred, FALSE) != FALSE;
        } else {
          CancelIoEx(pipe, &ov);
        }
      }
    }
    CloseHandle(ov.hEvent);

    if (!connected) {
      CloseHandle(pipe);
      continue;
    }

    while (WaitForSingleObject(g_stopEvent, 0) != WAIT_OBJECT_0) {
      if (!ServeClient(pipe, g_stopEvent, service)) {
        break;
      }
    }

    DisconnectNamedPipe(pipe);
    CloseHandle(pipe);
  }
}

DWORD WINAPI SvcCtrlHandler(DWORD control, DWORD, LPVOID, LPVOID) {
  switch (control) {
    case SERVICE_CONTROL_STOP:
      ReportSvcStatus(SERVICE_STOP_PENDING, NO_ERROR, 5000);
      SetEvent(g_stopEvent);
      return NO_ERROR;
    case SERVICE_CONTROL_INTERROGATE:
      return NO_ERROR;
    default:
      return ERROR_CALL_NOT_IMPLEMENTED;
  }
}

void WINAPI ServiceMain(DWORD, LPWSTR*) {
  g_svcStatusHandle = RegisterServiceCtrlHandlerExW(kServiceName, SvcCtrlHandler, nullptr);
  if (!g_svcStatusHandle) {
    return;
  }

  g_svcStatus.dwServiceType = SERVICE_WIN32_OWN_PROCESS;
  ReportSvcStatus(SERVICE_START_PENDING, NO_ERROR, 3000);

  g_stopEvent = CreateEventW(nullptr, TRUE, FALSE, nullptr);
  if (!g_stopEvent) {
    ReportSvcStatus(SERVICE_STOPPED, GetLastError(), 0);
    return;
  }

  adapter_priority::helper::NetPriorityService service;
  service.CleanupStaleRoutes();
  service.StartNetworkMonitor(g_stopEvent);

  ReportSvcStatus(SERVICE_RUNNING, NO_ERROR, 0);
  PipeServerLoop(service);

  service.StopNetworkMonitor();
  service.CleanupOnStop();
  ReportSvcStatus(SERVICE_STOPPED, NO_ERROR, 0);
  CloseHandle(g_stopEvent);
}

}  // namespace

int APIENTRY wWinMain(HINSTANCE, HINSTANCE, LPWSTR, int) {
  SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_SYSTEM32);

  SERVICE_TABLE_ENTRYW dispatchTable[] = {
      {const_cast<LPWSTR>(kServiceName), ServiceMain},
      {nullptr, nullptr},
  };
  StartServiceCtrlDispatcherW(dispatchTable);
  return 0;
}
