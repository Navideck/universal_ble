#pragma once

#include <chrono>

#include "async_operation_tracker.h"

namespace universal_ble {

// Waits until no lease is held. Does not dispatch COM calls or window
// messages, so it is only for leases whose holders never wait for the calling
// thread.
inline void WaitForCallbacksWithoutMessagePump(
    const AsyncOperationTracker &operations) noexcept {
  while (!operations.WaitUntilIdleFor(std::chrono::milliseconds(10))) {
  }
}

// Waits up to `timeout` for the leases of `operations`, which the caller has
// closed. A worker still running after that must own its state, and the DLL
// is pinned so its code stays loaded; if pinning fails, this waits for it
// after all, since a host could otherwise unload the code it is running.
template <typename KeepModuleLoaded>
void DrainConnectionCleanup(
    const AsyncOperationTracker &operations,
    std::chrono::steady_clock::duration timeout,
    KeepModuleLoaded keep_module_loaded) noexcept {
  if (operations.WaitUntilIdleFor(timeout)) {
    return;
  }
  if (!keep_module_loaded()) {
    WaitForCallbacksWithoutMessagePump(operations);
  }
}

}  // namespace universal_ble
