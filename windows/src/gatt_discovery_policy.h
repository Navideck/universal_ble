#pragma once

#include <winrt/Windows.Devices.Bluetooth.GenericAttributeProfile.h>

namespace universal_ble {

// What discovery does with one service once GetCharacteristicsAsync returned.
enum class GattDiscoveryAction {
  // The characteristics came back; the service is reported with them.
  kInclude,
  // Windows denies app access to a few GATT services it reserves for itself -
  // HID over GATT (0x1812) is the common one - and answers
  // GetCharacteristicsAsync with AccessDenied for them whether or not the
  // device is paired. The service is unusable to an app, but the rest of the
  // database is not, so it is left out instead of failing discovery (#400).
  kSkipDenied,
  // Any other failure ends discovery, so a query a dropped link cut short is
  // still reported (#284).
  kFail,
};

inline GattDiscoveryAction classify_discovery_status(
    const winrt::Windows::Devices::Bluetooth::GenericAttributeProfile::
        GattCommunicationStatus status) noexcept {
  using winrt::Windows::Devices::Bluetooth::GenericAttributeProfile::
      GattCommunicationStatus;
  if (status == GattCommunicationStatus::Success) {
    return GattDiscoveryAction::kInclude;
  }
  if (status == GattCommunicationStatus::AccessDenied) {
    return GattDiscoveryAction::kSkipDenied;
  }
  return GattDiscoveryAction::kFail;
}

// What a request does with one service once GattDeviceService::OpenAsync
// returned. The service is opened shared before its characteristics are
// queried, so a service object an earlier request still holds does not deny
// the next one.
enum class GattOpenAction {
  // Opened now, or by this app already: its characteristics can be queried.
  kQuery,
  // Windows reserves the service for itself (AccessDenied), or another app
  // holds it exclusively (SharingViolation). Discovery leaves it out, as it
  // does a service GetCharacteristicsAsync denies.
  kSkipDenied,
  // The service is gone, removed by a service change after it was listed.
  // Reported as a stale database, so discovery runs again.
  kGone,
  // Any other status fails the request.
  kFail,
};

inline GattOpenAction classify_open_status(
    const winrt::Windows::Devices::Bluetooth::GenericAttributeProfile::
        GattOpenStatus status) noexcept {
  using winrt::Windows::Devices::Bluetooth::GenericAttributeProfile::
      GattOpenStatus;
  switch (status) {
  case GattOpenStatus::Success:
  case GattOpenStatus::AlreadyOpened:
    return GattOpenAction::kQuery;
  case GattOpenStatus::AccessDenied:
  case GattOpenStatus::SharingViolation:
    return GattOpenAction::kSkipDenied;
  case GattOpenStatus::NotFound:
    return GattOpenAction::kGone;
  default:
    return GattOpenAction::kFail;
  }
}

}  // namespace universal_ble
