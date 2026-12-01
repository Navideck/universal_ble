#include "connection_event_policy.h"

#include <iostream>

int main() {
  using universal_ble::ConnectionEventKind;
  using universal_ble::PendingConnectForEvent;

  if (PendingConnectForEvent(ConnectionEventKind::kLinkLoss, 0, 9) != true ||
      PendingConnectForEvent(ConnectionEventKind::kLinkLoss, 8, 9) != true ||
      PendingConnectForEvent(ConnectionEventKind::kLinkLoss, 0, 0) != false ||
      PendingConnectForEvent(ConnectionEventKind::kLinkLoss, 8, 8) != false ||
      PendingConnectForEvent(ConnectionEventKind::kPendingLinkLoss, 8, 0) != true ||
      PendingConnectForEvent(ConnectionEventKind::kAttemptResult, 0, 9) != std::nullopt ||
      PendingConnectForEvent(ConnectionEventKind::kAttemptResult, 9, 9) != false) {
    std::cerr << "Queued connection event delivery did not match the current link\n";
    return 1;
  }
  return 0;
}
