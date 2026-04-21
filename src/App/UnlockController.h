#pragma once

#include <Windows.h>

#include <string>
#include <string_view>

#include "../Shared/Contracts.h"

namespace adapter_priority::app {

class UnlockController final {
 public:
  UnlockController() = default;

  [[nodiscard]] bool Unlock();
  [[nodiscard]] bool IsUnlocked() const;
  void Lock();

  [[nodiscard]] shared::RpcResponse Send(const shared::RpcRequest& request) const;

 private:
  [[nodiscard]] shared::RpcResponse SendRaw(std::string_view jsonPayload) const;
};

}  // namespace adapter_priority::app
