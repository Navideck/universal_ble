#pragma once

#include <flutter/method_channel.h>
#include <flutter/plugin_registrar_windows.h>

#include <windows.h>
#include <winrt/Windows.Devices.Bluetooth.Advertisement.h>
#include <winrt/Windows.Devices.Bluetooth.GenericAttributeProfile.h>
#include <winrt/Windows.Devices.Bluetooth.h>
#include <winrt/Windows.Devices.Enumeration.h>
#include <winrt/Windows.Devices.Radios.h>
#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Storage.Streams.h>
#include <winrt/base.h>

#include "generated/universal_ble.g.h"
#include "address_cleanup_gate.h"
#include "async_operation_tracker.h"
#include "helper/universal_ble_base.h"
#include "helper/universal_enum.h"
#include "helper/utils.h"
#include "issue_order.h"
#include "peripheral_service_lifecycle.h"
#include "ui_thread_handler.h"
#include "scan_filter_matcher.h"
#include "scan_result_merge.h"
#include "unleased.h"
#include <atomic>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <utility>
#include <unordered_map>
#include <vector>

namespace universal_ble {
// The list fields of a device's packets of one kind, advertisement or scan
// response. A packet replaces the lists it carries and keeps the others.
struct AdvertisedLists {
  flutter::EncodableList services;
  flutter::EncodableMap service_data;
  flutter::EncodableList manufacturer_data;
};

// What one scan knows about one device.
struct ScanRecord {
  // What is reported: every packet merged so far (MergeScanPacket).
  UniversalBleScanResult result;
  // What the lists of `result` are built from, so each scan response
  // replaces the previous one instead of piling up behind it.
  AdvertisedLists advertisement;
  AdvertisedLists scan_response;
  // Heard in a connectable packet; a scan response does not say.
  bool heard_connectable = false;
  ScanResponseWait wait = ScanResponseWait::kNone;
  // Whether the name Windows keeps for the device was asked for this scan.
  bool name_lookup_started = false;
};

// A paired device, as the scan's paired-device watcher reports it.
struct KnownDevice {
  bool is_paired = false;
  std::string name;
};

// A notification or indication subscription.
struct Subscription {
  GattCharacteristic characteristic{nullptr};
  // The ValueChanged handler, once installed.
  std::optional<event_token> token;
  // Nonzero while a CCCD write for this characteristic runs; names it.
  uint64_t operation = 0;
  // A subscription refresh left this subscription to its CCCD write, which
  // refreshes the subscriptions again once it settles.
  bool refresh_deferred = false;
};

// Service and characteristic UUID, as the caller passed them.
using CharacteristicKey = std::pair<std::string, std::string>;
using CharacteristicMap = std::map<CharacteristicKey, GattCharacteristic>;

// The WinRT objects of one connection, closed together off the UI thread.
struct ConnectionObjects {
  BluetoothLEDevice device{nullptr};
  GattSession session{nullptr};
  std::optional<event_token> status_token;
  std::optional<event_token> services_token;
  std::map<CharacteristicKey, Subscription> subscriptions;
  // Their services are closed with the rest (CloseConnectionAsync).
  CharacteristicMap characteristics;
};

// The characteristics looked up for one connection's requests, so a request
// for a characteristic used before goes out without a lookup. Cleared when
// Windows reports a service change, pairing changes handle security state, the
// link drops or the connection closes, since an object from before may no
// longer be valid.
//
// It has its own lock, rather than the plugin's, so that a lookup can fill it
// without holding the plugin lease.
class CharacteristicCache {
public:
  [[nodiscard]] GattCharacteristic Find(const CharacteristicKey &key) {
    std::lock_guard lock(mutex_);
    const auto it = map_.find(key);
    return it == map_.end() ? nullptr : it->second;
  }
  // Names the cache's current contents; Insert compares it.
  [[nodiscard]] uint64_t Generation() {
    std::lock_guard lock(mutex_);
    return generation_;
  }
  // Keeps `characteristic` unless the cache was cleared since `generation`.
  // The first object kept for a key wins.
  void Insert(uint64_t generation, const CharacteristicKey &key,
              const GattCharacteristic &characteristic) {
    std::lock_guard lock(mutex_);
    if (generation == generation_)
      map_.try_emplace(key, characteristic);
  }
  // Empties the cache and hands back its objects for the caller to release
  // off the UI thread.
  [[nodiscard]] CharacteristicMap Clear() {
    std::lock_guard lock(mutex_);
    ++generation_;
    return std::exchange(map_, {});
  }

private:
  std::mutex mutex_;
  uint64_t generation_ = 0;
  CharacteristicMap map_;
};

// One connect() for an address, from the attempt until it is closed. The
// fields are guarded by the plugin's connections_mutex_, except the
// constants, the atomics and `characteristics`, which has its own lock.
struct Connection {
  Connection(uint64_t address, uint64_t generation, bool auto_connect)
      : address(address), generation(generation), auto_connect(auto_connect) {}

  const uint64_t address;
  const uint64_t generation;
  // Rewritten only while the record is connected, by a later connect()
  // (StartConnect). Readable without the lock.
  std::atomic<bool> auto_connect;
  // Windows maintains the session, so it can re-establish a lost link.
  bool maintained = false;
  // Reported connected. False while the attempt runs, and while the link of
  // an autoConnect connection is down and Windows re-establishes it
  // (GattSession.MaintainConnection).
  bool connected = false;
  // This attempt replaced a record that was reported connected, whose
  // subscriptions went with it (StartConnect). Once the attempt is reported
  // connected, a disconnect and a connect follow, so Dart learns of the loss
  // without the pending connect() failing.
  bool replaced_connected = false;
  // Counts the link drops of an autoConnect connection, as the plugin handles
  // them (ConnectionStatusChanged). A request admitted on one link checks it
  // right before it is sent and fails if it has changed, and a notification
  // made on one is not delivered once it has. A drop not yet handled at that
  // check, or a request already sent, is beyond it: Windows may send such a
  // request on the re-established link. Readable without the lock.
  std::atomic<uint64_t> link{0};
  // Set when the record leaves the plugin's map, which it is in exactly
  // while this is false. Readable without the lock.
  std::atomic<bool> closed{false};
  ConnectionObjects objects;
  // Holds the address from the attempt's first WinRT call until the objects
  // are closed, so a reconnect waits for the close.
  AddressCleanupGate::Reservation reservation;
  // Numbers the CCCD writes, for Subscription::operation.
  uint64_t next_operation = 0;
  // Reads, writes, descriptor accesses and CCCD writes go out in call order.
  // Each link has its own: a drop replaces it, so a request of the old link
  // still waiting on a lookup cannot hold up the requests of the next one.
  // Turns already taken keep the old order.
  IssueOrder issue_order;
  // Not guarded by connections_mutex_; see CharacteristicCache.
  CharacteristicCache characteristics;
  // Counts GattServicesChanged events and pairings, both of which leave
  // characteristic handles from before them stale. A CCCD write that
  // overlapped one refreshes the subscriptions once it is done, and a
  // subscription refresh that one overtook stops.
  uint64_t services_changes = 0;
};

// The result of one discovery pass. `stale` marks an error that a Service
// Changed indication may have caused by making a service object invalid;
// discovery is then tried again.
struct ServiceDiscovery {
  flutter::EncodableList services;
  std::optional<FlutterError> error;
  bool stale = false;
};

// A connected record with its device, session and link, read under the lock.
struct LiveConnection {
  std::shared_ptr<Connection> connection;
  BluetoothLEDevice device{nullptr};
  GattSession session{nullptr};
  uint64_t link = 0;
};

// A read or write of a characteristic, or of one of its descriptors
// (`descriptor` set), and how it is logged and reported.
struct GattRequest {
  std::string device_id;
  std::string service;
  std::string characteristic;
  std::string descriptor;
  // The log line, as every platform writes it: "<tag> -> <target><detail>".
  const char *tag = "";
  std::string detail;
  // Name the request in logs and errors: "ReadValue", "read".
  const char *context = "";
  const char *activity = "";
};

// A characteristic of a service the peripheral role publishes.
struct PeripheralGattCharacteristicObject {
  GattLocalCharacteristic obj = nullptr;
  // The subscribed clients last seen, to tell who subscribed or left.
  IVectorView<GattSubscribedClient> stored_clients;
  winrt::event_token subscribed_clients_changed_token;
  winrt::event_token read_requested_token;
  winrt::event_token write_requested_token;
};

// A service the peripheral role publishes.
struct PeripheralGattServiceProviderObject {
  GattServiceProvider obj = nullptr;
  winrt::event_token advertisement_status_changed_token;
  // By lower-case characteristic UUID.
  std::map<std::string, std::unique_ptr<PeripheralGattCharacteristicObject>>
      characteristics;
};

class UniversalBlePlugin : public flutter::Plugin,
                           public UniversalBlePlatformChannel,
                           public UniversalBlePeripheralChannel {
public:
  static void RegisterWithRegistrar(flutter::PluginRegistrarWindows *registrar);

  explicit UniversalBlePlugin(flutter::PluginRegistrarWindows *registrar);

  ~UniversalBlePlugin();

  // Disallow copy and assign.
  UniversalBlePlugin(const UniversalBlePlugin &) = delete;
  UniversalBlePlugin &operator=(const UniversalBlePlugin &) = delete;

private:
  static void SuccessCallback() {}
  static void ErrorCallback(const FlutterError &error) {
    // Ignore ChannelConnection Error, This might occur because of HotReload
    if (error.code() != "channel-error") {
      UniversalBleLogger::LogError("Callback channel error " + error.code() +
                                   ": " + error.message());
    }
  }
  static int64_t GetCurrentTimestampMillis() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
  }
  static int64_t GetCurrentTimestampMicros() {
    return std::chrono::duration_cast<std::chrono::microseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
  }

  flutter::PluginRegistrarWindows *registrar_;
  bool initialized_ = false;

  // Per plugin instance (one per FlutterEngine): the callback channels. Events
  // must go through this instance's messenger; a process-global channel would
  // be overwritten by the next engine's registration and reset on any engine's
  // teardown, dropping the surviving engine's callbacks.
  std::unique_ptr<UniversalBleCallbackChannel> callback_channel_;
  std::unique_ptr<UniversalBlePeripheralCallback> peripheral_callback_channel_;

  // PostCentralReport/PostPeripheralReport post callbacks that capture this
  // instance's channel; callbacks posted directly capture `this`. Both are safe
  // because the destructor shuts this handler down before it resets the
  // channels, and Shutdown drops still-queued callbacks instead of running
  // them.
  UniversalBleUiThreadHandler ui_thread_handler_;
  AsyncOperationTracker callback_operations_;
  AsyncOperationTracker cleanup_operations_;
  // Guarded by connections_mutex_.
  AddressCleanupGate cleanup_gate_;
  Radio bluetooth_radio_{nullptr};
  // Unset until the default adapter has reported it.
  std::optional<bool> peripheral_role_supported_;
  RadioState old_radio_state_ = RadioState::Unknown;
  // The current scan's watcher. Platform thread only: its callbacks compare
  // their sender with scan_watcher_, the copy under scan_mutex_.
  BluetoothLEAdvertisementWatcher bluetooth_le_watcher_{nullptr};

  // One record per address, and the records' fields: connections_mutex_.
  std::unordered_map<uint64_t, std::shared_ptr<Connection>> connections_{};
  uint64_t next_connect_generation_ = 0;
  // The generation of each address's latest connect(), kept after its record
  // is removed, so a queued event of an earlier connect() is told apart.
  std::unordered_map<uint64_t, uint64_t> latest_generations_{};
  std::mutex connections_mutex_;
  // State of the current scan, guarded by scan_mutex_. Each start or stop
  // begins a new generation; packets from a retired watcher, lookups made for
  // an earlier generation and reports queued before it are dropped.
  std::mutex scan_mutex_;
  uint64_t scan_generation_ = 0;
  BluetoothLEAdvertisementWatcher scan_watcher_{nullptr};
  ScanFilterValues scan_filter_{};
  // Paired LE devices by lower-case address, from the paired-device watcher.
  std::unordered_map<std::string, KnownDevice> known_devices_{};
  // DeviceInformation id to lower-case address, for Removed, which carries
  // only the id.
  std::unordered_map<std::string, std::string> paired_ids_{};
  // The watcher has listed the paired devices: from now on, a device not
  // among them is unpaired.
  bool pairing_state_known_ = false;
  std::unordered_map<std::string, ScanRecord> scan_records_{};

  // Watches the paired devices while a scan runs. Platform thread only.
  DeviceWatcher paired_watcher_{nullptr};
  event_token paired_added_token_;
  event_token paired_updated_token_;
  event_token paired_removed_token_;
  event_token paired_completed_token_;
  event_token bluetooth_le_watcher_received_token_;
  event_token bluetooth_le_watcher_stopped_token_;
  event_revoker<IRadio> radio_state_changed_revoker_;

  void InitializeAsync();
  // Post `report` to the UI thread with this instance's callback channel. Keeps
  // channel access in one place, and the callback never needs to capture
  // `this`. The caller must hold a `callback_operations_` lease: the channel
  // pointer is read here, on the caller's thread, and the destructor only
  // resets the channels once every lease has been released.
  void PostCentralReport(
      std::function<void(UniversalBleCallbackChannel *)> &&report);
  void PostPeripheralReport(
      std::function<void(UniversalBlePeripheralCallback *)> &&report);
  // An event handler that runs `handler` only while the plugin accepts
  // callbacks, holding the lease while it does.
  template <typename Handler> auto Guarded(Handler handler) {
    return [operations = callback_operations_,
            handler = std::move(handler)](auto &&...args) {
      const auto lease = operations.TryAcquire();
      if (lease.has_value()) {
        handler(std::forward<decltype(args)>(args)...);
      }
    };
  }

  void StartConnect(
      uint64_t bluetooth_address, bool auto_connect,
      const std::shared_ptr<Connection> &stale_connection = nullptr);
  fire_and_forget ConnectAsync(std::shared_ptr<Connection> connection);
  // What ConfirmLinkAsync confirms: a link that has just come up, or the
  // link of a connected record that connect() was called for again.
  enum class LinkCheck { kNewLink, kExistingLink };
  fire_and_forget ConfirmLinkAsync(std::shared_ptr<Connection> connection,
                                   LinkCheck check);
  // Requires connections_mutex_. The generation of the address's latest
  // connect(), whether or not its record is still there; 0 before the first.
  [[nodiscard]] uint64_t LatestGenerationLocked(
      uint64_t bluetooth_address) const;
  // Requires connections_mutex_. Removes the record and hands back what has
  // to be closed. Takes its own reference: the caller's may be the one in
  // connections_ that this erases.
  [[nodiscard]] ConnectionObjects
  TakeLocked(std::shared_ptr<Connection> connection,
             AddressCleanupGate::Reservation &reservation);
  // Removes `connection`, if it is still current, closes it and reports the
  // failure.
  void FailConnection(const std::shared_ptr<Connection> &connection,
                      const std::string &error) noexcept;
  // Posts a connection event of the connect() of `generation`. An event that
  // ended that connect() (`removed`: its record is gone) is delivered only
  // if no later connect() for the address started meanwhile; any other only
  // while that connect()'s record is still the address's.
  void NotifyConnectionChanged(uint64_t bluetooth_address, bool connected,
                               std::optional<std::string> error,
                               uint64_t generation, bool removed);
  void ConnectionStatusChanged(const std::weak_ptr<Connection> &connection,
                               const BluetoothLEDevice &sender);
  fire_and_forget RefreshSubscriptionsAsync(
      std::weak_ptr<Connection> connection);
  // Clears the active connection's characteristic cache and refreshes its
  // subscriptions after pairing changes handle security state. Call on the
  // thread pool: the cleared characteristic objects are released there.
  void InvalidateGattHandles(uint64_t bluetooth_address);
  void CloseConnection(uint64_t bluetooth_address, ConnectionObjects objects,
                       AddressCleanupGate::Reservation reservation);
  static fire_and_forget CloseConnectionAsync(
      ConnectionObjects objects, AsyncOperationTracker::Lease cleanup_lease,
      AddressCleanupGate::Reservation reservation);
  static void RemoveValueChangedHandlers(
      std::map<CharacteristicKey, Subscription> &subscriptions);
  void ResetState();
  // The connected record for `device_id`. Throws kDeviceNotFound when there
  // is none, and kDeviceDisconnected while the record is not connected: an
  // autoConnect link that is down, or an attempt still running.
  [[nodiscard]] LiveConnection RequireConnected(const std::string &device_id);
  // RequireConnected, and also throws kDeviceDisconnected when the link is
  // down. The record stays until WinRT reports the drop, so a request
  // submitted in between would otherwise be issued and fail with an
  // unrelated GATT status. A status read that throws counts as connected:
  // the operation itself reports the real error.
  [[nodiscard]] LiveConnection RequireLive(const std::string &device_id);
  // A place in the request order of the link `live` was admitted on. Take it
  // on the platform thread, where requests arrive in call order. Throws when
  // that link is gone, so a request admitted on it cannot hold up the next
  // link's order.
  [[nodiscard]] IssueOrder::Turn TakeIssueTurn(const LiveConnection &live);
  // A handler for a subscription made on `link` (Connection::link); it
  // reports nothing once that link has dropped.
  [[nodiscard]] event_token RegisterValueChangedHandler(
      const std::shared_ptr<Connection> &connection, uint64_t link,
      const std::string &service_id, const std::string &characteristic_id,
      const GattCharacteristic &characteristic);
  void GattCharacteristicValueChanged(
      const std::weak_ptr<Connection> &connection, uint64_t link,
      const std::string &device_id, const std::string &service_id,
      const std::string &characteristic_id,
      const GattValueChangedEventArgs &args);

  // Defined in gatt_client.cpp, its only user.
  template <typename Target, typename Check, typename Send, typename Result>
  fire_and_forget GattRequestAsync(GattRequest request, Check check, Send send,
                                   std::function<void(Result)> result);
  fire_and_forget SetNotifiableAsync(
      std::string device_id, std::string service, std::string characteristic,
      BleInputProperty ble_input_property,
      std::function<void(std::optional<FlutterError> reply)> result);
  fire_and_forget DiscoverServicesAsync(
      std::string device_id, bool with_descriptors,
      std::function<void(ErrorOr<flutter::EncodableList> reply)> result);
  static IAsyncAction DiscoverServicesOnceAsync(
      BluetoothLEDevice device, bool with_descriptors,
      std::shared_ptr<ServiceDiscovery> out);
  fire_and_forget PairAsync(std::string device_id, bool custom_ceremony,
                            std::function<void(ErrorOr<bool> reply)> result);
  fire_and_forget GetSystemDevicesAsync(
      std::vector<std::string> with_services,
      std::function<void(ErrorOr<flutter::EncodableList> reply)> result);
  fire_and_forget UnPairAsync(
      std::string device_id,
      std::function<void(std::optional<FlutterError> reply)> result);
  fire_and_forget IsPairedAsync(
      std::string device_id,
      std::function<void(ErrorOr<bool> reply)> result);

  static void PairingRequestedHandler(
      const DevicePairingRequestedEventArgs &event_args);

  void RadioStateChanged(const Radio &sender, const IInspectable &);
  fire_and_forget SetRadioStateAsync(
      RadioState state, std::function<void(ErrorOr<bool> reply)> result);
  void StartPairedDeviceWatcher(uint64_t scan_generation);
  void StopPairedDeviceWatcher() noexcept;
  void PairedDeviceAdded(uint64_t scan_generation,
                         const DeviceInformation &device);
  void PairedDeviceRemoved(uint64_t scan_generation, const std::string &id);
  void PairedDevicesEnumerated(uint64_t scan_generation);
  void UpdateScanRecordLocked(const std::string &device_id);
  uint64_t ResetScanStateLocked();
  bool ApplyKnownDeviceLocked(UniversalBleScanResult &scan_result) const;
  void DisposeAdvertisementWatcher() noexcept;
  fire_and_forget LoadPeripheralSupportAsync();
  void PushScanResultLocked(UniversalBleScanResult scan_result,
                            std::optional<bool> is_connectable,
                            bool is_scan_response, bool expects_scan_response);
  void ReportScanResultLocked(UniversalBleScanResult scan_result);
  static void MergeScanPacket(ScanRecord &record,
                              const UniversalBleScanResult &packet,
                              bool is_scan_response);
  fire_and_forget LookUpDeviceNameAsync(std::string device_id,
                                        uint64_t scan_generation);
  fire_and_forget ReportHeldScanResultAsync(std::string device_id,
                                            uint64_t scan_generation);
  void BluetoothLeWatcherReceived(
      const BluetoothLEAdvertisementWatcher &sender,
      const BluetoothLEAdvertisementReceivedEventArgs &args);
  // Peripheral state, guarded by peripheral_mutex_.
  // Services by lower-case UUID. Pointers into it must not outlive the lock.
  std::map<std::string, std::unique_ptr<PeripheralGattServiceProviderObject>>
      peripheral_service_provider_map_{};
  // Lower-case service UUIDs from the last successful StartAdvertising call.
  // Empty means all registered services were selected.
  std::vector<std::string> peripheral_advertising_targets_lc_{};
  // Advertises manufacturer data without a service (StartAdvertising).
  BluetoothLEAdvertisementPublisher advertisement_publisher_{nullptr};
  event_token advertisement_publisher_status_token_{};
  // Cancels in-flight service adds when removeService or clearServices runs,
  // so a service that was still being built cannot publish after its removal.
  PeripheralServiceLifecycle peripheral_service_lifecycle_;
  std::mutex peripheral_mutex_;

  // Peripheral helpers
  void DisposeAdvertisementPublisher();  // Requires peripheral_mutex_.
  fire_and_forget PeripheralAddServiceAsync(
      PeripheralService service, PeripheralServiceLifecycle::AddToken token);
  fire_and_forget PeripheralReadRequestedAsync(
      GattLocalCharacteristic local_char,
      GattReadRequestedEventArgs args);
  fire_and_forget PeripheralWriteRequestedAsync(
      GattLocalCharacteristic local_char,
      GattWriteRequestedEventArgs args);
  fire_and_forget PeripheralSubscribedClientsChanged(
      GattLocalCharacteristic local_char, IInspectable args);
  void PeripheralAdvertisementStatusChanged(
      const GattServiceProvider &sender,
      const GattServiceProviderAdvertisementStatusChangedEventArgs &args);
  void DisposePeripheralServiceProvider(
      PeripheralGattServiceProviderObject *service_provider_object);
  PeripheralGattCharacteristicObject *FindPeripheralGattCharacteristicObject(
      const std::string &characteristic_id, bool *ambiguous_match = nullptr);
  bool ArePeripheralAdvertisingTargetsStarted() const;
  static uint8_t ToGattProtocolError(int64_t status_code);
  static GattCharacteristicProperties ToPeripheralGattCharacteristicProperties(
      CharacteristicProperty property);
  static std::string ParsePeripheralBluetoothClientId(hstring client_id);
  static std::string ParsePeripheralBluetoothError(BluetoothError error);
  static void LogPeripheralNotificationResult(
      const std::string &characteristic_id, uint32_t value_size,
      const IAsyncOperation<IVectorView<GattClientNotificationResult>> &sender,
      AsyncStatus status) noexcept;

  // UniversalBlePlatformChannel implementation.
  void GetBluetoothAvailabilityState(
      std::function<void(ErrorOr<AvailabilityState> reply)> result) override;
  void EnableBluetooth(
      std::function<void(ErrorOr<bool> reply)> result) override;
  void DisableBluetooth(
      std::function<void(ErrorOr<bool> reply)> result) override;
  ErrorOr<BleConnectionState> GetConnectionState(
      const std::string &device_id) override;
  std::optional<FlutterError> SetLogLevel(
      const BleLogLevel &log_level) override;
  std::optional<FlutterError> StartScan(
      const UniversalScanFilter *filter,
      const UniversalScanConfig *config) override;
  std::optional<FlutterError> StopScan() override;
  ErrorOr<bool> IsScanning() override;
  void RequestDevice(
      const AppleAccessorySetupOptions &options,
      std::function<void(ErrorOr<UniversalDevicePickerResult> reply)> result)
      override;
  std::optional<FlutterError> Connect(
      const std::string &device_id, const bool *auto_connect,
      const ConnectionPlatformConfig *platform_config) override;
  std::optional<FlutterError> Disconnect(const std::string &device_id) override;
  ErrorOr<bool> HasPermissions(bool with_android_fine_location) override;
  void RequestPermissions(
      bool with_android_fine_location,
      std::function<void(std::optional<FlutterError> reply)> result) override;
  void DiscoverServices(
      const std::string &device_id, bool with_descriptors,
      const DiscoverServicesPlatformConfig *platform_config,
      std::function<void(ErrorOr<flutter::EncodableList> reply)> result)
      override;
  void SetNotifiable(
      const std::string &device_id, const std::string &service,
      const std::string &characteristic,
      const BleInputProperty &ble_input_property,
      std::function<void(std::optional<FlutterError> reply)> result) override;
  void ReadValue(
      const std::string &device_id, const std::string &service,
      const std::string &characteristic,
      std::function<void(ErrorOr<std::vector<uint8_t>> reply)> result) override;
  void ReadDescriptorValue(
      const std::string &device_id, const std::string &service,
      const std::string &characteristic, const std::string &descriptor,
      std::function<void(ErrorOr<std::vector<uint8_t>> reply)> result) override;
  void WriteValue(
      const std::string &device_id, const std::string &service,
      const std::string &characteristic, const std::vector<uint8_t> &value,
      const BleOutputProperty &ble_output_property,
      std::function<void(std::optional<FlutterError> reply)> result) override;
  void WriteDescriptorValue(
      const std::string &device_id, const std::string &service,
      const std::string &characteristic, const std::string &descriptor,
      const std::vector<uint8_t> &value,
      std::function<void(std::optional<FlutterError> reply)> result) override;
  void RequestMtu(const std::string &device_id, int64_t expected_mtu,
                  std::function<void(ErrorOr<int64_t> reply)> result) override;
  void RequestConnectionPriority(
      const std::string &device_id, const BleConnectionPriority &priority,
      std::function<void(std::optional<FlutterError> reply)> result) override;
  void ReadRssi(const std::string &device_id,
                std::function<void(ErrorOr<int64_t> reply)> result) override;
  void IsPaired(const std::string &device_id,
                std::function<void(ErrorOr<bool> reply)> result) override;
  void Pair(const std::string &device_id,
            std::function<void(ErrorOr<bool> reply)> result) override;
  void UnPair(
      const std::string &device_id,
      std::function<void(std::optional<FlutterError> reply)> result) override;
  void GetSystemDevices(
      const flutter::EncodableList &with_services,
      std::function<void(ErrorOr<flutter::EncodableList> reply)> result)
      override;

  // UniversalBlePeripheralChannel implementation.
  ErrorOr<PeripheralAdvertisingState> GetAdvertisingState() override;
  ErrorOr<PeripheralReadinessState> GetReadinessState() override;
  std::optional<FlutterError> StopAdvertising() override;
  std::optional<FlutterError> AddService(
      const PeripheralService &service) override;
  std::optional<FlutterError> RemoveService(
      const std::string &service_id) override;
  std::optional<FlutterError> ClearServices() override;
  ErrorOr<flutter::EncodableList> GetServices() override;
  std::optional<FlutterError> StartAdvertising(
      const flutter::EncodableList &services, const std::string *local_name,
      const int64_t *timeout,
      const UniversalManufacturerData *manufacturer_data,
      const PeripheralPlatformConfig *platform_config) override;
  void UpdateCharacteristic(
      const std::string &characteristic_id, const std::string *characteristic_instance_id,
      const std::vector<uint8_t> &value, const std::string *device_id,
      std::function<void(std::optional<FlutterError> reply)> result) override;
  ErrorOr<flutter::EncodableList> GetSubscribedClients(
      const std::string &characteristic_id, const std::string *characteristic_instance_id) override;
  std::optional<FlutterError> ClearPendingNotifications(const std::string *device_id) override;
  ErrorOr<std::optional<int64_t>> GetMaximumNotifyLength(
      const std::string &device_id) override;
  std::optional<FlutterError> SetAutoConnect(bool auto_connect) override;
};

}  // namespace universal_ble
