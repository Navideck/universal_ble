import 'dart:async';

import 'package:flutter/foundation.dart';
import 'package:universal_ble/src/universal_ble_pigeon/universal_ble_peripheral_pigeon.dart';
import 'package:universal_ble/src/utils/ble_central_tracker.dart';
import 'package:universal_ble/src/utils/ble_command_queue.dart';
import 'package:universal_ble/src/utils/universal_logger.dart';
import 'package:universal_ble/universal_ble.dart';

class UniversalBlePeripheral {
  static UniversalBlePeripheralPlatform? _instance;
  static UniversalBlePeripheralPlatform get _platform {
    _instance ??= _defaultPlatform();
    _ensureTrackerBound();
    return _instance!;
  }

  static final BleCommandQueue _bleCommandQueue = BleCommandQueue(
    isAddressSupplier: () => _platform.hasAddressDeviceIds,
  );
  static final BleCentralTracker _centralTracker = BleCentralTracker();
  static final Map<String, Future<void>> _serviceAddTails = {};
  static bool _trackerBound = false;

  static void _ensureTrackerBound() {
    if (_trackerBound) return;
    final platform = _instance ??= _defaultPlatform();
    _trackerBound = true;
    try {
      _centralTracker.bindStreams(
        characteristicSubscriptionStream:
            platform.characteristicSubscriptionStream,
        connectionStateStream: platform.connectionStateStream,
      );
    } catch (_) {
      _trackerBound = false;
      // Platform implementation may not support or mock these streams.
    }
  }

  static void setInstance(UniversalBlePeripheralPlatform instance) {
    _instance?.dispose();
    _instance = instance;
    _trackerBound = false;
    _serviceAddTails.clear();
    _centralTracker.reset();
    _ensureTrackerBound();
  }

  /// Set global timeout for all peripheral commands.
  /// Default timeout is 10 seconds.
  /// Set to null to disable.
  static set timeout(Duration? duration) {
    _bleCommandQueue.timeout = duration;
  }

  /// Set how peripheral commands will be executed. By default, [QueueType.auto] is used,
  /// which automatically picks the best strategy for the current platform: Android, Web
  /// and Linux use a per-device queue (their BLE stacks reject or misbehave on overlapping
  /// operations), while all other platforms run commands in parallel (they pipeline natively).
  ///
  /// [QueueType.global] will execute commands in a single queue.
  /// [QueueType.perDevice] will execute commands of each device in separate queues.
  /// [QueueType.none] will execute all commands in parallel.
  static set queueType(QueueType queueType) {
    _bleCommandQueue.queueType = queueType;
    UniversalLogger.logInfo('Peripheral Queue ${queueType.name}');
  }

  /// Clear all pending queued peripheral commands.
  /// If [id] is provided, clears the queue for that specific device or queueId.
  static void clearQueue([String? id]) {
    _bleCommandQueue.clearQueue(id);
  }

  /// Callback when the remaining items in a peripheral command queue changes.
  static set onQueueUpdate(OnQueueUpdate? onQueueUpdate) {
    _bleCommandQueue.onQueueUpdate = onQueueUpdate;
  }

  /// Advertising state update stream.
  static Stream<BlePeripheralAdvertisingStateChanged>
      get advertisingStateStream => _platform.advertisingStateStream;

  /// Characteristic subscription update stream.
  static Stream<BlePeripheralCharacteristicSubscriptionChanged>
      get characteristicSubscriptionStream =>
          _platform.characteristicSubscriptionStream;

  /// Connection state update stream.
  static Stream<BlePeripheralConnectionStateChanged>
      get connectionStateStream => _platform.connectionStateStream;

  /// Service addition update stream.
  static Stream<BlePeripheralServiceAdded> get serviceAddedStream =>
      _platform.serviceAddedStream;

  /// MTU update stream.
  static Stream<BlePeripheralMtuChanged> get mtuChangedStream =>
      _platform.mtuChangedStream;

  /// Stream of currently subscribed BLE central devices.
  ///
  /// Emits the current list of subscribed centrals upon listening and
  /// whenever a central subscribes to/unsubscribes from characteristics
  /// or disconnects.
  static Stream<List<BleCentral>> get subscribedCentralsStream {
    _ensureTrackerBound();
    return _centralTracker.stream;
  }

  /// Returns the current list of central devices subscribed to at least
  /// one characteristic.
  static List<BleCentral> get subscribedCentrals {
    _ensureTrackerBound();
    return _centralTracker.subscribedCentrals;
  }

  static void setReadRequestHandlers(OnPeripheralReadRequest? handlers) =>
      _platform.setReadRequestHandler(handlers);

  /// Sets the handler for individual characteristic writes.
  ///
  /// On Apple platforms, multi-request write batches are rejected with
  /// `requestNotSupported` before any handler is invoked. This API cannot
  /// validate or roll back the entire batch atomically.
  static void setWriteRequestHandlers(OnPeripheralWriteRequest? handlers) =>
      _platform.setWriteRequestHandler(handlers);

  static void setDescriptorReadRequestHandlers(
    OnPeripheralDescriptorReadRequest? handlers,
  ) =>
      _platform.setDescriptorReadRequestHandler(handlers);

  static void setDescriptorWriteRequestHandlers(
    OnPeripheralDescriptorWriteRequest? handlers,
  ) =>
      _platform.setDescriptorWriteRequestHandler(handlers);

  /// Instance-aware read handler; used when several characteristics share a
  /// UUID (HID Report characteristics).
  static void setReadRequestHandlersWithInstance(
    OnPeripheralReadRequestWithInstance? handlers,
  ) =>
      _platform.setReadRequestHandlerWithInstance(handlers);

  /// Instance-aware variant of [setWriteRequestHandlers], with the same
  /// restriction on multi-request write batches on Apple platforms.
  static void setWriteRequestHandlersWithInstance(
    OnPeripheralWriteRequestWithInstance? handlers,
  ) =>
      _platform.setWriteRequestHandlerWithInstance(handlers);

  static void setDescriptorReadRequestHandlersWithInstance(
    OnPeripheralDescriptorReadRequestWithInstance? handlers,
  ) =>
      _platform.setDescriptorReadRequestHandlerWithInstance(handlers);

  static void setDescriptorWriteRequestHandlersWithInstance(
    OnPeripheralDescriptorWriteRequestWithInstance? handlers,
  ) =>
      _platform.setDescriptorWriteRequestHandlerWithInstance(handlers);

  static Future<PeripheralReadinessState> getAvailabilityState() =>
      _platform.getAvailabilityState();

  static Future<PeripheralAdvertisingState> getAdvertisingState() =>
      _platform.getAdvertisingState();

  static Future<BlePeripheralCapabilities> getCapabilities() =>
      _platform.getCapabilities();

  static Future<void> addService(
    BlePeripheralService service, {
    Duration? timeout,
  }) {
    final serviceId = BleUuidParser.string(service.uuid);
    final previous = _serviceAddTails[serviceId] ?? Future<void>.value();
    final completion = Completer<void>();
    final tail = completion.future;
    _serviceAddTails[serviceId] = tail;

    Future<void> run() async {
      try {
        // Wait for the previous add of this UUID to settle before listening
        // for the next OnServiceAdded event. Otherwise a cancellation error
        // from the previous native add can be delivered to this add's listener.
        await previous;
        await _bleCommandQueue.queueCommand(
          () async {
            await _platform.addService(
              service.toPeripheralService(),
              timeout: timeout,
            );
            _centralTracker.registerService(
              service.uuid,
              service.characteristics.map((c) => c.uuid),
            );
          },
          timeout: timeout,
        );
      } finally {
        completion.complete();
        if (identical(_serviceAddTails[serviceId], tail)) {
          _serviceAddTails.remove(serviceId);
        }
      }
    }

    return run();
  }

  static Future<void> removeService(String serviceId) =>
      _bleCommandQueue.queueCommand(
        () async {
          final normalizedServiceId = BleUuidParser.string(serviceId);
          await _platform.removeService(normalizedServiceId);
          _centralTracker.removeService(normalizedServiceId);
        },
      );

  static Future<void> clearServices() => _bleCommandQueue.queueCommand(
        () async {
          await _platform.clearServices();
          _centralTracker.clear();
        },
      );

  static Future<List<String>> getServices() => _bleCommandQueue.queueCommand(
        () => _platform.getServices(),
      );

  static Future<void> startAdvertising({
    required List<String> services,
    String? localName,
    Duration? timeout,
    ManufacturerData? manufacturerData,
    PeripheralPlatformConfig? platformConfig,
  }) =>
      _bleCommandQueue.queueCommand(
        () => _platform.startAdvertising(
          services: services.map(BleUuidParser.string).toList(),
          localName: localName,
          timeout: timeout,
          manufacturerData: manufacturerData,
          platformConfig: platformConfig,
        ),
        timeout: timeout,
      );

  static Future<void> stopAdvertising() => _bleCommandQueue.queueCommand(
        () => _platform.stopAdvertising(),
      );

  /// Sends [value] to the clients subscribed to [characteristicId].
  ///
  /// Pass [deviceId] to target one client on platforms that support it (see
  /// `getCapabilities().supportsTargetedCharacteristicUpdate`); omit it to
  /// notify every subscribed client.
  ///
  /// The returned future completes once the platform has accepted or sent the
  /// notification, which provides backpressure for bulk transfers: awaiting it
  /// between chunks paces them instead of filling a native queue.
  ///
  /// - Apple completes when `CBPeripheralManager.updateValue` accepts the value
  ///   (immediately or after `peripheralManagerIsReady(toUpdateSubscribers:)`).
  /// - Android completes when `onNotificationSent` reports the packet, failing on
  ///   a non-success GATT status.
  /// - Windows completes when `NotifyValueAsync` completes, failing when it does
  ///   not.
  ///
  /// It completes once every targeted client has settled; when several fail, the
  /// first error is reported. `clearPendingNotifications`, removing a service, a
  /// central unsubscribing and a Bluetooth reset fail updates that could never
  /// be sent.
  ///
  /// The future is bounded by the peripheral command timeout — 10 seconds by
  /// default, configurable with `UniversalBlePeripheral.timeout` and disabled
  /// with `null` — and fails with a `TimeoutException` when the platform never
  /// settles the update. The bound starts when the command reaches the front of
  /// its queue, so time spent waiting behind earlier commands in
  /// [QueueType.global] or [QueueType.perDevice] is not counted. A timeout only
  /// stops the caller waiting: a packet the OS already accepted cannot be
  /// recalled, and work still queued natively may yet be delivered. Recovery is
  /// caller-driven: await the failure, then use [clearPendingNotifications] to
  /// drop what is still waiting — the Dart queue, plus the platform's pending
  /// queue on Android and Apple. Nothing already handed to the OS is withdrawn:
  /// Android keeps the in-flight marker until `onNotificationSent` arrives, so
  /// later updates for that client wait behind it, and Windows has no
  /// plugin-owned queue. A link that is truly wedged is settled when the central
  /// disconnects or the adapter resets (Bluetooth off/on), which fails every
  /// pending update.
  ///
  /// No native timeout is added on top: Android's `onNotificationSent` carries
  /// no packet identity, so a watchdog that cleared the in-flight marker and
  /// re-sent could not tell a lost callback from a slow link, and Apple's
  /// `peripheralManagerIsReady(toUpdateSubscribers:)` is already the documented
  /// readiness signal. The Dart-side timeout is the caller-facing guarantee.
  static Future<void> updateCharacteristicValue({
    required String characteristicId,
    String? instanceId,
    required Uint8List value,
    String? deviceId,
    String? queueId,
  }) =>
      _bleCommandQueue.queueCommand(
        () => _platform.updateCharacteristicValue(
          characteristicId: BleUuidParser.string(characteristicId),
          instanceId: instanceId,
          value: value,
          deviceId: deviceId,
        ),
        deviceId: deviceId,
        queueId: queueId,
      );

  /// Returns client device ids currently subscribed to the characteristic
  /// identified by [characteristicId] (and [instanceId], when the service
  /// exposes several characteristics with the same UUID). Used to restore
  /// in-app state after restart.
  static Future<List<String>> getSubscribedClients(
    String characteristicId, {
    String? instanceId,
  }) =>
      _platform.getSubscribedClients(
        BleUuidParser.string(characteristicId),
        instanceId: instanceId,
      );

  /// Enables Apple peripheral restoration with a stable identifier per engine.
  /// Set `UniversalBlePeripheralRestorationIdentifier` to the same value in the
  /// host Info.plist to recreate the manager early during an OS relaunch.
  /// Call after installing handlers/listeners. No-op on other platforms.
  static Future<void> configureRestoration(String restorationIdentifier) =>
      _platform.configureRestoration(restorationIdentifier);

  /// Discards unsent native notifications and queued Dart updates for a client.
  /// Already submitted packets cannot be recalled.
  static Future<void> clearPendingNotifications([String? deviceId]) {
    clearQueue(deviceId);
    return _platform.clearPendingNotifications(deviceId);
  }

  static Future<int?> getMaximumNotifyLength(String deviceId) =>
      _platform.getMaximumNotifyLength(deviceId);

  /// Sets whether GATT server autoConnect should be enabled when a central connects.
  ///
  /// On Android, when `true` (the default), calls
  /// `BluetoothGattServer.connect(device, true)` for incoming peripheral
  /// connections — excluding outgoing central connections owned by this plugin
  /// instance (the `FlutterEngine` that made the connection) — so the OS can
  /// automatically reconnect them. When `false`, `BluetoothGattServer.connect`
  /// is not called, avoiding server-side ACL link holds and background
  /// reconnection requests (also recommended in multi-engine apps where another
  /// `FlutterEngine` opens outgoing GATT client connections).
  ///
  /// **Scope:** This setting only affects future connections; changing it does
  /// not cancel or alter background reconnection requests already registered
  /// with the Android Bluetooth stack for previously connected peers. Call this
  /// before clients connect if auto-reconnection should be disabled.
  ///
  /// No-op on other platforms.
  static Future<void> setAutoConnect(bool autoConnect) =>
      _platform.setAutoConnect(autoConnect);

  /// Sets the connection latency CoreBluetooth negotiates for a central
  /// (`CBPeripheralManager.setDesiredConnectionLatency(_:for:)`).
  ///
  /// Use [PeripheralConnectionLatency.low] before a bulk transfer: Apple
  /// otherwise negotiates a higher latency, which caps notification throughput.
  /// Supported on iOS and macOS; no-op elsewhere.
  static Future<void> setDesiredConnectionLatency(
    String deviceId,
    PeripheralConnectionLatency latency,
  ) =>
      _platform.setDesiredConnectionLatency(deviceId, latency);

  static UniversalBlePeripheralPlatform _defaultPlatform() {
    if (!BleCapabilities.supportsPeripheralApi) {
      return UniversalBlePeripheralUnsupported();
    }
    return UniversalBlePeripheralPigeon.instance;
  }
}
