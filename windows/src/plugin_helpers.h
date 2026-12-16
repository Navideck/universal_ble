#pragma once

// Helpers shared by the plugin's source files. Internal to the plugin.

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

#include "enum_parser.h"
#include "gatt_discovery_policy.h"
#include "generated/universal_ble.g.h"
#include "helper/universal_ble_logger.h"
#include "helper/utils.h"
#include "notification_failure_log.h"
#include "universal_ble_plugin.h"

namespace universal_ble {

// Sends `value` through `reply`, logging instead of throwing when that fails.
template <typename Reply, typename Value>
void safe_reply(std::string_view context, const Reply &reply,
                Value &&value) noexcept {
  try {
    reply(std::forward<Value>(value));
  } catch (const hresult_error &err) {
    try {
      UniversalBleLogger::LogError(
          std::string(context) + " reply hresult_error hr=" +
          std::to_string(err.code()) + " msg=" + to_string(err.message()));
    } catch (...) {
      // Logging failed too; nothing is left to report with.
    }
  } catch (const std::exception &err) {
    try {
      UniversalBleLogger::LogError(std::string(context) +
                                   " reply std::exception: " + err.what());
    } catch (...) {
      // Logging failed too; nothing is left to report with.
    }
  } catch (...) {
    try {
      UniversalBleLogger::LogError(std::string(context) +
                                   " reply unknown exception");
    } catch (...) {
      // Logging failed too; nothing is left to report with.
    }
  }
}

// Runs one cleanup step and logs its failure, so the steps after it still run.
template <typename Step>
void Attempt(std::string_view what, Step &&step) noexcept {
  try {
    try {
      step();
    } catch (const hresult_error &err) {
      UniversalBleLogger::LogError(
          std::string(what) + " hresult_error hr=" +
          std::to_string(err.code()) + " msg=" + to_string(err.message()));
    } catch (const std::exception &ex) {
      log_and_swallow(what, ex);
    } catch (...) {
      log_and_swallow_unknown(what);
    }
  } catch (...) {
    // Logging itself failed; there is nothing left to report with.
  }
}

// Applies Dart attribute permissions to WinRT characteristic or descriptor
// parameters, which share the same protection-level setters.
template <typename Parameters>
void ApplyPeripheralPermissions(const flutter::EncodableList &permissions,
                                Parameters &parameters) {
  for (const auto &encoded : permissions) {
    const auto *permission =
        custom_value_if<PeripheralAttributePermission>(encoded);
    if (permission == nullptr)
      continue;
    switch (*permission) {
      case PeripheralAttributePermission::kReadable:
        parameters.ReadProtectionLevel(GattProtectionLevel::Plain);
        break;
      case PeripheralAttributePermission::kWriteable:
        parameters.WriteProtectionLevel(GattProtectionLevel::Plain);
        break;
      case PeripheralAttributePermission::kReadEncryptionRequired:
        parameters.ReadProtectionLevel(GattProtectionLevel::EncryptionRequired);
        break;
      case PeripheralAttributePermission::kWriteEncryptionRequired:
        parameters.WriteProtectionLevel(
            GattProtectionLevel::EncryptionRequired);
        break;
    }
  }
}

// Maps the exception being handled to the error a Dart call fails with.
// Call only from inside a catch block.
[[nodiscard]] inline FlutterError CurrentExceptionAsFlutterError() {
  try {
    throw;
  } catch (const FlutterError &err) {
    return err;
  } catch (const hresult_error &err) {
    return create_flutter_error(UniversalBleErrorCode::kFailed,
                                to_string(err.message()),
                                std::to_string(err.code()));
  } catch (const std::exception &ex) {
    return create_flutter_error(UniversalBleErrorCode::kUnknownError,
                                ex.what());
  } catch (...) {
    return create_flutter_unknown_error();
  }
}

// Logs the exception being handled. Call only from inside a catch block.
inline void LogCurrentException(std::string_view what) noexcept {
  Attempt(what, [] { throw; });
}

// A request's characteristic, from the connection's cache or a lookup, or
// why it could not be found.
//
// Every lookup returns new objects, but they share their service with every
// other lookup of it: Close() on one closes the service for all of them,
// subscriptions included. So looked-up objects are released, never closed.
// Only closing the connection closes them, and then all of its services.
struct CharacteristicLookup {
  GattCharacteristic characteristic{nullptr};
  std::optional<FlutterError> error;
  // The device was read and has no such service or characteristic, as
  // opposed to a query that failed.
  bool absent = false;

  GattCharacteristic Take() {
    if (error.has_value()) {
      throw error.value();
    }
    return characteristic;
  }
};

// When the GATT queries of one lookup have to be done by.
using Deadline = std::chrono::steady_clock::time_point;

// The longest one GATT query that may have to reach the device is given.
inline constexpr auto kGattQueryLimit = std::chrono::seconds(5);

// The longest all the queries of one request's lookup are given together:
// its characteristic and, for a descriptor request, its descriptor. Shorter
// than kIssueStallLimit, so a request that looks its target up within this
// budget never makes the request after it time out waiting.
inline constexpr auto kLookupBudget = std::chrono::seconds(8);

[[nodiscard]] inline Deadline LookupDeadline() {
  return std::chrono::steady_clock::now() + kLookupBudget;
}

// A GATT query that may have to reach the device, given a time limit:
// kGattQueryLimit, or what is left until `deadline` if that is sooner.
// Right after a peripheral drops the link and is connected again, Windows
// can leave an uncached query pending for well over ten seconds, until the
// link next closes and the query is cancelled (HIL FIT-CONN-009). Past the
// limit the query is cancelled and fails with ERROR_TIMEOUT, so the caller
// can try again or report it. The limit leaves room for a large GATT table.
//
// Waits on a thread-pool thread; the caller holds no plugin lease meanwhile.
template <typename Result>
IAsyncOperation<Result> BoundedAsync(
    IAsyncOperation<Result> operation,
    Deadline deadline = std::chrono::steady_clock::now() + kGattQueryLimit) {
  co_await winrt::resume_background();
  const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(
      deadline - std::chrono::steady_clock::now());
  const auto limit = std::clamp<std::chrono::milliseconds>(
      left, std::chrono::milliseconds::zero(), kGattQueryLimit);
  const auto status = operation.wait_for(limit);
  if (status == AsyncStatus::Started) {
    operation.Cancel();
    throw hresult_error(HRESULT_FROM_WIN32(ERROR_TIMEOUT),
                        L"The GATT query timed out");
  }
  // Windows cancels a pending query when the link closes. Its results then
  // read as E_ILLEGAL_METHOD_CALL, so the cancellation is reported instead.
  if (status == AsyncStatus::Canceled)
    throw hresult_canceled();
  co_return operation.GetResults();
}

// Opens the service shared before its characteristics are queried. Each
// lookup and discovery gets a service object of its own, while a cached
// characteristic keeps an earlier one alive. Windows 10 then denied the new
// object with AccessDenied (#418), and Windows 11 did not. Microsoft does not
// document either behaviour; OpenAsync with a sharing mode is the documented
// way to choose how a service object shares its service, so do not drop this
// call because tests on Windows 11 pass without it.
// False when the service is denied to this app (see classify_open_status). A
// service removed after it was listed throws ERROR_FILE_NOT_FOUND, which
// discovery treats as a service change and runs again, and a lookup treats as
// that service instance gone and tries the others.
inline IAsyncOperation<bool> OpenSharedGattService(
    GattDeviceService service,
    Deadline deadline = std::chrono::steady_clock::now() + kGattQueryLimit) {
  const auto status = co_await BoundedAsync(
      service.OpenAsync(GattSharingMode::SharedReadAndWrite), deadline);
  switch (classify_open_status(status)) {
  case GattOpenAction::kQuery:
    co_return true;
  case GattOpenAction::kSkipDenied:
    co_return false;
  case GattOpenAction::kGone:
    throw hresult_error(HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND),
                        L"The GATT service was removed");
  case GattOpenAction::kFail:
  default:
    throw create_flutter_error(
        UniversalBleErrorCode::kFailed,
        "GattDeviceService::OpenAsync failed with status " +
            std::to_string(static_cast<int>(status)));
  }
}

// A service UUID can occur more than once; its instances are searched in
// handle order, and the first that has the characteristic wins, as does the
// first match when the characteristic UUID occurs more than once. An instance
// denied to this app, or removed after it was listed, is passed over. If no
// instance has the characteristic, a denial is reported rather than a miss,
// as the characteristic may be in the denied instance, and the service is
// reported missing when every listed instance was removed. Windows
// answers Cached with an empty result when it has not cached the
// device's database, for example when autoConnect brought the link up, so a
// miss is checked once more against the device.
inline IAsyncAction
LookupCharacteristicAsync(BluetoothLEDevice device, std::string service_uuid,
                          std::string characteristic_uuid, Deadline deadline,
                          std::shared_ptr<CharacteristicLookup> out) {
  const auto service_guid = uuid_to_guid(service_uuid);
  const auto characteristic_guid = uuid_to_guid(characteristic_uuid);
  for (const auto mode :
       {BluetoothCacheMode::Cached, BluetoothCacheMode::Uncached}) {
    const auto services =
        co_await BoundedAsync(
            device.GetGattServicesForUuidAsync(service_guid, mode), deadline);
    out->absent = false;
    if (services.Status() != GattCommunicationStatus::Success) {
      out->error = create_flutter_error_from_gatt_result(
          services.Status(), services.ProtocolError());
      co_return;
    }
    if (services.Services().Size() == 0) {
      out->error = create_flutter_error(
          UniversalBleErrorCode::kServiceNotFound, "Service not found");
      out->absent = true;
      continue;
    }
    // Set once an instance turns out not to have been removed.
    bool present = false;
    std::optional<FlutterError> denied;
    for (const auto &service : services.Services()) {
      bool opened = false;
      try {
        opened = co_await OpenSharedGattService(service, deadline);
      } catch (const hresult_error &err) {
        if (err.code() == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND)) {
          // The service was removed after it was listed. Try the other
          // instances, then let the next cache mode query the device again.
          continue;
        }
        throw;
      }
      present = true;
      if (!opened) {
        denied = create_flutter_error_from_gatt_communication_status(
            GattCommunicationStatus::AccessDenied);
        continue;
      }
      const auto characteristics =
          co_await BoundedAsync(service.GetCharacteristicsForUuidAsync(
                                    characteristic_guid, mode),
                                deadline);
      if (characteristics.Status() != GattCommunicationStatus::Success) {
        out->error = create_flutter_error_from_gatt_result(
            characteristics.Status(), characteristics.ProtocolError());
        co_return;
      }
      if (characteristics.Characteristics().Size() != 0) {
        out->error.reset();
        out->characteristic = characteristics.Characteristics().GetAt(0);
        co_return;
      }
    }
    if (denied.has_value()) {
      // Not absent: the characteristic may be in the denied instance.
      out->error = std::move(denied);
    } else if (present) {
      out->error = create_flutter_error(
          UniversalBleErrorCode::kCharacteristicNotFound,
          "Characteristic not found");
      out->absent = true;
    } else {
      out->error = create_flutter_error(
          UniversalBleErrorCode::kServiceNotFound, "Service not found");
      out->absent = true;
    }
  }
}

// The connection's cached characteristic for `key`, or one looked up, within
// `deadline`, and then cached. Touches nothing of the plugin, so it needs no
// lease.
inline IAsyncAction
ResolveCharacteristicAsync(std::shared_ptr<Connection> connection,
                           BluetoothLEDevice device, CharacteristicKey key,
                           Deadline deadline,
                           std::shared_ptr<CharacteristicLookup> out) {
  out->characteristic = connection->characteristics.Find(key);
  if (out->characteristic)
    co_return;
  const auto generation = connection->characteristics.Generation();
  co_await LookupCharacteristicAsync(device, key.first, key.second, deadline,
                                     out);
  // A closed connection is cleared after `closed` is set, so this cannot
  // leave an object in the cache of a connection that is gone.
  if (!out->error.has_value() && !connection->closed.load())
    connection->characteristics.Insert(generation, key, out->characteristic);
}

// How long a request waits for its turn while no earlier request is issued
// or fails. Longer than one request's lookup (kLookupBudget), so only a
// request that is stuck, not one that is slow, makes the ones after it fail.
inline constexpr auto kIssueStallLimit = std::chrono::seconds(10);
static_assert(kIssueStallLimit > kLookupBudget);

// Waits until every earlier request in the device's order has been issued or
// has failed. The wait goes on as long as the requests ahead keep moving: a
// queue of slow requests is waited out. False once none of them has moved
// for kIssueStallLimit: the request then fails (IssueTurnTimeout) rather than
// going out of order, so a request that never completes cannot stall the
// requests after it forever.
[[nodiscard]] inline IAsyncOperation<bool>
AwaitIssueTurnAsync(IssueOrder::Pending turn) {
  if (!turn)
    co_return true;
  auto seen = turn.Progress();
  while (!co_await winrt::resume_on_signal(turn.handle(), kIssueStallLimit)) {
    const auto progress = turn.Progress();
    if (progress == seen)
      co_return false;
    seen = progress;
  }
  co_return true;
}

[[nodiscard]] inline FlutterError IssueTurnTimeout() {
  return create_flutter_error(
      UniversalBleErrorCode::kOperationTimeout,
      "An earlier request to the device did not complete in time");
}

// A request's characteristic, when the request can go out at once, on the
// thread it arrived on: its turn is due and the characteristic is cached.
// Otherwise null, and the request takes ResolveInTurnAsync.
[[nodiscard]] inline GattCharacteristic
CachedForTurn(const IssueOrder::Turn &turn, Connection &connection,
              const CharacteristicKey &key) {
  return turn.Pending() ? nullptr : connection.characteristics.Find(key);
}

// Waits for the request's turn, then resolves its characteristic. The
// lookup runs inside the turn, so a burst of requests for a characteristic
// that is not cached yet looks it up once, and the rest find it cached. Its
// budget starts once the turn has come.
inline IAsyncAction
ResolveInTurnAsync(IssueOrder::Pending turn,
                   std::shared_ptr<Connection> connection,
                   BluetoothLEDevice device, CharacteristicKey key,
                   std::shared_ptr<CharacteristicLookup> out) {
  if (!co_await AwaitIssueTurnAsync(std::move(turn))) {
    out->error = IssueTurnTimeout();
    co_return;
  }
  co_await ResolveCharacteristicAsync(std::move(connection), std::move(device),
                                      std::move(key), LookupDeadline(), out);
}

// Throws the error a GATT result's status maps to, unless it is Success.
template <typename Result>
void ThrowIfFailed(std::string_view context, const std::string &target,
                   const Result &result) {
  if (result.Status() == GattCommunicationStatus::Success) {
    return;
  }
  UniversalBleLogger::LogError(
      std::string(context) + " failed <- " + target +
      " status=" + std::to_string(static_cast<int>(result.Status())));
  throw create_flutter_error_from_gatt_result(result.Status(),
                                              result.ProtocolError());
}

// The error for the exception being handled by a GATT operation admitted on
// `link` of `connection`: once the connection is closed, or that link has
// dropped, the disconnect is reported, as it is what made the operation
// fail. An operation that succeeded is not turned into a failure. Call only
// from inside a catch block.
[[nodiscard]] inline FlutterError
GattFailure(const std::shared_ptr<Connection> &connection, const uint64_t link,
            std::string_view activity) {
  if (connection &&
      (connection->closed.load() || connection->link.load() != link)) {
    return create_flutter_error(
        UniversalBleErrorCode::kDeviceDisconnected,
        "Device disconnected during " + std::string(activity));
  }
  return CurrentExceptionAsFlutterError();
}

// Called right before a request goes out, and wherever work started on one
// link must not carry on. A request admitted on `link` fails rather than
// going out after disconnect() or shutdown closed the connection, while its
// objects are still being closed, or on the link Windows re-established
// after a drop, which Dart has been told is a new one.
//
// The check and the send are deliberately not under one lock. The lock would
// be connections_mutex_, held across a WinRT call that can block, while the
// drop handler and every request to every device wait on it. And it would
// not close the gap: Windows drops and re-establishes the link on its own,
// before the plugin handles the drop, so a request can still go out on a new
// link. A lock orders the send against the plugin's handling, not the drop.
//
// A lock of the connection's own would avoid the shared mutex, but not the
// rest. It would make the drop handler, which Windows runs on the threads
// that deliver Bluetooth events, wait for a WinRT submission in flight: the
// kind of cross-wait between the platform thread and the Bluetooth service
// that deadlocked in HIL FIT-CONN-009. And it would gain little: once the
// plugin has handled a drop or disconnect(), every request fails here. Only
// one already past this check still goes out, as a request already
// dispatched does on the other platforms.
inline void ThrowIfLinkGone(const Connection &connection,
                            const uint64_t link) {
  if (connection.closed.load() || connection.link.load() != link) {
    throw create_flutter_error(UniversalBleErrorCode::kDeviceDisconnected,
                               "Device disconnected");
  }
}

// Sends a request in its turn: the link is checked right before, and the
// requests after it are let go right after, so they reach the device in the
// order the app made them.
template <typename Send>
[[nodiscard]] auto IssueInTurn(IssueOrder::Turn &turn,
                               const Connection &connection,
                               const uint64_t link, Send send) {
  ThrowIfLinkGone(connection, link);
  auto operation = send();
  turn.Issued();
  return operation;
}

// Fails a request whose characteristic lacks the property it needs.
inline void ThrowUnlessSupported(const GattCharacteristic &characteristic,
                                 const GattCharacteristicProperties property,
                                 const UniversalBleErrorCode code,
                                 const char *message) {
  if ((characteristic.CharacteristicProperties() & property) ==
      GattCharacteristicProperties::None) {
    throw create_flutter_error(code, message);
  }
}

// Thrown when a connection is found closed after an await. GattFailure turns
// it into the disconnect error.
struct ConnectionClosed {};

// A failed connection attempt. A permanent one is not retried by autoConnect.
struct ConnectFailure {
  std::string message;
  bool permanent = false;
};

// Pins this DLL for the life of the process. A worker that outlives the plugin
// keeps running plugin code, which a host that unloads the DLL would unmap.
inline bool KeepModuleLoaded() noexcept {
  static const wchar_t module_anchor = L'\0';
  HMODULE module = nullptr;
  // No logging here: a blocked log sink would stall shutdown.
  return GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                GET_MODULE_HANDLE_EX_FLAG_PIN,
                            &module_anchor, &module) != FALSE;
}

inline std::string to_lower_case(std::string value) {
  std::transform(
      value.begin(), value.end(), value.begin(),
      [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
  return value;
}

// The DeviceInformation property holding a device's Bluetooth address, as
// "xx:xx:xx:xx:xx:xx". Requested explicitly; FindAllAsync and CreateWatcher
// do not include it otherwise.
inline constexpr wchar_t kDeviceAddressKey[] =
    L"System.Devices.Aep.DeviceAddress";

[[nodiscard]] inline IPropertyValue lookup_i_property_value(
    const IMapView<hstring, IInspectable> &properties, const hstring &key,
    std::string_view property_name, std::string_view context) {
  try {
    auto value = properties.Lookup(key).try_as<IPropertyValue>();
    if (!value) {
      UniversalBleLogger::LogError(std::string(context) +
                                   ": unexpected type for " +
                                   std::string(property_name) +
                                   " property");
    }
    return value;
  } catch (const hresult_error &err) {
    UniversalBleLogger::LogError(
        std::string(context) + ": failed to lookup " +
        std::string(property_name) +
        " property (hr=" + std::to_string(err.code()) + ")");
    return nullptr;
  }
}

// Throttles the notification failure log without holding plugin state: the
// completion handler runs on the WinRT thread pool and can outlive the plugin.
// Intentionally leaked so a handler that runs during teardown cannot touch a
// destroyed object.
inline NotificationFailureLog &notification_failure_log() {
  static auto *log = new NotificationFailureLog();
  return *log;
}

// Whether the missing-interface warning below still has to be logged. The
// advertisement callback runs once per received packet and a scan can deliver
// thousands of them, so the fallback would otherwise either spam the log or
// stay silent. It is logged once per process: #373 only reproduces on affected
// hosts, so a silent fallback leaves nothing to confirm it with in the field.
inline bool should_log_missing_connectable_interface() {
  static std::atomic_bool logged{false};
  return !logged.exchange(true);
}

// Whether the missing-interface warning for extended advertisements still has
// to be logged. The interface is absent on every Windows 10 before 2004, so
// logging it on each startScan would repeat the same message for the life of
// the process. It is logged once, so a field log from such a host confirms that
// the scan is running in legacy mode (#411).
inline bool should_log_missing_extended_advertisements_interface() {
  static std::atomic_bool logged{false};
  return !logged.exchange(true);
}

inline const char *async_status_to_string(const AsyncStatus status) {
  switch (status) {
    case AsyncStatus::Started:
      return "Started";
    case AsyncStatus::Completed:
      return "Completed";
    case AsyncStatus::Canceled:
      return "Canceled";
    case AsyncStatus::Error:
      return "Error";
    default:
      return "Unknown";
  }
}

}  // namespace universal_ble
