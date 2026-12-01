#pragma once

#include <cstdint>
#include <optional>

namespace universal_ble {

enum class ConnectionEventKind { kAttemptResult, kLinkLoss, kPendingLinkLoss };

// nullopt drops a stale attempt result. A link loss is a fact about the old
// link and still goes to listeners, ahead of the newer attempt's result.
inline std::optional<bool> PendingConnectForEvent(
    ConnectionEventKind kind, uint64_t expected_generation,
    uint64_t current_generation) {
  if (kind == ConnectionEventKind::kPendingLinkLoss)
    return true;
  if (kind == ConnectionEventKind::kLinkLoss)
    return current_generation != 0 && current_generation != expected_generation;
  if (current_generation == expected_generation)
    return false;
  return std::nullopt;
}

}  // namespace universal_ble
