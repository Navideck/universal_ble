#include "utils.h"

#include <windows.h>
#include <sdkddkver.h>

#include <cstdio>

#include "../att_error_mapper.h"
#include "../enum_parser.h"
#include "../generated/universal_ble.g.h"

#if WDK_NTDDI_VERSION < NTDDI_WIN10_VB
#error "Windows SDK version before 10.0.19041.0 is not supported"
#elif WDK_NTDDI_VERSION == NTDDI_WIN10_VB
#define WINRT_IMPL_CoGetApartmentType WINRT_CoGetApartmentType
#endif

namespace universal_ble {
namespace {

// "xx:xx:xx:xx:xx:xx"
constexpr size_t kMacAddressLength = 17;
constexpr LONG kStatusSuccess = 0;
using RtlGetVersionPtr = LONG(WINAPI *)(PRTL_OSVERSIONINFOW);

}  // namespace

std::string mac_address_to_str(uint64_t mac_address) {
  char mac_str[kMacAddressLength + 1] = {};
  std::snprintf(mac_str, sizeof(mac_str), "%02x:%02x:%02x:%02x:%02x:%02x",
                static_cast<unsigned>((mac_address >> 40) & 0xff),
                static_cast<unsigned>((mac_address >> 32) & 0xff),
                static_cast<unsigned>((mac_address >> 24) & 0xff),
                static_cast<unsigned>((mac_address >> 16) & 0xff),
                static_cast<unsigned>((mac_address >> 8) & 0xff),
                static_cast<unsigned>(mac_address & 0xff));
  return mac_str;
}

uint64_t str_to_mac_address(const std::string &mac_str) {
  const auto address = parse_mac_address(mac_str);
  if (!address.has_value()) {
    throw create_flutter_error(UniversalBleErrorCode::kIllegalArgument,
                               "Invalid deviceId: " + mac_str);
  }
  return address.value();
}

guid uuid_to_guid(const std::string &uuid) {
  return guid(std::string_view(uuid));
}

std::string guid_to_uuid(const guid &guid) {
  char chars[36 + 1];
  sprintf_s(
      chars,
      "%08x-%04hx-%04hx-%02hhx%02hhx-%02hhx%02hhx%02hhx%02hhx%02hhx%02hhx",
      guid.Data1, guid.Data2, guid.Data3, guid.Data4[0], guid.Data4[1],
      guid.Data4[2], guid.Data4[3], guid.Data4[4], guid.Data4[5], guid.Data4[6],
      guid.Data4[7]);
  return std::string{chars};
}

std::vector<uint8_t> to_bytevc(const IBuffer &buffer) {
  auto reader = DataReader::FromBuffer(buffer);
  auto result = std::vector<uint8_t>(reader.UnconsumedBufferLength());
  reader.ReadBytes(result);
  return result;
}

IBuffer from_bytevc(std::span<const uint8_t> bytes) {
  auto writer = DataWriter();
  writer.WriteBytes(
      array_view<const uint8_t>(bytes.data(), bytes.data() + bytes.size()));
  return writer.DetachBuffer();
}

bool is_windows11_or_greater() {
  const HMODULE h_mod = GetModuleHandleW(L"ntdll.dll");
  if (!h_mod) {
    UniversalBleLogger::LogError("is_windows11_or_greater: no ntdll");
    return false;
  }

  const auto fx_ptr = reinterpret_cast<RtlGetVersionPtr>(
      GetProcAddress(h_mod, "RtlGetVersion"));
  if (fx_ptr == nullptr) {
    UniversalBleLogger::LogError("is_windows11_or_greater: no RtlGetVersion");
    return false;
  }

  RTL_OSVERSIONINFOW rove{};
  rove.dwOSVersionInfoSize = sizeof(rove);
  if (fx_ptr(&rove) != kStatusSuccess) {
    UniversalBleLogger::LogError("is_windows11_or_greater: RtlGetVersion failed");
    return false;
  }

  // Windows 11 => MajorVersion = 10 and BuildNumber >= 22000
  return rove.dwMajorVersion == 10 && rove.dwBuildNumber >= 22000;
}

FlutterError create_flutter_error(UniversalBleErrorCode code,
                                  const std::string &message,
                                  const std::string &details) {
  // code and details both carry the enum's integer value as a string; a caller
  // may pass a native code (e.g. the ATT error) in details instead.
  std::string code_str = std::to_string(static_cast<int>(code));
  std::string details_str =
      details.empty() ? std::to_string(static_cast<int>(code)) : details;
  return FlutterError(code_str, message, details_str);
}

FlutterError create_flutter_error_from_gatt_communication_status(
    GattCommunicationStatus status, const std::string &message) {
  if (status == GattCommunicationStatus::Success) {
    // Success case - shouldn't normally create an error, but if called, return
    // unknown
    return create_flutter_error(UniversalBleErrorCode::kUnknownError, message);
  }

  UniversalBleErrorCode error_code;
  switch (status) {
    case GattCommunicationStatus::Unreachable:
    case GattCommunicationStatus::ProtocolError:
    case GattCommunicationStatus::AccessDenied:
    default:
      error_code = UniversalBleErrorCode::kFailed;
      break;
  }

  auto error_message = gatt_communication_status_to_error(status);
  std::string final_message = message.empty() && error_message.has_value()
                                  ? error_message.value()
                                  : message;
  return create_flutter_error(error_code, final_message);
}

FlutterError create_flutter_error_from_gatt_result(
    GattCommunicationStatus status, const IReference<uint8_t> &protocol_error,
    const std::string &message) {
  // A refused GATT operation is reported as ProtocolError; Windows then fills
  // in the ATT error code, which names the reason (read not permitted,
  // insufficient encryption, ...). Only ProtocolError carries it: Unreachable
  // and AccessDenied have no protocol error, so they keep the generic mapping.
  if (status == GattCommunicationStatus::ProtocolError && protocol_error) {
    const uint8_t att_error = protocol_error.Value();
    const auto error_code = static_cast<UniversalBleErrorCode>(
        AttErrorToUniversalBleErrorCodeValue(att_error));
    auto error_message = gatt_communication_status_to_error(status);
    std::string final_message = message.empty() && error_message.has_value()
                                    ? error_message.value()
                                    : message;
    // Keep the raw ATT code in details, as Android and Apple do.
    return create_flutter_error(error_code, final_message,
                                std::to_string(att_error));
  }
  return create_flutter_error_from_gatt_communication_status(status, message);
}

FlutterError create_flutter_error_from_unpairing_status(
    DeviceUnpairingResultStatus status, const std::string &message) {
  if (status == DeviceUnpairingResultStatus::Unpaired) {
    // Success case - shouldn't normally create an error, but if called, return
    // unknown
    return create_flutter_error(UniversalBleErrorCode::kUnknownError, message);
  }

  UniversalBleErrorCode error_code;
  switch (status) {
    case DeviceUnpairingResultStatus::Failed:
      error_code = UniversalBleErrorCode::kUnpairingFailed;
      break;
    case DeviceUnpairingResultStatus::AlreadyUnpaired:
      error_code = UniversalBleErrorCode::kAlreadyUnpaired;
      break;
    case DeviceUnpairingResultStatus::AccessDenied:
      error_code = UniversalBleErrorCode::kAccessDenied;
      break;
    case DeviceUnpairingResultStatus::OperationAlreadyInProgress:
      error_code = UniversalBleErrorCode::kOperationInProgress;
      break;
    default:
      error_code = UniversalBleErrorCode::kUnpairingFailed;
      break;
  }

  auto error_message = device_unpairing_result_to_string(status);
  std::string final_message = message.empty() && error_message.has_value()
                                  ? error_message.value()
                                  : message;
  return create_flutter_error(error_code, final_message);
}

}  // namespace universal_ble
