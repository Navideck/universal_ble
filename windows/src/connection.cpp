// Connections: one record per address, connect and autoConnect,
// disconnect, link loss, and closing WinRT objects off the UI thread.
//
// A record is in connections_ exactly while `closed` is false: TakeLocked is
// the only way out of the map, and it sets the flag. So a coroutine that
// holds a record checks `closed` to know whether it is still current.
#include "universal_ble_plugin.h"

#include "plugin_helpers.h"

namespace universal_ble {

ErrorOr<BleConnectionState> UniversalBlePlugin::GetConnectionState(
    const std::string &device_id) {
  try {
    // Read under the lock, as StartConnect does: objects are closed only
    // after TakeLocked removes their record, so a close cannot happen between
    // the lookup and the read and make the read throw.
    std::lock_guard lock(connections_mutex_);
    const auto it = connections_.find(str_to_mac_address(device_id));
    if (it == connections_.end() || !it->second->connected) {
      return BleConnectionState::kDisconnected;
    }
    return it->second->objects.device.ConnectionStatus() ==
                   BluetoothConnectionStatus::Connected
               ? BleConnectionState::kConnected
               : BleConnectionState::kDisconnected;
  } catch (...) {
    return CurrentExceptionAsFlutterError();
  }
}

// platform_config has Apple and Android options only; Windows has none.
std::optional<FlutterError> UniversalBlePlugin::Connect(
    const std::string &device_id, const bool *auto_connect,
    const ConnectionPlatformConfig * /*platform_config*/) {
  // Pigeon's handlers catch only std::exception, so errors are returned.
  try {
    StartConnect(str_to_mac_address(device_id),
                 auto_connect != nullptr && *auto_connect);
  } catch (const FlutterError &error) {
    return error;
  }
  return std::nullopt;
}

// A connected record answers at once and takes the request's autoConnect
// setting, unless Windows cannot maintain its session: then autoConnect is
// not possible and the record is replaced by an attempt that reports why. A
// pending attempt with the same setting absorbs the request; a different
// setting replaces it, so a timed-out auto-connect cannot impose its policy on
// a later plain connect().
//
// A connected record is confirmed before it is reported: right after the
// peripheral drops the link, Windows can still report the old link as
// connected for a moment (HIL FIT-CONN-009). `stale_connection` names a
// record that failed that confirmation, which is replaced although it still
// looks connected. ConnectionStatus is a local property read, so it is read
// under the lock, as in ConfirmLinkAsync.
//
// Closing a record that was reported connected drops its subscriptions, so
// Dart has to learn of it. Not with a disconnect now: Dart's connect()
// completes on the first connection event, and would fail while the new
// attempt goes on. The new record reports it once it is connected
// (Connection::replaced_connected); a failed attempt reports its failure,
// which is the disconnect.
void UniversalBlePlugin::StartConnect(
    const uint64_t bluetooth_address, const bool auto_connect,
    const std::shared_ptr<Connection> &stale_connection) {
  std::shared_ptr<Connection> connection;
  ConnectionObjects stale;
  AddressCleanupGate::Reservation stale_reservation;
  {
    std::lock_guard lock(connections_mutex_);
    const auto it = connections_.find(bluetooth_address);
    // Replace `stale_connection` only while it is still the address's record:
    // disconnect(), shutdown, a link loss or a newer connect() may have
    // removed or replaced it while its link was being confirmed.
    if (stale_connection &&
        (it == connections_.end() || it->second != stale_connection)) {
      return;
    }
    if (it != connections_.end()) {
      const auto existing = it->second;
      if (existing->connected) {
        bool linked = false;
        try {
          linked = existing != stale_connection &&
                   existing->objects.device.ConnectionStatus() ==
                       BluetoothConnectionStatus::Connected;
        } catch (...) {
          LogCurrentException("Connect: inspect existing connection");
        }
        if (linked && (!auto_connect || existing->maintained)) {
          existing->auto_connect = auto_connect;
          ConfirmLinkAsync(existing, LinkCheck::kExistingLink);
          return;
        }
      } else if (!stale_connection && existing->auto_connect == auto_connect) {
        return;
      }
    }
    // Carried over from an attempt that is replaced before it reported the
    // loss.
    const bool replaced_connected =
        it != connections_.end() &&
        (it->second->connected || it->second->replaced_connected);
    if (it != connections_.end()) {
      stale = TakeLocked(it->second, stale_reservation);
    }
    connection = std::make_shared<Connection>(
        bluetooth_address, ++next_connect_generation_, auto_connect);
    connection->replaced_connected = replaced_connected;
    connections_.emplace(bluetooth_address, connection);
    latest_generations_[bluetooth_address] = connection->generation;
  }
  CloseConnection(bluetooth_address, std::move(stale),
                  std::move(stale_reservation));
  ConnectAsync(connection);
}

std::optional<FlutterError> UniversalBlePlugin::Disconnect(
    const std::string &device_id) {
  const auto parsed = parse_mac_address(device_id);
  if (!parsed.has_value()) {
    return create_flutter_error(UniversalBleErrorCode::kIllegalArgument,
                                "Invalid deviceId: " + device_id);
  }
  const auto address = parsed.value();
  ConnectionObjects closing;
  AddressCleanupGate::Reservation reservation;
  {
    std::lock_guard lock(connections_mutex_);
    const auto it = connections_.find(address);
    if (it != connections_.end()) {
      closing = TakeLocked(it->second, reservation);
    }
    NotifyConnectionChanged(address, false, std::nullopt,
                            LatestGenerationLocked(address), true);
  }
  CloseConnection(address, std::move(closing), std::move(reservation));
  return std::nullopt;
}

LiveConnection
UniversalBlePlugin::RequireConnected(const std::string &device_id) {
  std::lock_guard lock(connections_mutex_);
  const auto it = connections_.find(str_to_mac_address(device_id));
  if (it == connections_.end()) {
    throw create_flutter_error(UniversalBleErrorCode::kDeviceNotFound,
                               "Unknown deviceId: " + device_id);
  }
  if (!it->second->connected) {
    // An autoConnect record whose link is down, or an attempt still running.
    throw create_flutter_error(UniversalBleErrorCode::kDeviceDisconnected,
                               "Device Disconnected");
  }
  return {it->second, it->second->objects.device, it->second->objects.session,
          it->second->link.load()};
}

LiveConnection UniversalBlePlugin::RequireLive(const std::string &device_id) {
  auto live = RequireConnected(device_id);
  bool linked = true;
  try {
    linked = live.device.ConnectionStatus() ==
             BluetoothConnectionStatus::Connected;
  } catch (...) {
    LogCurrentException("RequireLive: ConnectionStatus");
  }
  if (!linked) {
    throw create_flutter_error(UniversalBleErrorCode::kDeviceDisconnected,
                               "Device Disconnected");
  }
  return live;
}

IssueOrder::Turn UniversalBlePlugin::TakeIssueTurn(const LiveConnection &live) {
  std::lock_guard lock(connections_mutex_);
  // Under the lock that a drop replaces the order under.
  ThrowIfLinkGone(*live.connection, live.link);
  return live.connection->issue_order.Take();
}

void UniversalBlePlugin::NotifyConnectionChanged(
    const uint64_t bluetooth_address, const bool connected,
    std::optional<std::string> error, const uint64_t generation,
    const bool removed) {
  ui_thread_handler_.Post([this, bluetooth_address, connected,
                           error = std::move(error), generation, removed] {
    {
      std::lock_guard lock(connections_mutex_);
      const auto it = connections_.find(bluetooth_address);
      const bool current =
          LatestGenerationLocked(bluetooth_address) == generation &&
          (removed ||
           (it != connections_.end() && it->second->generation == generation));
      if (!current) {
        UniversalBleLogger::LogDebug(
            "Ignoring a queued connection event for an earlier connection");
        return;
      }
    }
    const std::string *error_ptr = error.has_value() ? &error.value() : nullptr;
    // WinRT reports no numeric code for connection failures.
    callback_channel_->OnConnectionChanged(
        mac_address_to_str(bluetooth_address), connected, error_ptr, nullptr,
        nullptr, SuccessCallback, ErrorCallback);
  });
}

uint64_t UniversalBlePlugin::LatestGenerationLocked(
    const uint64_t bluetooth_address) const {
  const auto it = latest_generations_.find(bluetooth_address);
  return it == latest_generations_.end() ? 0 : it->second;
}

ConnectionObjects UniversalBlePlugin::TakeLocked(
    std::shared_ptr<Connection> connection,
    AddressCleanupGate::Reservation &reservation) {
  if (!connection->closed.exchange(true)) {
    connections_.erase(connection->address);
  }
  reservation = std::move(connection->reservation);
  auto objects = std::exchange(connection->objects, {});
  // After `closed` is set, so no lookup can cache into it afterwards.
  objects.characteristics = connection->characteristics.Clear();
  return objects;
}

void UniversalBlePlugin::FailConnection(
    const std::shared_ptr<Connection> &connection,
    const std::string &error) noexcept {
  Attempt("FailConnection", [&] {
    ConnectionObjects closing;
    AddressCleanupGate::Reservation reservation;
    {
      std::lock_guard lock(connections_mutex_);
      // A connection already reported connected is not failed by a late
      // result of a competing confirmation.
      if (connection->closed.load() || connection->connected) {
        UniversalBleLogger::LogDebug("Ignoring failure of an earlier attempt: " +
                                     error);
        return;
      }
      UniversalBleLogger::LogError(error);
      closing = TakeLocked(connection, reservation);
      NotifyConnectionChanged(connection->address, false, error,
                              connection->generation, true);
    }
    CloseConnection(connection->address, std::move(closing),
                    std::move(reservation));
  });
}

// Creates the connection's WinRT objects and hands them to the record, then
// leaves reporting to ConfirmLinkAsync. A failed autoConnect attempt is
// retried here, before the record holds anything: the device may be out of
// range, or unknown to Windows until it advertises again.
//
// The plugin lease is held only while this coroutine runs, never while it is
// suspended: Windows can take seconds to give up on an unreachable device
// and an attempt cannot be cancelled. A superseded attempt stops at its next
// check; whoever removed the record closes what it holds.
//
// Every WinRT object of the connection is created on the thread pool, not on
// the platform thread. C++/WinRT resumes on the calling thread, so the
// objects would otherwise belong to the platform thread, which the Bluetooth
// service calls back into; a Close() waiting on that service then deadlocks
// the platform thread (HIL FIT-CONN-009).
fire_and_forget UniversalBlePlugin::ConnectAsync(
    std::shared_ptr<Connection> connection) {
  constexpr auto kConnectionCleanupWait = std::chrono::seconds(10);
  constexpr auto kAutoConnectRetryDelay = std::chrono::seconds(2);
  ScopedLease plugin(callback_operations_);
  if (!plugin.Acquire())
    co_return;
  const auto address = connection->address;
  const std::weak_ptr<Connection> weak = connection;
  // Objects not yet handed to the record, and the address while they exist.
  ConnectionObjects pending;
  AddressCleanupGate::Reservation ownership;
  bool maintained = false;
  for (int attempt = 0;; ++attempt) {
    std::optional<ConnectFailure> failure;
    try {
      if (attempt == 0) {
        co_await Unleased(plugin, winrt::resume_background());
      } else {
        co_await Unleased(plugin, winrt::resume_after(kAutoConnectRetryDelay));
      }
      // Old objects can deny a new connection's lookups until their Close
      // finishes, so wait until every earlier close of the address is done.
      const auto deadline =
          std::chrono::steady_clock::now() + kConnectionCleanupWait;
      for (;;) {
        std::shared_ptr<const AddressCleanupGate::Signal> released;
        {
          std::lock_guard lock(connections_mutex_);
          if (connection->closed.load())
            co_return;
          released = cleanup_gate_.Released(address);
          if (!released) {
            ownership = cleanup_gate_.Reserve(address);
            break;
          }
        }
        // resume_on_signal on a null handle never resumes: SetThreadpoolWait
        // with no handle drops the timeout too. Fail instead, as IssueOrder
        // does; an autoConnect attempt retries once the close is done.
        if (released->handle() == nullptr)
          throw ConnectFailure{
              "Could not wait for the previous connection to close"};
        const auto remaining = std::chrono::duration_cast<TimeSpan>(
            deadline - std::chrono::steady_clock::now());
        if (remaining <= TimeSpan::zero())
          throw ConnectFailure{
              "Previous connection to the device is still closing"};
        co_await Unleased(
            plugin, winrt::resume_on_signal(released->handle(), remaining));
      }

      pending.device = co_await Unleased(
          plugin, BluetoothLEDevice::FromBluetoothAddressAsync(address));
      // Superseded or disconnected meanwhile: do not create a session, or
      // turn MaintainConnection on, for a record nobody owns any more.
      if (connection->closed.load())
        throw ConnectionClosed{};
      if (!pending.device)
        throw ConnectFailure{
            "Failed to get device. Windows only knows a device that is "
            "paired or was seen in a recent scan"};
      UniversalBleLogger::LogInfo("ConnectionLog: Device found");
      pending.session = co_await Unleased(
          plugin, GattSession::FromDeviceIdAsync(
                      pending.device.BluetoothDeviceId()));
      if (connection->closed.load())
        throw ConnectionClosed{};
      // The session keeps the link up while nothing else holds it: no GATT
      // object is held until a request or subscription needs one. For
      // autoConnect it also has Windows re-establish a lost link.
      maintained = pending.session.CanMaintainConnection();
      if (maintained) {
        pending.session.MaintainConnection(true);
      } else if (connection->auto_connect) {
        throw ConnectFailure{"Windows cannot maintain this GATT session", true};
      } else {
        UniversalBleLogger::LogWarning(
            "Windows cannot maintain this GATT session; the link may drop "
            "while no request or subscription uses it");
      }
      pending.status_token = pending.device.ConnectionStatusChanged(
          Guarded([this, weak](const BluetoothLEDevice &sender,
                               const IInspectable &) {
            ConnectionStatusChanged(weak, sender);
          }));
      pending.services_token = pending.device.GattServicesChanged(
          Guarded([this, weak](const BluetoothLEDevice &,
                               const IInspectable &) {
            if (const auto changed = weak.lock()) {
              // Released here, on the thread pool, once the lock is let go.
              CharacteristicMap forgotten;
              {
                // Together, so that whoever read services_changes before
                // this cannot find an object from before it in the cache or
                // in its subscriptions.
                std::lock_guard lock(connections_mutex_);
                ++changed->services_changes;
                forgotten = changed->characteristics.Clear();
              }
              RefreshSubscriptionsAsync(weak);
            }
          }));
      break;
    } catch (const PluginGone &) {
      // Only what this frame owns is left to close.
      CloseConnectionAsync(std::move(pending), nullptr, std::move(ownership));
      co_return;
    } catch (const ConnectionClosed &) {
      // Whoever removed the record reported it; close what this frame owns.
      CloseConnection(address, std::move(pending), std::move(ownership));
      co_return;
    } catch (const ConnectFailure &err) {
      failure = err;
    } catch (const hresult_error &err) {
      failure = ConnectFailure{"ConnectAsync hresult_error hr=" +
                               std::to_string(err.code()) +
                               " msg=" + to_string(err.message())};
    } catch (const std::exception &ex) {
      failure = ConnectFailure{std::string("ConnectAsync std::exception: ") +
                               ex.what()};
    } catch (...) {
      failure = ConnectFailure{"ConnectAsync unknown exception"};
    }
    // The lease is held: Unleased retakes it before an error is thrown.
    CloseConnection(address, std::exchange(pending, {}),
                    std::exchange(ownership, nullptr));
    if (!connection->auto_connect || failure->permanent) {
      FailConnection(connection, failure->message);
      co_return;
    }
    UniversalBleLogger::LogWarning(failure->message + "; auto-connect retries");
  }

  // Hand the objects to the record: from here on, whoever removes it closes
  // them.
  const auto device = pending.device;
  {
    std::lock_guard lock(connections_mutex_);
    if (!connection->closed.load()) {
      connection->objects = std::exchange(pending, {});
      connection->reservation = std::exchange(ownership, nullptr);
      connection->maintained = maintained;
    }
  }
  if (pending.device) {
    // Superseded while the objects were created.
    CloseConnection(address, std::exchange(pending, {}),
                    std::exchange(ownership, nullptr));
    co_return;
  }
  // A plain connection's first uncached service query opens the link. An
  // autoConnect link is reported by ConnectionStatusChanged once Windows has
  // it up; it may be up already, before the handler was registered.
  bool report = !connection->auto_connect;
  if (!report) {
    try {
      report =
          device.ConnectionStatus() == BluetoothConnectionStatus::Connected;
    } catch (...) {
      LogCurrentException("ConnectAsync: ConnectionStatus");
    }
  }
  if (report)
    ConfirmLinkAsync(connection, LinkCheck::kNewLink);
}

// Reports `connection` connected once an uncached service query shows its
// link is up. The query opens the link of a plain connect(), fills Windows'
// GATT cache for the lookups that follow, and catches a link Windows still
// reports as connected after the peripheral dropped it (HIL FIT-CONN-009).
// Right after a link comes up it can fail transiently, so it is retried.
//
// When it fails:
// - kNewLink, plain: the connection fails.
// - kNewLink, autoConnect: a link that went down again waits for Windows to
//   bring it back. A link still up is reported anyway, since no further
//   status change would come to try again; lookups fall back to an uncached
//   query.
// - kExistingLink (connect() on a connected record): the record is replaced
//   with a new attempt, unless disconnect() or shutdown ended it.
fire_and_forget UniversalBlePlugin::ConfirmLinkAsync(
    std::shared_ptr<Connection> connection, const LinkCheck check) {
  constexpr int kGattReadinessRetries = 2;
  const bool new_link = check == LinkCheck::kNewLink;
  ScopedLease plugin(callback_operations_);
  if (!plugin.Acquire())
    co_return;
  std::optional<std::string> failure;
  try {
    co_await Unleased(plugin, winrt::resume_background());
    BluetoothLEDevice device{nullptr};
    {
      std::lock_guard lock(connections_mutex_);
      if (new_link && (connection->closed.load() || connection->connected))
        co_return;
      device = connection->objects.device;
    }
    if (!device) {
      // An autoConnect status change can come before ConnectAsync hands the
      // device to the record, which then reports the link itself.
      if (new_link)
        co_return;
      failure = "The connection was closed";
    }
    for (int retry = 0; !failure.has_value(); ++retry) {
      // A query that throws is retried like one that reports a failure.
      std::optional<std::string> error;
      try {
        const auto services = co_await Unleased(
            plugin, BoundedAsync(device.GetGattServicesAsync(
                        BluetoothCacheMode::Uncached)));
        error = gatt_communication_status_to_error(services.Status());
      } catch (const PluginGone &) {
        throw;
      } catch (...) {
        error = CurrentExceptionAsFlutterError().message();
      }
      if (!error.has_value())
        break;
      if (retry >= kGattReadinessRetries) {
        if (new_link && connection->auto_connect) {
          UniversalBleLogger::LogWarning(
              "autoConnect: service query failed: " + error.value() +
              "; reporting the link if it is up");
          break;
        }
        failure = "Failed to get services: " + error.value();
        break;
      }
      UniversalBleLogger::LogInfo(
          "ConnectionLog: GATT services temporarily unavailable (" +
          error.value() + "); retrying " + std::to_string(retry + 1) + "/" +
          std::to_string(kGattReadinessRetries));
      co_await Unleased(plugin,
                        winrt::resume_after(
                            std::chrono::milliseconds(250 * (retry + 1))));
      if (connection->closed.load())
        failure = "The connection was closed";
    }
    if (!failure.has_value()) {
      std::lock_guard lock(connections_mutex_);
      if (connection->closed.load()) {
        failure = "The connection was closed";
      } else if (device.ConnectionStatus() !=
                 BluetoothConnectionStatus::Connected) {
        failure = "Device disconnected while connecting";
      } else if (new_link && connection->connected) {
        co_return;  // Another report got there first.
      } else {
        connection->connected = true;
        UniversalBleLogger::LogInfo("ConnectionLog: Connected");
        NotifyConnectionChanged(connection->address, true, std::nullopt,
                                connection->generation, false);
        if (std::exchange(connection->replaced_connected, false)) {
          // The connected record this one replaced is gone, and its
          // subscriptions with it (StartConnect). After the event that
          // completes connect(), so that call reports the new link.
          //
          // Known tradeoff: listeners see this first "connected" while
          // Dart still caches the old link's services, MTU and
          // subscriptions, until the disconnect right after clears them.
          // The three events are posted back to back, so a reply to a
          // request made after connect() lands after that reset and
          // caches the new link's state. Ordering the disconnect first
          // needs connect() to complete on a signal of its own rather than
          // on the first connection event, a Pigeon and Dart API change
          // left out of this branch.
          UniversalBleLogger::LogInfo(
              "ConnectionLog: the previous link was replaced");
          NotifyConnectionChanged(connection->address, false, std::nullopt,
                                  connection->generation, false);
          NotifyConnectionChanged(connection->address, true, std::nullopt,
                                  connection->generation, false);
        }
        co_return;
      }
    }
  } catch (const PluginGone &) {
    co_return;
  } catch (...) {
    failure = "ConfirmLinkAsync: " + CurrentExceptionAsFlutterError().message();
  }

  if (!new_link) {
    UniversalBleLogger::LogInfo("ConnectionLog: the existing link is gone (" +
                                failure.value() + "); connecting again");
    StartConnect(connection->address, connection->auto_connect, connection);
    co_return;
  }
  if (connection->closed.load())
    co_return;
  if (connection->auto_connect) {
    // Windows keeps trying; the next status change reports the link.
    UniversalBleLogger::LogWarning("autoConnect: " + failure.value() +
                                   "; waiting for Windows to reconnect");
    co_return;
  }
  FailConnection(connection, failure.value());
}

// A plain connection ends with its link: it is reported disconnected and
// closed. Its session maintains the connection too, so Windows may already be
// re-establishing the link; the close turns that off, and if the link is back
// when the close reads its status, sends its unsubscribe writes over it first.
// An autoConnect connection keeps its session, which has Windows re-establish
// the link; it is reported disconnected meanwhile and loses its subscriptions,
// as the peripheral does.
void UniversalBlePlugin::ConnectionStatusChanged(
    const std::weak_ptr<Connection> &weak_connection,
    const BluetoothLEDevice &sender) {
  try {
    const auto connection = weak_connection.lock();
    if (!connection)
      return;
    const auto status = sender.ConnectionStatus();
    std::map<CharacteristicKey, Subscription> dropped;
    CharacteristicMap forgotten;
    ConnectionObjects closing;
    AddressCleanupGate::Reservation reservation;
    {
      std::lock_guard lock(connections_mutex_);
      if (connection->closed.load())
        return;
      if (status == BluetoothConnectionStatus::Connected) {
        // A plain attempt reports its own connection.
        if (!connection->auto_connect || connection->connected)
          return;
      } else if (!connection->connected) {
        // An attempt still running reports its own failure.
        return;
      } else if (connection->auto_connect) {
        connection->connected = false;
        // Before the disconnect is posted, so no notification of the old
        // link is delivered after it.
        ++connection->link;
        connection->issue_order = IssueOrder();
        dropped.swap(connection->objects.subscriptions);
        // Looked up again once the link is back.
        forgotten = connection->characteristics.Clear();
        NotifyConnectionChanged(connection->address, false, std::nullopt,
                                connection->generation, false);
      } else {
        closing = TakeLocked(connection, reservation);
        NotifyConnectionChanged(connection->address, false, std::nullopt,
                                connection->generation, true);
      }
    }
    if (status == BluetoothConnectionStatus::Connected) {
      ConfirmLinkAsync(connection, LinkCheck::kNewLink);
      return;
    }
    RemoveValueChangedHandlers(dropped);
    CloseConnection(connection->address, std::move(closing),
                    std::move(reservation));
  } catch (...) {
    LogCurrentException("ConnectionStatusChanged");
  }
}

// WinRT Close can synchronously wait for COM teardown. Calling it on
// Flutter's STA can deadlock when a peripheral disconnect arrives during that
// wait, so the objects are closed on the thread pool, and the address stays
// reserved until that has finished so a reconnect waits for it.
void UniversalBlePlugin::CloseConnection(
    const uint64_t bluetooth_address, ConnectionObjects objects,
    AddressCleanupGate::Reservation reservation) {
  if (!objects.device && !objects.session) {
    return;
  }
  const auto cleanup = cleanup_operations_.TryAcquire();
  if (!cleanup.has_value()) {
    // Shutdown schedules every disposal before closing this tracker. If that
    // ordering is ever violated, dropping the references is all that is left.
    Attempt("CloseConnection", [] {
      UniversalBleLogger::LogError(
          "CloseConnection: cleanup tracker closed before disposal was "
          "scheduled");
    });
    return;
  }
  if (!reservation) {
    std::lock_guard lock(connections_mutex_);
    reservation = cleanup_gate_.Reserve(bluetooth_address);
  }
  CloseConnectionAsync(std::move(objects), cleanup.value(),
                       std::move(reservation));
}

// The coroutine frame owns the WinRT objects and leases. No plugin pointer is
// captured: shutdown may leave this worker running with the DLL pinned.
fire_and_forget UniversalBlePlugin::CloseConnectionAsync(
    ConnectionObjects objects, AsyncOperationTracker::Lease cleanup_lease,
    AddressCleanupGate::Reservation reservation) {
  try {
    co_await winrt::resume_background();
    auto &device = objects.device;
    if (device && objects.status_token.has_value()) {
      Attempt("CloseConnection remove connection status handler", [&] {
        device.ConnectionStatusChanged(objects.status_token.value());
      });
    }
    if (device && objects.services_token.has_value()) {
      Attempt("CloseConnection remove GATT services handler", [&] {
        device.GattServicesChanged(objects.services_token.value());
      });
    }
    // Tell the peripheral to stop notifying, as Microsoft's GATT client sample
    // does before closing. Only while the link is up: a write to a device that
    // is already gone would wait out the Windows GATT timeout for nothing.
    bool connected = false;
    Attempt("CloseConnection read connection status", [&] {
      connected = device && device.ConnectionStatus() ==
                                BluetoothConnectionStatus::Connected;
    });
    if (connected) {
      // The writes share one deadline. The address stays reserved until
      // disposal finishes.
      std::vector<std::pair<std::string,
                            IAsyncOperation<GattCommunicationStatus>>>
          writes;
      for (auto &[key, subscription] : objects.subscriptions) {
        if (!subscription.token.has_value())
          continue;
        Attempt("CloseConnection unsubscribe", [&] {
          writes.emplace_back(
              key.second,
              subscription.characteristic
                  .WriteClientCharacteristicConfigurationDescriptorAsync(
                      GattClientCharacteristicConfigurationDescriptorValue::
                          None));
        });
      }
      constexpr auto kUnsubscribeBudget = std::chrono::seconds(2);
      const auto deadline = std::chrono::steady_clock::now() + kUnsubscribeBudget;
      for (auto &write : writes) {
        Attempt("CloseConnection unsubscribe", [&] {
          const auto remaining = std::chrono::duration_cast<TimeSpan>(
              deadline - std::chrono::steady_clock::now());
          if (remaining <= TimeSpan::zero() ||
              write.second.wait_for(remaining) != AsyncStatus::Completed) {
            write.second.Cancel();
            UniversalBleLogger::LogWarning("CloseConnection: unsubscribe of " +
                                           write.first + " did not complete");
          } else if (const auto status = write.second.GetResults();
                     status != GattCommunicationStatus::Success) {
            UniversalBleLogger::LogWarning(
                "CloseConnection: unsubscribe of " + write.first +
                " failed with status " +
                std::to_string(static_cast<int>(status)));
          }
        });
      }
    }
    // Close the services the connection used, as Microsoft's guidance for
    // disconnecting asks. Closing one object closes its service for every
    // reference to it, so a request still in flight cannot keep the service
    // open, and deny the next connection's lookups, after this close is done.
    std::vector<GattDeviceService> services;
    const auto add_service = [&](const GattCharacteristic &characteristic) {
      if (characteristic) {
        Attempt("CloseConnection get GATT service",
                [&] { services.push_back(characteristic.Service()); });
      }
    };
    for (const auto &[key, subscription] : objects.subscriptions) {
      add_service(subscription.characteristic);
    }
    for (const auto &[key, characteristic] : objects.characteristics) {
      add_service(characteristic);
    }
    RemoveValueChangedHandlers(objects.subscriptions);
    for (auto &service : services) {
      Attempt("CloseConnection close GATT service", [&] { service.Close(); });
    }
    if (objects.session) {
      Attempt("CloseConnection close GATT session", [&] {
        objects.session.MaintainConnection(false);
        objects.session.Close();
      });
    }
    if (device) {
      Attempt("CloseConnection close Bluetooth device",
              [&] { device.Close(); });
    }
  } catch (...) {
    // Thread-pool submission failed. Do not close WinRT objects on the UI
    // apartment instead.
    Attempt("CloseConnectionAsync",
            [] { log_and_swallow_unknown("CloseConnectionAsync"); });
  }
  // Release every old object before allowing another connection.
  objects = {};
  reservation.reset();
}

void UniversalBlePlugin::RemoveValueChangedHandlers(
    std::map<CharacteristicKey, Subscription> &subscriptions) {
  for (auto &[key, subscription] : subscriptions) {
    if (subscription.token.has_value()) {
      Attempt("Remove ValueChanged handler", [&] {
        subscription.characteristic.ValueChanged(subscription.token.value());
      });
      subscription.token.reset();
    }
  }
  subscriptions.clear();
}

void UniversalBlePlugin::ResetState() {
  try {
    DisposeAdvertisementWatcher();
    {
      std::lock_guard lock(scan_mutex_);
      ResetScanStateLocked();
    }

    // Close every connection and attempt.
    std::vector<std::tuple<uint64_t, ConnectionObjects,
                           AddressCleanupGate::Reservation>>
        closing;
    {
      std::lock_guard lock(connections_mutex_);
      std::vector<std::shared_ptr<Connection>> connections;
      for (const auto &entry : connections_) {
        connections.push_back(entry.second);
      }
      for (const auto &connection : connections) {
        AddressCleanupGate::Reservation reservation;
        auto objects = TakeLocked(connection, reservation);
        closing.emplace_back(connection->address, std::move(objects),
                             std::move(reservation));
      }
    }
    for (auto &[address, objects, reservation] : closing) {
      CloseConnection(address, std::move(objects), std::move(reservation));
    }

    UniversalBleLogger::LogInfo("ResetState: completed clean slate");
  } catch (...) {
    LogCurrentException("ResetState");
  }
}

}  // namespace universal_ble
