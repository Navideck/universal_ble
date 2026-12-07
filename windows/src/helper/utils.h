#pragma once

#include <any>
#include <cstdint>
#include <exception>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

#include "winrt/Windows.Foundation.h"
#include "winrt/Windows.Storage.Streams.h"
#include "winrt/Windows.Devices.Bluetooth.GenericAttributeProfile.h"
#include "winrt/base.h"
#include "universal_ble_base.h"
#include "../device_address.h"
#include "../generated/universal_ble.g.h"
#include "universal_ble_logger.h"

namespace universal_ble {

std::string mac_address_to_str(uint64_t mac_address);
// parse_mac_address for a deviceId from Dart: throws kIllegalArgument when
// it is not an address.
uint64_t str_to_mac_address(const std::string &mac_str);

// Throws std::invalid_argument unless `uuid` is a full, dashed UUID.
guid uuid_to_guid(const std::string &uuid);
// Lower-case, dashed, without braces.
std::string guid_to_uuid(const guid &guid);

std::vector<uint8_t> to_bytevc(const IBuffer &buffer);
IBuffer from_bytevc(std::span<const uint8_t> bytes);

bool is_windows11_or_greater();

// The `T` a decoded Pigeon value holds, or nullptr when it holds something
// else. The plugin is built without standard-library exceptions
// (_HAS_EXCEPTIONS=0), where a failed std::get or std::any_cast ends the
// process, so decoded values are read with these instead.
template <typename T>
[[nodiscard]] const T *custom_value_if(const flutter::EncodableValue &value) {
  const auto *custom = std::get_if<flutter::CustomEncodableValue>(&value);
  return custom == nullptr
             ? nullptr
             : std::any_cast<T>(&static_cast<const std::any &>(*custom));
}

// A FlutterError whose code, and details unless given, are the integer value
// of `code`.
[[nodiscard]] FlutterError create_flutter_error(
    UniversalBleErrorCode code, const std::string &message = "",
    const std::string &details = "");

[[nodiscard]] FlutterError create_flutter_error_from_gatt_communication_status(
    GattCommunicationStatus status, const std::string &message = "");

// A FlutterError from a GATT read/write result. When the peripheral refused
// the operation (`ProtocolError`) and Windows supplies the ATT error, the
// matching UniversalBleErrorCode is reported instead of the generic failed
// code. `status` and `protocol_error` come from the result object's
// `Status()` and `ProtocolError()`.
[[nodiscard]] FlutterError create_flutter_error_from_gatt_result(
    GattCommunicationStatus status, const IReference<uint8_t> &protocol_error,
    const std::string &message = "");

[[nodiscard]] FlutterError create_flutter_error_from_unpairing_status(
    DeviceUnpairingResultStatus status, const std::string &message = "");

[[nodiscard]] inline FlutterError create_flutter_unknown_error(
    const std::string &message = "Unknown error") {
  return create_flutter_error(UniversalBleErrorCode::kUnknownError, message);
}

inline void log_and_swallow(std::string_view where,
                            const std::exception &ex) {
  UniversalBleLogger::LogError(std::string(where) + ": " + ex.what());
}

inline void log_and_swallow_unknown(std::string_view where) {
  UniversalBleLogger::LogError(std::string(where) +
                               ": unknown native exception");
}

}  // namespace universal_ble