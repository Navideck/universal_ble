// GATT client: reads, writes, descriptor accesses, service discovery and
// subscriptions.
#include "universal_ble_plugin.h"

#include "plugin_helpers.h"
#include "gatt_discovery_policy.h"

namespace universal_ble {

void UniversalBlePlugin::DiscoverServices(
    const std::string &device_id, bool with_descriptors,
    const DiscoverServicesPlatformConfig * /*platform_config*/,
    std::function<void(ErrorOr<flutter::EncodableList> reply)> result) {
  // No GATT cache control on WinRT; platform_config is ignored.
  DiscoverServicesAsync(device_id, with_descriptors, std::move(result));
}

void UniversalBlePlugin::SetNotifiable(
    const std::string &device_id, const std::string &service,
    const std::string &characteristic,
    const BleInputProperty &ble_input_property,
    std::function<void(std::optional<FlutterError> reply)> result) {
  SetNotifiableAsync(device_id, service, characteristic, ble_input_property,
                     std::move(result));
}

// Reads and writes of characteristics and descriptors (`Target`) take the
// same steps, written once here. Each request supplies `check`, run on its
// target before anything is sent, and `send`, which starts its WinRT
// operation. A read replies with the value read, a write with nothing.
//
// The request takes its connection and its turn in the device's IssueOrder
// on the platform thread, where requests arrive in call order. The hot path:
// when the turn is due and the characteristic is cached, the request is
// issued right there, as it arrives. Otherwise it moves to the thread pool,
// waits for its turn and resolves its characteristic, from the cache or by a
// lookup that fills it. Either way requests reach the device in the order the
// app made them, also when it does not await them.
//
// A descriptor request always takes the thread pool. It looks its
// characteristic and descriptor up before it awaits its turn, from Windows'
// cache when it has them, and within one lookup budget (kLookupBudget), so
// the lookup overlaps the requests before it. The requests after it wait for
// that lookup, but never past the budget.
//
// Every request is awaited on the thread pool, holding the plugin lease only
// while running, so completions do not queue up on the platform thread.
template <typename Target, typename Check, typename Send, typename Result>
fire_and_forget UniversalBlePlugin::GattRequestAsync(
    GattRequest request, Check check, Send send,
    std::function<void(Result)> result) {
  ScopedLease plugin(callback_operations_);
  if (!plugin.Acquire())
    co_return;
  auto target =
      request.device_id + " " + request.service + " " + request.characteristic;
  if (!request.descriptor.empty())
    target += " " + request.descriptor;
  UniversalBleLogger::LogDebugWithTimestamp(std::string(request.tag) + " -> " +
                                            target + request.detail);
  std::shared_ptr<Connection> connection;
  uint64_t link = 0;
  IssueOrder::Turn turn;
  try {
    const auto live = RequireLive(request.device_id);
    connection = live.connection;
    link = live.link;
    turn = TakeIssueTurn(live);
    const CharacteristicKey key{request.service, request.characteristic};
    Target gatt_target{nullptr};
    if constexpr (std::is_same_v<Target, GattCharacteristic>) {
      gatt_target = CachedForTurn(turn, *connection, key);
      if (!gatt_target) {
        co_await Unleased(plugin, winrt::resume_background());
        const auto lookup = std::make_shared<CharacteristicLookup>();
        co_await Unleased(plugin,
                          ResolveInTurnAsync(turn.Pending(), connection,
                                             live.device, key, lookup));
        gatt_target = lookup->Take();
      }
    } else {
      co_await Unleased(plugin, winrt::resume_background());
      const auto deadline = LookupDeadline();
      const auto lookup = std::make_shared<CharacteristicLookup>();
      co_await Unleased(plugin,
                        ResolveCharacteristicAsync(connection, live.device, key,
                                                   deadline, lookup));
      const auto characteristic = lookup->Take();
      const auto descriptor_guid = uuid_to_guid(request.descriptor);
      // Windows answers Cached with nothing when it has not cached the
      // characteristic's descriptors, so a miss is checked on the device.
      for (const auto mode :
           {BluetoothCacheMode::Cached, BluetoothCacheMode::Uncached}) {
        const auto found = co_await Unleased(
            plugin,
            BoundedAsync(characteristic.GetDescriptorsForUuidAsync(
                             descriptor_guid, mode),
                         deadline));
        ThrowIfFailed(request.context, target, found);
        if (found.Descriptors().Size() != 0) {
          gatt_target = found.Descriptors().GetAt(0);
          break;
        }
      }
      if (!gatt_target) {
        throw create_flutter_error(UniversalBleErrorCode::kFailed,
                                   "Descriptor not found: " +
                                       request.descriptor);
      }
      if (!co_await Unleased(plugin, AwaitIssueTurnAsync(turn.Pending())))
        throw IssueTurnTimeout();
    }
    check(gatt_target);
    auto operation = IssueInTurn(turn, *connection, live.link,
                                 [&] { return send(gatt_target); });
    co_await Unleased(plugin, winrt::resume_background());
    const auto done = co_await Unleased(plugin, std::move(operation));
    if (connection->closed.load())
      throw ConnectionClosed{};
    ThrowIfFailed(request.context, target, done);
    if constexpr (std::is_same_v<Result, std::optional<FlutterError>>) {
      safe_reply(request.context, result, std::nullopt);
    } else {
      safe_reply(request.context, result, to_bytevc(done.Value()));
    }
  } catch (const PluginGone &) {
    // The plugin is being destroyed: Dart is gone, so there is nothing
    // to reply or report to.
  } catch (...) {
    auto error = GattFailure(connection, link, request.activity);
    UniversalBleLogger::LogError(std::string(request.tag) + "_FAILED <- " +
                                 target + " " + error.message() + " (" +
                                 CurrentExceptionAsFlutterError().message() +
                                 ")");
    safe_reply(request.context, result, std::move(error));
  }
}

void UniversalBlePlugin::ReadValue(
    const std::string &device_id, const std::string &service,
    const std::string &characteristic,
    std::function<void(ErrorOr<std::vector<uint8_t>> reply)> result) {
  GattRequestAsync<GattCharacteristic>(
      {.device_id = device_id,
       .service = service,
       .characteristic = characteristic,
       .tag = "READ",
       .context = "ReadValue",
       .activity = "read"},
      [](const GattCharacteristic &target) {
        ThrowUnlessSupported(
            target, GattCharacteristicProperties::Read,
            UniversalBleErrorCode::kCharacteristicDoesNotSupportRead,
            "Characteristic does not support read");
      },
      [](const GattCharacteristic &target) {
        return target.ReadValueAsync(BluetoothCacheMode::Uncached);
      },
      std::move(result));
}

void UniversalBlePlugin::WriteValue(
    const std::string &device_id, const std::string &service,
    const std::string &characteristic, const std::vector<uint8_t> &value,
    const BleOutputProperty &ble_output_property,
    std::function<void(std::optional<FlutterError> reply)> result) {
  const bool without_response =
      ble_output_property == BleOutputProperty::kWithoutResponse;
  GattRequestAsync<GattCharacteristic>(
      {.device_id = device_id,
       .service = service,
       .characteristic = characteristic,
       .tag = "WRITE",
       .detail = " len=" + std::to_string(value.size()) + " property=" +
                 std::to_string(static_cast<int>(ble_output_property)),
       .context = "WriteValue",
       .activity = "write"},
      [without_response](const GattCharacteristic &target) {
        if (without_response) {
          ThrowUnlessSupported(
              target, GattCharacteristicProperties::WriteWithoutResponse,
              UniversalBleErrorCode::
                  kCharacteristicDoesNotSupportWriteWithoutResponse,
              "Characteristic does not support WriteWithoutResponse");
        } else {
          ThrowUnlessSupported(
              target, GattCharacteristicProperties::Write,
              UniversalBleErrorCode::kCharacteristicDoesNotSupportWrite,
              "Characteristic does not support Write");
        }
      },
      [value, without_response](const GattCharacteristic &target) {
        return target.WriteValueWithResultAsync(
            from_bytevc(value), without_response
                                    ? GattWriteOption::WriteWithoutResponse
                                    : GattWriteOption::WriteWithResponse);
      },
      std::move(result));
}

void UniversalBlePlugin::ReadDescriptorValue(
    const std::string &device_id, const std::string &service,
    const std::string &characteristic, const std::string &descriptor,
    std::function<void(ErrorOr<std::vector<uint8_t>> reply)> result) {
  GattRequestAsync<GattDescriptor>(
      {.device_id = device_id,
       .service = service,
       .characteristic = characteristic,
       .descriptor = descriptor,
       .tag = "READ_DESCRIPTOR",
       .context = "ReadDescriptorValue",
       .activity = "descriptor read"},
      [](const GattDescriptor &) {},
      [](const GattDescriptor &target) {
        return target.ReadValueAsync(BluetoothCacheMode::Uncached);
      },
      std::move(result));
}

void UniversalBlePlugin::WriteDescriptorValue(
    const std::string &device_id, const std::string &service,
    const std::string &characteristic, const std::string &descriptor,
    const std::vector<uint8_t> &value,
    std::function<void(std::optional<FlutterError> reply)> result) {
  GattRequestAsync<GattDescriptor>(
      {.device_id = device_id,
       .service = service,
       .characteristic = characteristic,
       .descriptor = descriptor,
       .tag = "WRITE_DESCRIPTOR",
       .detail = " len=" + std::to_string(value.size()),
       .context = "WriteDescriptorValue",
       .activity = "descriptor write"},
      [](const GattDescriptor &) {},
      [value](const GattDescriptor &target) {
        return target.WriteValueWithResultAsync(from_bytevc(value));
      },
      std::move(result));
}

void UniversalBlePlugin::RequestMtu(
    const std::string &device_id, int64_t expected_mtu,
    std::function<void(ErrorOr<int64_t> reply)> result) {
  UniversalBleLogger::LogDebugWithTimestamp(
      "REQUEST_MTU -> " + device_id +
      " expected=" + std::to_string(expected_mtu));
  try {
    const auto session = RequireLive(device_id).session;
    // Windows negotiates the MTU itself; this reports the current value.
    result(static_cast<int64_t>(session.MaxPduSize()));
  } catch (...) {
    result(CurrentExceptionAsFlutterError());
  }
}

// After a service change, each subscription's characteristic is looked up
// again and its handler moved to the new object; Microsoft specifies Cached
// here, as Windows refreshes its cache while processing the change. A
// subscription whose characteristic is gone is dropped. One whose lookup
// fails otherwise, as it can while Windows is still processing the change,
// keeps its handler and is tried again, a bounded number of times. A refresh
// overtaken by a later service change leaves the subscriptions to the
// refresh that change started.
//
// A subscription with a CCCD write in flight is refreshed too: the write
// reads the subscription's object and handler only once it is done. It is
// not dropped, though, even when its characteristic is gone: the write owns
// the entry until it settles, and would otherwise find it missing and report
// a disconnect on a link that is up. The refresh marks it instead
// (Subscription::refresh_deferred), and the write refreshes the subscriptions
// again once it settles (SetNotifiableAsync), which drops it then. The mark,
// rather than the write's own count of service changes, tells the write: the
// change that started this refresh may have come before the write took that
// count.
fire_and_forget UniversalBlePlugin::RefreshSubscriptionsAsync(
    std::weak_ptr<Connection> weak_connection) {
  constexpr int kRetries = 2;
  ScopedLease plugin(callback_operations_);
  if (!plugin.Acquire())
    co_return;
  try {
    co_await Unleased(plugin, winrt::resume_background());
    const auto connection = weak_connection.lock();
    if (!connection)
      co_return;
    std::vector<CharacteristicKey> keys;
    BluetoothLEDevice device{nullptr};
    uint64_t services_changes = 0;
    uint64_t link = 0;
    {
      std::lock_guard lock(connections_mutex_);
      if (connection->closed.load())
        co_return;
      device = connection->objects.device;
      services_changes = connection->services_changes;
      link = connection->link.load();
      for (const auto &[key, subscription] :
           connection->objects.subscriptions) {
        if (subscription.token.has_value())
          keys.push_back(key);
      }
    }
    for (int pass = 0; !keys.empty(); ++pass) {
      if (pass > 0) {
        co_await Unleased(plugin,
                          winrt::resume_after(
                              std::chrono::milliseconds(250 * pass)));
      }
      std::vector<CharacteristicKey> failed;
      for (const auto &key : keys) {
        const auto lookup = std::make_shared<CharacteristicLookup>();
        std::optional<event_token> added;
        try {
          co_await Unleased(plugin, ResolveCharacteristicAsync(
                                        connection, device, key,
                                        LookupDeadline(), lookup));
          if (!lookup->error.has_value()) {
            added = RegisterValueChangedHandler(connection, link, key.first,
                                                key.second,
                                                lookup->characteristic);
          }
        } catch (const PluginGone &) {
          throw;
        } catch (...) {
          // WinRT throws, rather than reporting a status, for a service
          // object the change has made invalid.
          lookup->error = CurrentExceptionAsFlutterError();
          lookup->absent = false;
        }
        // The handler and object that are no longer needed.
        GattCharacteristic stale{nullptr};
        std::optional<event_token> stale_token;
        bool superseded = false;
        {
          std::lock_guard lock(connections_mutex_);
          auto &subscriptions = connection->objects.subscriptions;
          const auto it = subscriptions.find(key);
          // A link drop has also dropped the subscriptions, so any that
          // match `key` now were made on the next link.
          superseded = connection->closed.load() ||
                       connection->services_changes != services_changes ||
                       connection->link.load() != link;
          if (superseded || it == subscriptions.end() ||
              !it->second.token.has_value()) {
            stale = lookup->characteristic;
            stale_token = added;
          } else if (!added.has_value() && !lookup->absent) {
            failed.push_back(key);
          } else if (!added.has_value() && it->second.operation != 0) {
            it->second.refresh_deferred = true;
            UniversalBleLogger::LogInfo(
                "Leaving the subscription to " + key.second +
                " to its CCCD write in flight; its characteristic is gone "
                "after a service change");
          } else if (!added.has_value()) {
            UniversalBleLogger::LogWarning(
                "Dropping the subscription to " + key.second +
                " after a service change: " + lookup->error->message());
            stale = it->second.characteristic;
            stale_token = it->second.token;
            subscriptions.erase(it);
          } else {
            stale = std::exchange(it->second.characteristic,
                                  lookup->characteristic);
            stale_token = std::exchange(it->second.token, added);
          }
        }
        if (stale && stale_token.has_value()) {
          Attempt("RefreshSubscriptions remove handler",
                  [&] { stale.ValueChanged(stale_token.value()); });
        }
        if (superseded)
          co_return;
      }
      if (!failed.empty() && pass >= kRetries) {
        for (const auto &key : failed) {
          UniversalBleLogger::LogWarning(
              "Keeping the subscription to " + key.second +
              " after a service change; its characteristic could not be "
              "looked up again");
        }
        co_return;
      }
      keys = std::move(failed);
    }
  } catch (const PluginGone &) {
    // The plugin is being destroyed: Dart is gone, so there is nothing
    // to reply or report to.
  } catch (...) {
    LogCurrentException("RefreshSubscriptionsAsync");
  }
}

// Discovery is on demand: the services come from Windows' cache, which the
// connection filled when it was confirmed, their characteristics are read
// from the device, their descriptors, when asked, from Windows' cache, and all
// of them are released once the reply is built.
//
// While Windows processes a Service Changed indication, a service object
// from before the change fails: AccessDenied, or ERROR_FILE_NOT_FOUND or
// RO_E_CLOSED once its handles are gone. Discovery then starts over from the
// service query, a bounded number of times, before the error fails it.
//
// A discovery belongs to the link it was called on: once that link is gone,
// it neither runs again nor replies with that link's services.
fire_and_forget UniversalBlePlugin::DiscoverServicesAsync(
    std::string device_id, bool with_descriptors,
    std::function<void(ErrorOr<flutter::EncodableList> reply)> result) {
  constexpr int kStaleRetries = 2;
  ScopedLease plugin(callback_operations_);
  if (!plugin.Acquire())
    co_return;
  std::shared_ptr<Connection> connection;
  uint64_t link = 0;
  try {
    const auto connected = RequireConnected(device_id);
    connection = connected.connection;
    link = connected.link;
    co_await Unleased(plugin, winrt::resume_background());
    for (int pass = 0;; ++pass) {
      // Checked around each pass, not between its reads: a pass that ran
      // into a drop is discarded by the check after it, and its reads change
      // nothing on the device.
      ThrowIfLinkGone(*connection, connected.link);
      const auto discovery = std::make_shared<ServiceDiscovery>();
      const auto cache_generation = connection->characteristics.Generation();
      co_await Unleased(plugin, DiscoverServicesOnceAsync(
                                    connected.device, with_descriptors,
                                    connection, cache_generation, discovery));
      ThrowIfLinkGone(*connection, connected.link);
      if (!discovery->error.has_value()) {
        safe_reply("DiscoverServices", result, std::move(discovery->services));
        co_return;
      }
      if (!discovery->stale || pass >= kStaleRetries)
        throw discovery->error.value();
      UniversalBleLogger::LogInfo(
          "DiscoverServices: a service failed during a service change; "
          "discovering again");
      co_await Unleased(plugin,
                        winrt::resume_after(
                            std::chrono::milliseconds(250 * (pass + 1))));
    }
  } catch (const PluginGone &) {
    // The plugin is being destroyed: Dart is gone, so there is nothing
    // to reply or report to.
  } catch (...) {
    safe_reply("DiscoverServices", result,
               GattFailure(connection, link, "discovery"));
  }
}

// One discovery pass. Touches nothing of the plugin, so it needs no lease.
//
// If Windows denies access to HID over GATT, which it reserves for itself,
// the service is skipped.
IAsyncAction UniversalBlePlugin::DiscoverServicesOnceAsync(
    BluetoothLEDevice device, bool with_descriptors,
    std::shared_ptr<Connection> connection, uint64_t cache_generation,
    std::shared_ptr<ServiceDiscovery> out) {
  try {
    // The device is read only when Windows has not cached the services.
    // Each query is bounded (BoundedAsync), as a lookup's are: one Windows
    // leaves pending would otherwise hold the discovery until the link
    // closes.
    auto services = co_await BoundedAsync(
        device.GetGattServicesAsync(BluetoothCacheMode::Cached));
    if (services.Status() != GattCommunicationStatus::Success ||
        services.Services().Size() == 0) {
      services = co_await BoundedAsync(
          device.GetGattServicesAsync(BluetoothCacheMode::Uncached));
    }
    ThrowIfFailed("DiscoverServices", "services", services);
    for (const auto &service : services.Services()) {
      const auto service_uuid = guid_to_uuid(service.Uuid());
      GattCharacteristicsResult characteristics{nullptr};
      try {
        characteristics = co_await BoundedAsync(
            service.GetCharacteristicsAsync(BluetoothCacheMode::Uncached));
      } catch (const hresult_error &err) {
        if (err.code() != E_ACCESSDENIED ||
            service.Uuid() != GattServiceUuids::HumanInterfaceDevice())
          throw;
      }
      if (!characteristics ||
          classify_discovery_status(characteristics.Status()) ==
              GattDiscoveryAction::kSkipDenied) {
        UniversalBleLogger::LogInfo("Skipping denied service " + service_uuid);
        continue;
      }
      ThrowIfFailed("DiscoverServices", service_uuid, characteristics);
      flutter::EncodableList universal_characteristics;
      for (const auto &characteristic : characteristics.Characteristics()) {
        const auto characteristic_uuid = guid_to_uuid(characteristic.Uuid());
        // Keep the discovered objects, as Windows 10 rejects reading the same
        // service's characteristics a second time (#418).
        connection->characteristics.Insert(
            cache_generation,
            CharacteristicKey{service_uuid, characteristic_uuid},
            characteristic);
        auto descriptors = flutter::EncodableList();
        if (with_descriptors) {
          // A failed descriptor query leaves the characteristic listed with
          // no descriptors rather than failing the whole discovery.
          try {
            const auto found = co_await BoundedAsync(
                characteristic.GetDescriptorsAsync(BluetoothCacheMode::Cached));
            if (found.Status() == GattCommunicationStatus::Success) {
              for (const auto &descriptor : found.Descriptors()) {
                descriptors.push_back(flutter::CustomEncodableValue(
                    UniversalBleDescriptor(guid_to_uuid(descriptor.Uuid()))));
              }
            } else {
              UniversalBleLogger::LogError(
                  "DiscoverServices: descriptor query for " +
                  characteristic_uuid + " failed with status " +
                  std::to_string(static_cast<int>(found.Status())));
            }
          } catch (const hresult_error &) {
            descriptors.clear();
            LogCurrentException("DiscoverServices descriptor query");
          }
        }
        universal_characteristics.push_back(
            flutter::CustomEncodableValue(UniversalBleCharacteristic(
                characteristic_uuid,
                properties_to_flutter_encodable(
                    characteristic.CharacteristicProperties()),
                descriptors)));
      }
      auto universal_service = UniversalBleService(service_uuid);
      universal_service.set_characteristics(universal_characteristics);
      out->services.push_back(flutter::CustomEncodableValue(universal_service));
    }
  } catch (const hresult_error &err) {
    const auto code = err.code();
    out->stale = code == E_ACCESSDENIED ||
                 code == HRESULT_FROM_WIN32(ERROR_FILE_NOT_FOUND) ||
                 code == RO_E_CLOSED;
    out->error = CurrentExceptionAsFlutterError();
  } catch (...) {
    // Every error is reported through `out`, the stale ones above included.
    out->error = CurrentExceptionAsFlutterError();
  }
}

// Writes the CCC descriptor and keeps the subscription in step with it. The
// handler is installed before an enabling write, because a peripheral may
// notify as soon as it has processed the write, before the WinRT operation
// completes. One CCCD write runs per characteristic at a time.
fire_and_forget UniversalBlePlugin::SetNotifiableAsync(
    std::string device_id, std::string service, std::string characteristic,
    BleInputProperty ble_input_property,
    const std::function<void(std::optional<FlutterError> reply)> result) {
  ScopedLease plugin(callback_operations_);
  if (!plugin.Acquire())
    co_return;
  const auto target = device_id + " " + service + " " + characteristic;
  const CharacteristicKey key{service, characteristic};
  std::shared_ptr<Connection> connection;
  uint64_t link = 0;
  GattCharacteristic gatt_characteristic{nullptr};
  std::optional<event_token> provisional_token;
  uint64_t operation = 0;
  // A refresh left this operation's subscription to it; taken when it settles.
  bool refresh_deferred = false;
  // Undoes a started operation: removes a handler installed for it, and
  // forgets a subscription that has no handler.
  const auto roll_back = [&]() noexcept {
    if (provisional_token.has_value()) {
      Attempt("SET_NOTIFY remove provisional handler",
              [&] { gatt_characteristic.ValueChanged(*provisional_token); });
      provisional_token.reset();
    }
    if (operation == 0)
      return;
    Attempt("SET_NOTIFY roll back", [&] {
      std::lock_guard lock(connections_mutex_);
      auto &subscriptions = connection->objects.subscriptions;
      const auto it = subscriptions.find(key);
      if (it != subscriptions.end() && it->second.operation == operation) {
        it->second.operation = 0;
        refresh_deferred = std::exchange(it->second.refresh_deferred, false);
        if (!it->second.token.has_value())
          subscriptions.erase(it);
      }
    });
    operation = 0;
  };

  // GattServicesChanged events seen when the request started. A change
  // while the CCCD write runs may have made its object, or the
  // subscription's, stale; the subscriptions are refreshed once it is done.
  // They are also refreshed when a refresh left this subscription to the
  // write, however early the change behind that refresh came.
  uint64_t services_changes = 0;
  const auto refresh_if_services_changed = [&]() noexcept {
    if (!connection)
      return;
    bool changed = false;
    Attempt("SET_NOTIFY services changed", [&] {
      std::lock_guard lock(connections_mutex_);
      changed = !connection->closed.load() &&
                (refresh_deferred ||
                 connection->services_changes != services_changes);
    });
    if (changed)
      RefreshSubscriptionsAsync(connection);
  };

  IssueOrder::Turn turn;
  try {
    UniversalBleLogger::LogDebugWithTimestamp(
        "SET_NOTIFY -> " + target +
        " input=" + std::to_string(static_cast<int>(ble_input_property)));
    const auto live = RequireLive(device_id);
    connection = live.connection;
    link = live.link;
    turn = TakeIssueTurn(live);
    // Read before the characteristic is: a service change after this point
    // may have made the object stale, and is caught once the write is done.
    {
      std::lock_guard lock(connections_mutex_);
      services_changes = connection->services_changes;
    }
    gatt_characteristic = CachedForTurn(turn, *connection, key);
    if (!gatt_characteristic) {
      co_await Unleased(plugin, winrt::resume_background());
      const auto lookup = std::make_shared<CharacteristicLookup>();
      co_await Unleased(plugin, ResolveInTurnAsync(turn.Pending(), connection,
                                                   live.device, key, lookup));
      gatt_characteristic = lookup->Take();
    }

    auto descriptor_value =
        GattClientCharacteristicConfigurationDescriptorValue::None;
    if (ble_input_property == BleInputProperty::kNotification) {
      descriptor_value =
          GattClientCharacteristicConfigurationDescriptorValue::Notify;
      ThrowUnlessSupported(
          gatt_characteristic, GattCharacteristicProperties::Notify,
          UniversalBleErrorCode::kCharacteristicDoesNotSupportNotify,
          "Characteristic does not support notify");
    } else if (ble_input_property == BleInputProperty::kIndication) {
      descriptor_value =
          GattClientCharacteristicConfigurationDescriptorValue::Indicate;
      ThrowUnlessSupported(
          gatt_characteristic, GattCharacteristicProperties::Indicate,
          UniversalBleErrorCode::kCharacteristicDoesNotSupportIndicate,
          "Characteristic does not support indicate");
    }
    const bool enabling =
        descriptor_value !=
        GattClientCharacteristicConfigurationDescriptorValue::None;

    // Claimed only once it is this request's turn, so the claim is not held
    // while an earlier request is still looking its characteristic up.
    bool subscribed = false;
    {
      std::lock_guard lock(connections_mutex_);
      // Under the lock, so the claim cannot land in the subscriptions of the
      // next link, or of a closed connection: both are swapped out under it.
      ThrowIfLinkGone(*connection, live.link);
      auto &subscription = connection->objects.subscriptions[key];
      if (subscription.operation != 0) {
        throw create_flutter_error(
            UniversalBleErrorCode::kFailed,
            "Another notification operation is already running for this "
            "characteristic");
      }
      operation = ++connection->next_operation;
      subscription.operation = operation;
      subscribed = subscription.token.has_value();
    }
    if (enabling && !subscribed) {
      provisional_token = RegisterValueChangedHandler(
          connection, live.link, service, characteristic, gatt_characteristic);
    }

    // Checks the link again, as registering the handler took time.
    auto request = IssueInTurn(turn, *connection, live.link, [&] {
      return gatt_characteristic
          .WriteClientCharacteristicConfigurationDescriptorWithResultAsync(
              descriptor_value);
    });
    co_await Unleased(plugin, winrt::resume_background());
    const auto write = co_await Unleased(plugin, std::move(request));
    if (connection->closed.load())
      throw ConnectionClosed{};
    ThrowIfFailed("SetNotifiable", target, write);

    GattCharacteristic unsubscribed{nullptr};
    std::optional<event_token> unsubscribed_token;
    {
      std::lock_guard lock(connections_mutex_);
      auto &subscriptions = connection->objects.subscriptions;
      const auto it = subscriptions.find(key);
      if (connection->closed.load() || it == subscriptions.end() ||
          it->second.operation != operation) {
        // Dropped with the link meanwhile.
        throw create_flutter_error(
            UniversalBleErrorCode::kDeviceDisconnected,
            enabling ? "Device disconnected while subscribing"
                     : "Device disconnected while unsubscribing");
      }
      if (!enabling) {
        unsubscribed = it->second.characteristic;
        unsubscribed_token = it->second.token;
        subscriptions.erase(it);
      } else {
        if (provisional_token.has_value()) {
          it->second.characteristic = gatt_characteristic;
          it->second.token = std::exchange(provisional_token, std::nullopt);
        }
        it->second.operation = 0;
        refresh_deferred = std::exchange(it->second.refresh_deferred, false);
      }
      operation = 0;
    }
    if (unsubscribed && unsubscribed_token.has_value()) {
      unsubscribed.ValueChanged(unsubscribed_token.value());
      UniversalBleLogger::LogInfo("Unsubscribed " + characteristic);
    }
    refresh_if_services_changed();
    safe_reply("SetNotifiable", result, std::nullopt);
  } catch (const PluginGone &) {
    // Shutdown closes every connection; only this frame's handler is left.
    operation = 0;
    roll_back();
  } catch (...) {
    auto error = GattFailure(connection, link, "subscription");
    UniversalBleLogger::LogError("SET_NOTIFY failed: " + error.message() +
                                 " <- " + target);
    roll_back();
    // A refresh during the write left its subscription alone; this one
    // settles it.
    refresh_if_services_changed();
    safe_reply("SetNotifiable", result, std::move(error));
  }
}

event_token UniversalBlePlugin::RegisterValueChangedHandler(
    const std::shared_ptr<Connection> &connection, const uint64_t link,
    const std::string &service_id, const std::string &characteristic_id,
    const GattCharacteristic &characteristic) {
  return characteristic.ValueChanged(Guarded(
      [this, weak_connection = std::weak_ptr(connection), link,
       device_id = mac_address_to_str(connection->address), service_id,
       characteristic_id](const GattCharacteristic &,
                          const GattValueChangedEventArgs &args) {
        GattCharacteristicValueChanged(weak_connection, link, device_id,
                                       service_id, characteristic_id, args);
      }));
}

// Checked again on the platform thread: a drop posts its disconnect after
// raising `link`, so a value posted after the disconnect is not delivered.
void UniversalBlePlugin::GattCharacteristicValueChanged(
    const std::weak_ptr<Connection> &weak_connection, const uint64_t link,
    const std::string &device_id, const std::string &service_id,
    const std::string &characteristic_id,
    const GattValueChangedEventArgs &args) {
  const auto is_current = [link](const std::shared_ptr<Connection> &record) {
    return record && !record->closed.load() && record->link.load() == link;
  };
  try {
    if (!is_current(weak_connection.lock())) {
      UniversalBleLogger::LogDebug(
          "Ignoring a notification from a closed connection or dropped link");
      return;
    }
    const auto bytes = to_bytevc(args.CharacteristicValue());

    UniversalBleLogger::LogVerboseWithTimestamp(
        "NOTIFY <- " + device_id + " " + characteristic_id +
        " len=" + std::to_string(bytes.size()));

    const auto timestamp = GetCurrentTimestampMillis();
    PostCentralReport([is_current, weak_connection, device_id, service_id,
                       characteristic_id, bytes,
                       timestamp](UniversalBleCallbackChannel *channel) {
      if (!is_current(weak_connection.lock())) {
        return;
      }
      channel->OnValueChanged(device_id, characteristic_id, &service_id, bytes,
                              &timestamp, SuccessCallback, ErrorCallback);
    });
  } catch (...) {
    LogCurrentException("GattCharacteristicValueChanged");
  }
}

}  // namespace universal_ble
