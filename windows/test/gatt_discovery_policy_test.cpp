// Covers the GATT status policy discovery uses. Windows denies app access to a
// few services it reserves for itself (HID over GATT, 0x1812, is the common
// one) and answers GetCharacteristicsAsync with AccessDenied for them, so that
// single status is skipped. Every other status, including one this policy has
// never seen, still ends discovery. The OpenAsync status policy is covered the
// same way: denied and exclusively held services are skipped, a removed one is
// reported stale so discovery runs again. The loops that consume the classification
// are covered by the Windows HIL suite, which needs a physical device and does
// not run in CI: see windows/src/gatt_discovery_policy.h and
// hil/integration_test/baseline_hil_test.dart.
#include <iostream>
#include <string>

#include "gatt_discovery_policy.h"

namespace {

using Status =
    winrt::Windows::Devices::Bluetooth::GenericAttributeProfile::
        GattCommunicationStatus;
using OpenStatus =
    winrt::Windows::Devices::Bluetooth::GenericAttributeProfile::GattOpenStatus;
using universal_ble::classify_discovery_status;
using universal_ble::classify_open_status;
using universal_ble::GattDiscoveryAction;
using universal_ble::GattOpenAction;

int Failures = 0;

void Expect(bool condition, const std::string &what) {
  if (!condition) {
    std::cerr << "FAILED: " << what << "\n";
    Failures++;
  }
}

}  // namespace

int main() {
  Expect(classify_discovery_status(Status::Success) ==
             GattDiscoveryAction::kInclude,
         "Success includes the service");
  Expect(classify_discovery_status(Status::AccessDenied) ==
             GattDiscoveryAction::kSkipDenied,
         "AccessDenied names a service the OS denies to apps");
  Expect(classify_discovery_status(Status::Unreachable) ==
             GattDiscoveryAction::kFail,
         "Unreachable still fails discovery");
  Expect(classify_discovery_status(Status::ProtocolError) ==
             GattDiscoveryAction::kFail,
         "ProtocolError still fails discovery");
  Expect(classify_discovery_status(static_cast<Status>(99)) ==
             GattDiscoveryAction::kFail,
         "An unknown status fails discovery instead of being skipped");

  // A service is opened shared before its characteristics are queried.
  Expect(classify_open_status(OpenStatus::Success) == GattOpenAction::kQuery,
         "An opened service is queried");
  Expect(classify_open_status(OpenStatus::AlreadyOpened) ==
             GattOpenAction::kQuery,
         "A service this app already opened is queried");
  Expect(classify_open_status(OpenStatus::AccessDenied) ==
             GattOpenAction::kSkipDenied,
         "A service the OS reserves is skipped");
  Expect(classify_open_status(OpenStatus::SharingViolation) ==
             GattOpenAction::kSkipDenied,
         "A service another app holds exclusively is skipped");
  Expect(classify_open_status(OpenStatus::NotFound) == GattOpenAction::kGone,
         "A service removed after it was listed is reported stale");
  Expect(classify_open_status(OpenStatus::Unspecified) ==
             GattOpenAction::kFail,
         "Unspecified fails the request");
  Expect(classify_open_status(static_cast<OpenStatus>(99)) ==
             GattOpenAction::kFail,
         "An unknown open status fails instead of being skipped");

  if (Failures != 0) {
    std::cerr << Failures << " check(s) failed\n";
    return 1;
  }
  std::cout << "gatt_discovery_policy_test passed\n";
  return 0;
}
