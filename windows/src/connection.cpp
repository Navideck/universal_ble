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
    BluetoothLEDevice device{nullptr};
    {
      std::lock_guard<std::mutex> lock(connections_mutex_);
      const auto it = connections_.find(str_to_mac_address(device_id));
      if (it == connections_.end() || !it->second->connected) {
        return BleConnectionState::kDisconnected;
      }
      device = it->second->objects.device;
    }
    return device.ConnectionStatus() == BluetoothConnectionStatus::Connected
               ? BleConnectionState::kConnected
               : BleConnectionState::kDisconnected;
  } catch (...) {
    return CurrentExceptionAsFlutterError();
  }
}

std::optional<FlutterError> UniversalBlePlugin::Connect(
    const std::string &device_id, const bool *auto_connect,
    const ConnectionPlatformConfig *platform_config) {
  // Note: platformConfig carries platform-specific options
  StartConnect(str_to_mac_address(device_id),
               auto_connect != nullptr && *auto_connect);
  return std::nullopt;
}

// A connected record is checked before answering. A pending attempt with the same
// auto-connect setting absorbs the request; a different setting replaces it,
// so a timed-out auto-connect cannot impose its policy on a later plain
// connect().
//
// A connected record is confirmed before it is reported: right after the
// peripheral drops the link, Windows can still report the old link as
// connected for a moment (HIL FIT-CONN-009). `stale_connection` names a
// record that failed that confirmation, which is replaced although it still
// looks connected.
void UniversalBlePlugin::StartConnect(
    const uint64_t bluetooth_address, bool auto_connect,
    const std::shared_ptr<Connection> &stale_connection) {
  std::shared_ptr<Connection> connection;
  ConnectionObjects stale;
  AddressCleanupGate::Reservation stale_reservation;
  {
    std::unique_lock<std::mutex> lock(connections_mutex_);
    const auto it = connections_.find(bluetooth_address);
    if (stale_connection &&
        (it == connections_.end() || it->second != stale_connection)) {
      return;
    }
    if (it != connections_.end()) {
      const auto existing = it->second;
      if (stale_connection) {
        auto_connect = existing->requested_auto_connect.value_or(auto_connect);
      } else if (existing->requested_auto_connect.has_value()) {
        existing->requested_auto_connect = auto_connect;
        return;
      }
      if (existing->connected) {
        bool linked = false;
        try {
          linked = existing != stale_connection &&
                   existing->objects.device.ConnectionStatus() ==
                       BluetoothConnectionStatus::Connected;
        } catch (...) {
          LogCurrentException("Connect: inspect existing connection");
        }
        if (linked) {
          existing->requested_auto_connect = auto_connect;
          lock.unlock();
          ConfirmLinkAsync(existing, LinkCheck::kExistingLink);
          return;
        }
        NotifyConnectionChanged(bluetooth_address, false, std::nullopt,
                                existing->generation,
                                ConnectionEventKind::kPendingLinkLoss);
      } else if (!stale_connection && existing->auto_connect == auto_connect) {
        return;
      }
      stale = TakeLocked(existing, stale_reservation);
    }
    connection = std::make_shared<Connection>(
        bluetooth_address, ++next_connect_generation_, auto_connect);
    connections_.emplace(bluetooth_address, connection);
  }
  CloseConnection(bluetooth_address, std::move(stale),
                  std::move(stale_reservation));
  ConnectAsync(connection);
}

std::optional<FlutterError> UniversalBlePlugin::Disconnect(
    const std::string &device_id) {
  const auto address = str_to_mac_address(device_id);
  ConnectionObjects closing;
  AddressCleanupGate::Reservation reservation;
  {
    std::lock_guard<std::mutex> lock(connections_mutex_);
    const auto it = connections_.find(address);
    if (it != connections_.end()) {
      const auto connection = it->second;
      closing = TakeLocked(connection, reservation);
    }
    NotifyConnectionChanged(address, false, std::nullopt, 0);
  }
  CloseConnection(address, std::move(closing), std::move(reservation));
  return std::nullopt;
}

LiveConnection
UniversalBlePlugin::RequireConnected(const std::string &device_id) {
  std::lock_guard<std::mutex> lock(connections_mutex_);
  const auto it = connections_.find(str_to_mac_address(device_id));
  if (it == connections_.end()) {
    throw create_flutter_error(UniversalBleErrorCode::kDeviceNotFound,
                               "Unknown deviceId: " + device_id);
  }
  if (!it->second->connected) {
    throw create_flutter_error(UniversalBleErrorCode::kDeviceDisconnected,
                               "Device Disconnected");
  }
  return {it->second, it->second->objects.device,
          it->second->objects.session, it->second->link_generation.load()};
}

LiveConnection UniversalBlePlugin::RequireLive(const std::string &device_id) {
  auto live = RequireConnected(device_id);
  RequireLiveLink(live);
  return live;
}

void UniversalBlePlugin::RequireLiveLink(const LiveConnection &live) {
  bool linked = live.IsCurrent();
  if (linked) {
    try {
      linked = live.device.ConnectionStatus() ==
               BluetoothConnectionStatus::Connected;
    } catch (...) {
      LogCurrentException("RequireLive: ConnectionStatus");
    }
  }
  if (!linked || !live.IsCurrent()) {
    throw create_flutter_error(UniversalBleErrorCode::kDeviceDisconnected,
                               "Device Disconnected");
  }
}

void UniversalBlePlugin::NotifyConnectionChanged(
    const uint64_t bluetooth_address, const bool connected,
    std::optional<std::string> error,
    const uint64_t expected_generation, const ConnectionEventKind kind) {
  ui_thread_handler_.Post([this, bluetooth_address, connected,
                           error = std::move(error), expected_generation,
                           kind] {
    std::optional<bool> pending;
    {
      std::lock_guard<std::mutex> lock(connections_mutex_);
      pending = PendingConnectForEvent(
          kind, expected_generation, CurrentGenerationLocked(bluetooth_address));
    }
    if (!pending.has_value()) {
      UniversalBleLogger::LogDebug(
          "Ignoring a queued connection event for an earlier connection");
      return;
    }
    const std::string *error_ptr = error.has_value() ? &error.value() : nullptr;
    // WinRT reports no numeric code for connection failures.
    callback_channel_->OnConnectionChanged(
        mac_address_to_str(bluetooth_address), connected, error_ptr, nullptr,
        nullptr, *pending ? &*pending : nullptr, SuccessCallback,
        ErrorCallback);
  });
}

uint64_t UniversalBlePlugin::CurrentGenerationLocked(
    const uint64_t bluetooth_address) const {
  const auto it = connections_.find(bluetooth_address);
  return it == connections_.end() ? 0 : it->second->generation;
}

ConnectionObjects UniversalBlePlugin::TakeLocked(
    const std::shared_ptr<Connection> &connection,
    AddressCleanupGate::Reservation &reservation) {
  if (!connection->closed.exchange(true)) {
    connections_.erase(connection->address);
  }
  reservation = std::move(connection->reservation);
  return std::exchange(connection->objects, {});
}

void UniversalBlePlugin::FailConnection(
    const std::shared_ptr<Connection> &connection,
    const std::string &error) noexcept {
  Attempt("FailConnection", [&] {
    ConnectionObjects closing;
    AddressCleanupGate::Reservation reservation;
    {
      std::lock_guard<std::mutex> lock(connections_mutex_);
      if (connection->closed.load() || connection->connected) {
        UniversalBleLogger::LogDebug("Ignoring failure of an earlier attempt: " +
                                     error);
        return;
      }
      UniversalBleLogger::LogError(error);
      closing = TakeLocked(connection, reservation);
      NotifyConnectionChanged(connection->address, false, error, 0);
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
          std::lock_guard<std::mutex> lock(connections_mutex_);
          if (connection->closed.load())
            co_return;
          released = cleanup_gate_.Released(address);
          if (!released) {
            ownership = cleanup_gate_.Reserve(address);
            break;
          }
        }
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
      // The session keeps the link up while nothing else holds it: GATT
      // objects are looked up per operation and released. For autoConnect
      // it also has Windows re-establish a lost link.
      if (pending.session.CanMaintainConnection()) {
        if (connection->closed.load())
          throw ConnectionClosed{};
        pending.session.MaintainConnection(true);
      } else if (connection->auto_connect) {
        throw ConnectFailure{"Windows cannot maintain this GATT session", true};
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
              {
                std::lock_guard<std::mutex> lock(connections_mutex_);
                ++changed->services_changes;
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
  {
    std::lock_guard<std::mutex> lock(connections_mutex_);
    if (!connection->closed.load()) {
      connection->objects = std::exchange(pending, {});
      connection->reservation = std::exchange(ownership, nullptr);
    }
  }
  if (pending.device) {
    // Superseded while the objects were created.
    CloseConnection(address, std::exchange(pending, {}),
                    std::exchange(ownership, nullptr));
    co_return;
  }
  // Check for a link that came up before the WinRT objects were published.
  ConfirmLinkAsync(connection, LinkCheck::kNewLink);
}

// The uncached service query opens a plain link and confirms an existing one
// that Windows might still report as connected after a drop (FIT-CONN-009).
// Fresh links also validate characteristic discovery before reporting success.
//
// When it fails:
// - kNewLink, plain: the connection fails.
// - kNewLink, autoConnect: a link down again waits for Windows to bring it
//   back. When the link stays up but discovery fails, report that failure.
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
  LiveConnection live;
  try {
    co_await Unleased(plugin, winrt::resume_background());
    {
      std::lock_guard<std::mutex> lock(connections_mutex_);
      if (new_link &&
          (connection->closed.load() || connection->connected ||
           connection->requested_auto_connect.has_value()))
        co_return;
      live = {connection, connection->objects.device, connection->objects.session,
              connection->link_generation.load()};
    }
    const auto &device = live.device;
    if (!device) {
      // An autoConnect status change can come before ConnectAsync hands the
      // device to the record, which then reports the link itself.
      if (new_link)
        co_return;
      failure = "The connection was closed";
    }
    if (new_link && connection->auto_connect &&
        device.ConnectionStatus() != BluetoothConnectionStatus::Connected) {
      co_return;  // Let MaintainConnection establish the link.
    }
    for (int retry = 0; !failure.has_value(); ++retry) {
      std::optional<std::string> error;
      GattDeviceServicesResult services{nullptr};
      try {
        services = co_await Unleased(
            plugin, device.GetGattServicesAsync(BluetoothCacheMode::Uncached));
        error = gatt_communication_status_to_error(services.Status());
      } catch (const hresult_error &err) {
        error = to_string(err.message());
      }
      if (!error.has_value()) {
        if (new_link) {
          // Validate the same access as main did at connect time, then release
          // the objects. Discovery and operations still resolve them on demand.
          const auto validation = std::make_shared<ServiceDiscovery>();
          co_await Unleased(
              plugin, DiscoverServicesOnceAsync(
                          live, false, BluetoothCacheMode::Uncached,
                          validation, services));
          if (validation->error.has_value())
            failure = validation->error->message();
        }
        break;
      }
      if (!new_link) {
        std::lock_guard<std::mutex> lock(connections_mutex_);
        if (!connection->connected) {
          failure = "Device disconnected while connecting";
          break;
        }
      }
      if (retry >= kGattReadinessRetries) {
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
      std::lock_guard<std::mutex> lock(connections_mutex_);
      if (!live.IsCurrent()) {
        failure = "The connection was closed";
      } else if (new_link &&
                 (connection->connected ||
                  connection->requested_auto_connect.has_value())) {
        co_return;  // Another confirmation owns this report.
      } else if (!new_link && !connection->connected) {
        failure = "Device disconnected while connecting";
      } else if (device.ConnectionStatus() !=
                 BluetoothConnectionStatus::Connected) {
        if (new_link && connection->auto_connect)
          co_return;  // Windows will report the next link it establishes.
        failure = "Device disconnected while connecting";
      } else {
        connection->connected = true;
        if (!new_link)
          connection->requested_auto_connect.reset();
        UniversalBleLogger::LogInfo("ConnectionLog: Connected");
        NotifyConnectionChanged(connection->address, true, std::nullopt,
                                connection->generation);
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
  if (connection->auto_connect && live.IsCurrent() && live.device) {
    try {
      if (live.device.ConnectionStatus() ==
          BluetoothConnectionStatus::Disconnected)
        co_return;  // MaintainConnection will bring up the next link.
    } catch (const hresult_error &) {
      LogCurrentException("ConfirmLinkAsync: ConnectionStatus after failure");
    }
  }
  FailConnection(connection, failure.value());
}

// A plain connection ends with its link. An autoConnect connection keeps its
// session, which has Windows re-establish the link; it is reported
// disconnected meanwhile and loses its subscriptions, as the peripheral does.
void UniversalBlePlugin::ConnectionStatusChanged(
    const std::weak_ptr<Connection> &weak_connection,
    const BluetoothLEDevice &sender) {
  try {
    const auto connection = weak_connection.lock();
    if (!connection)
      return;
    const auto status = sender.ConnectionStatus();
    std::map<SubscriptionKey, Subscription> dropped;
    ConnectionObjects closing;
    AddressCleanupGate::Reservation reservation;
    {
      std::lock_guard<std::mutex> lock(connections_mutex_);
      if (connection->closed.load())
        return;
      if (status == BluetoothConnectionStatus::Connected) {
        // A plain attempt reports its own connection.
        if (!connection->auto_connect || connection->connected ||
            connection->requested_auto_connect.has_value())
          return;
      } else if (!connection->connected) {
        // An attempt still running reports its own failure.
        return;
      } else if (connection->auto_connect ||
                 connection->requested_auto_connect.has_value()) {
        ++connection->link_generation;
        connection->connected = false;
        dropped.swap(connection->objects.subscriptions);
        const bool connect_pending =
            connection->requested_auto_connect.has_value();
        NotifyConnectionChanged(connection->address, false, std::nullopt,
                                connection->generation,
                                connect_pending
                                    ? ConnectionEventKind::kPendingLinkLoss
                                    : ConnectionEventKind::kLinkLoss);
      } else {
        closing = TakeLocked(connection, reservation);
        NotifyConnectionChanged(connection->address, false, std::nullopt, 0,
                                ConnectionEventKind::kLinkLoss);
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
    std::lock_guard<std::mutex> lock(connections_mutex_);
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
    RemoveValueChangedHandlers(objects.subscriptions);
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
    std::map<SubscriptionKey, Subscription> &subscriptions) {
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
      std::lock_guard<std::mutex> lock(scan_mutex_);
      ResetScanStateLocked();
    }

    // Close every connection and attempt.
    std::vector<std::tuple<uint64_t, ConnectionObjects,
                           AddressCleanupGate::Reservation>>
        closing;
    {
      std::lock_guard<std::mutex> lock(connections_mutex_);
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
