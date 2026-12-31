import 'dart:async';

import 'package:flutter/foundation.dart';
import 'package:universal_ble/universal_ble.dart';

import 'hil_serial_stub.dart' if (dart.library.io) 'hil_serial_io.dart';

abstract final class HilUuid {
  static const service = '7e570001-7e57-4e57-8e57-7e5700000001';
  static const control = '7e570002-7e57-4e57-8e57-7e5700000001';
  static const state = '7e570003-7e57-4e57-8e57-7e5700000001';
  static const read = '7e570004-7e57-4e57-8e57-7e5700000001';
  static const write = '7e570005-7e57-4e57-8e57-7e5700000001';
  static const writeWithoutResponse = '7e570006-7e57-4e57-8e57-7e5700000001';
  static const writeMirror = '7e570007-7e57-4e57-8e57-7e5700000001';
  static const writeWithoutResponseMirror =
      '7e570008-7e57-4e57-8e57-7e5700000001';
  static const notify = '7e570009-7e57-4e57-8e57-7e5700000001';
  static const indicate = '7e57000a-7e57-4e57-8e57-7e5700000001';
  static const multi = '7e57000b-7e57-4e57-8e57-7e5700000001';
  static const auxiliaryService = '7e57000c-7e57-4e57-8e57-7e5700000001';
  static const auxiliaryRead = '7e57000d-7e57-4e57-8e57-7e5700000001';
  static const descriptor = '7e57000e-7e57-4e57-8e57-7e5700000001';
  static const telemetry = '7e57000f-7e57-4e57-8e57-7e5700000001';
}

abstract final class HilCommand {
  static const reset = 0x01;
  static const setReadValue = 0x02;
  static const notify = 0x03;
  static const indicate = 0x04;
  static const disconnect = 0x05;
  static const notifyBurst = 0x06;
  static const armReadFault = 0x07;
  static const armWriteFault = 0x08;
  static const notifyScript = 0x09;
  static const notifyOnSubscribe = 0x0a;
  static const setAuxiliaryService = 0x0b;
  static const scheduleAuxiliaryService = 0x0c;
  static const armCccDelay = 0x0d;
  static const armDescriptorReadFault = 0x0e;
  static const armDescriptorWriteFault = 0x0f;
  static const indicateOnSubscribe = 0x10;
  static const indicationScenario = 0x11;
  static const armCccFault = 0x12;
  static const setLongValue = 0x13;
  static const notifyPressure = 0x14;
  static const armConnectFault = 0x15;
  static const armDiscoveryFault = 0x16;
  static const setHidService = 0x17;
  static const pauseAdvertising = 0x18;
  static const setBonding = 0x19;
  static const setAdvertisingProfile = 0x1a;
}

/// Flags of [HilCommand.setAdvertisingProfile]. Each takes effect when the
/// fixture next advertises, which it does only while no host is connected.
abstract final class HilAdvertising {
  /// No name anywhere: the scan response is empty.
  static const noName = 0x01;

  /// Advertise [alternateName] instead of [HilPeripheral.deviceName].
  static const otherName = 0x02;

  /// Advertise [alternateService] instead of [HilUuid.service].
  static const otherService = 0x04;

  /// Append a little-endian counter to the manufacturer data, raised every
  /// 200 ms.
  static const counter = 0x08;

  static const alternateName = 'UniversalBLE-HIL-B';
  static const alternateService = '7e57ff01-7e57-4e57-8e57-7e5700000001';

  /// The manufacturer data company ID, and the payload that always starts it:
  /// the contract revision.
  static const companyId = 0x7e57;
  static const payloadPrefix = [HilPeripheral.contractRevision, 0x00];
}

final class HilTelemetry {
  HilTelemetry(Uint8List value) {
    if (value.length != 36) throw StateError('Expected 36 telemetry bytes');
    final data = ByteData.sublistView(value);
    indicationPending = data.getUint16(0, Endian.little) != 0;
    indicationsCompleted = data.getUint16(2, Endian.little);
    indicationsRejected = data.getUint16(4, Endian.little);
    indicationFaultsTriggered = data.getUint16(6, Endian.little);
    cccFaultsTriggered = data.getUint16(8, Endian.little);
    bootCount = data.getUint32(10, Endian.little);
    oversizedWritesRejected = data.getUint16(14, Endian.little);
    pressureAccepted = data.getUint16(16, Endian.little);
    pressureRejected = data.getUint16(18, Endian.little);
    pressureCompleted = data.getUint16(20, Endian.little);
    pressureErrors = data.getUint16(22, Endian.little);
    connectFaultsTriggered = data.getUint16(24, Endian.little);
    discoveryFaultsTriggered = data.getUint16(26, Endian.little);
    physicalDisconnects = data.getUint16(28, Endian.little);
    disconnectTimersArmed = data.getUint16(30, Endian.little);
    disconnectTimersAttempted = data.getUint16(32, Endian.little);
    disconnectTimersCancelled = data.getUint16(34, Endian.little);
  }
  late final bool indicationPending;
  late final int indicationsCompleted;
  late final int indicationsRejected;
  late final int indicationFaultsTriggered;
  late final int cccFaultsTriggered;
  late final int bootCount;
  late final int oversizedWritesRejected;
  late final int pressureAccepted;
  late final int pressureRejected;
  late final int pressureCompleted;
  late final int pressureErrors;
  late final int connectFaultsTriggered;
  late final int discoveryFaultsTriggered;
  late final int physicalDisconnects;
  late final int disconnectTimersArmed;
  late final int disconnectTimersAttempted;
  late final int disconnectTimersCancelled;
}

final class HilState {
  const HilState({
    required this.contractRevision,
    required this.notificationsEnabled,
    required this.indicationsEnabled,
    required this.multiNotificationsEnabled,
    required this.writesWithResponse,
    required this.writesWithoutResponse,
    required this.mtu,
  });

  factory HilState.fromBytes(Uint8List value) {
    if (value.length != 16) {
      throw StateError(
        'Expected a 16-byte HIL state, received ${value.length}',
      );
    }
    final data = ByteData.sublistView(value);
    return HilState(
      contractRevision: value[0],
      notificationsEnabled: value[1] != 0,
      indicationsEnabled: value[2] != 0,
      multiNotificationsEnabled: value[3] != 0,
      writesWithResponse: data.getUint32(4, Endian.little),
      writesWithoutResponse: data.getUint32(8, Endian.little),
      mtu: data.getUint16(12, Endian.little),
    );
  }

  final int contractRevision;
  final bool notificationsEnabled;
  final bool indicationsEnabled;
  final bool multiNotificationsEnabled;
  final int writesWithResponse;
  final int writesWithoutResponse;
  final int mtu;
}

final class HilPeripheral {
  HilPeripheral._(this.device, this._serial);

  static const deviceName = 'UniversalBLE-HIL';
  static const contractRevision = 2;
  static const maxWriteLength = 384;
  static const _configuredDeviceId = String.fromEnvironment('HIL_DEVICE_ID');
  static const operationTimeout = Duration(seconds: 10);
  // WinRT initiates BLE connections via uncached GATT service discovery, which
  // can take ~8s before returning Unreachable on some adapters and then succeed
  // on the plugin's readiness retry (~10s total, or longer under injected
  // connect/discovery faults). Keep connect bounded without cutting off the
  // plugin's own retry loop.
  static const connectTimeout = Duration(seconds: 25);
  static const scanTimeout = Duration(seconds: 30);
  static BleDevice? _discoveredDevice;

  final BleDevice device;
  final HilSerial? _serial;

  String get deviceId => device.deviceId;
  bool get usesWiredControl => _serial != null;

  static Future<HilPeripheral> open() async {
    UniversalBle.timeout = operationTimeout;
    UniversalBle.queueType = QueueType.global;
    await UniversalBle.setLogLevel(BleLogLevel.verbose);

    final serial = await HilSerial.open();
    HilPeripheral? peripheral;
    try {
      final address = serial?.address ?? _configuredDeviceId;
      if (serial != null &&
          _configuredDeviceId.isNotEmpty &&
          UniversalBle.canonicalDeviceId(address) !=
              UniversalBle.canonicalDeviceId(_configuredDeviceId)) {
        throw StateError(
            'HIL_SERIAL_PORT fixture does not match HIL_DEVICE_ID');
      }
      if (serial != null) {
        // Wired fixture control works before any link exists. Clear a link
        // or pending fault left by an earlier case first: resetting only
        // after reconnect lets a poisoned fixture block discovery and never
        // reach the reset, failing every test after the first failure.
        await _resetWiredFixture(serial);
      }
      final device = serial != null
          ? await _discoverSerialFixture(address)
          : address.isEmpty || kIsWeb
              ? _discoveredDevice ??= await _discover()
              : BleDevice(deviceId: address, name: deviceName);
      peripheral = HilPeripheral._(device, serial);
      await peripheral.reconnect(timeout: scanTimeout);
      await peripheral.reset();
      final actualContractRevision =
          (await peripheral.readState()).contractRevision;
      if (actualContractRevision != contractRevision) {
        throw StateError(
          'HIL fixture contract mismatch: expected revision $contractRevision, '
          'received $actualContractRevision. Build and flash the matching '
          'universal_ble_hil_firmware image.',
        );
      }
      return peripheral;
    } catch (_) {
      try {
        if (peripheral != null) {
          await peripheral.dispose();
        } else {
          await serial?.close();
        }
      } catch (error) {
        debugPrintSynchronously('HIL setup cleanup failed: $error');
      }
      rethrow;
    }
  }

  static Future<BleDevice> _discoverSerialFixture(String address) async {
    final cached = _discoveredDevice;
    if (cached != null &&
        cached.deviceId == UniversalBle.canonicalDeviceId(address)) {
      return cached;
    }
    return _discoveredDevice = await _discover(address: address);
  }

  static Future<BleDevice> _discover({String? address}) async {
    final result = Completer<BleDevice>();
    final expected =
        address == null ? null : UniversalBle.canonicalDeviceId(address);
    final subscription = UniversalBle.scanStream.listen((device) {
      if (!result.isCompleted &&
          (expected == null || device.deviceId == expected) &&
          // The name comes in the scan response, which Windows can hand
          // over after the advertisement: wait for a result carrying it.
          device.name == deviceName) {
        result.complete(device);
      }
    });

    try {
      await UniversalBle.startScan(
        scanFilter: ScanFilter(
          withServices: const [HilUuid.service],
          withNamePrefix: const [deviceName],
        ),
      );
      return await result.future.timeout(scanTimeout);
    } finally {
      await UniversalBle.stopScan();
      await subscription.cancel();
    }
  }

  Future<void> close() =>
      UniversalBle.disconnect(deviceId, timeout: operationTimeout);

  Future<void> dispose() async {
    try {
      if (_serial != null) {
        try {
          // Leave the fixture clean for the next case even when this one
          // failed mid-scenario with a fault plan still armed.
          await reset();
        } catch (_) {
          // The fixture or bridge may already be gone; close still runs.
        }
      }
      await close();
      if (_serial != null) {
        // Windows 10 can hold the physical link after the host reports the
        // disconnect, especially after autoConnect. Have the fixture drop it
        // so the next case starts from an advertising peripheral instead of
        // racing a stale link left by this one.
        try {
          await _serial.command(const [HilCommand.disconnect, 0, 0]);
        } catch (_) {
          // The bridge may already be gone.
        }
        await Future<void>.delayed(const Duration(milliseconds: 250));
      }
    } finally {
      await _serial?.close();
    }
  }

  static Future<void> _resetWiredFixture(HilSerial serial) async {
    await serial.command(const [HilCommand.reset]);
    // The reset keeps an active link. Drop it so the fixture advertises again
    // and the host starts from a fresh connection.
    await serial.command(const [HilCommand.disconnect, 0, 0]);
    await Future<void>.delayed(const Duration(milliseconds: 250));
  }

  Future<void> reconnect({
    Duration timeout = scanTimeout,
    void Function(String message)? trace,
  }) async {
    final deadline = DateTime.now().add(timeout);
    Object? lastError;
    var attempt = 0;
    do {
      attempt++;
      var phase = 'connect';
      try {
        final remaining = deadline.difference(DateTime.now());
        if (remaining <= Duration.zero) break;
        final attemptTimeout =
            remaining < connectTimeout ? remaining : connectTimeout;
        trace?.call('attempt=$attempt connect begin');
        await UniversalBle.connect(
          deviceId,
          timeout: attemptTimeout,
        );
        trace?.call('attempt=$attempt connect returned');
        try {
          final mtu = await UniversalBle.requestMtu(deviceId, 247);
          trace?.call('attempt=$attempt MTU=$mtu');
        } catch (error) {
          // MTU negotiation may fail after some disconnect sequences;
          // the connection is still usable with the default MTU.
          trace?.call('attempt=$attempt MTU failed: $error');
        }
        phase = 'discover';
        trace?.call('attempt=$attempt discovery begin');
        final services = await discover();
        trace?.call(
            'attempt=$attempt discovery returned ${services.length} services');
        return;
      } catch (error) {
        lastError = error;
        trace?.call('attempt=$attempt phase=$phase failed: $error');
        trace?.call('attempt=$attempt cleanup disconnect begin');
        await UniversalBle.disconnect(
          deviceId,
          timeout: const Duration(seconds: 2),
        );
        trace?.call(
            'attempt=$attempt cleanup disconnect returned; retry in 1000 ms');
        await Future<void>.delayed(const Duration(seconds: 1));
      }
    } while (DateTime.now().isBefore(deadline));
    throw StateError(
      'Could not reconnect to $deviceId within $timeout: $lastError',
    );
  }

  Future<List<BleService>> discover({bool withDescriptors = true}) =>
      UniversalBle.discoverServices(
        deviceId,
        withDescriptors: withDescriptors,
        timeout: operationTimeout,
      );

  Future<Uint8List> read(String characteristic) => UniversalBle.read(
        deviceId,
        HilUuid.service,
        characteristic,
        timeout: operationTimeout,
      );

  Future<void> write(
    String characteristic,
    List<int> value, {
    bool withoutResponse = false,
    Duration? timeout,
  }) =>
      UniversalBle.write(
        deviceId,
        HilUuid.service,
        characteristic,
        Uint8List.fromList(value),
        withoutResponse: withoutResponse,
        timeout: timeout ?? operationTimeout,
      );

  Future<void> command(int opcode, [List<int> payload = const []]) =>
      _serial?.command([opcode, ...payload]) ??
      write(HilUuid.control, [opcode, ...payload]);

  Future<void> reset() => command(HilCommand.reset);

  Future<void> setReadValue(List<int> value) =>
      command(HilCommand.setReadValue, value);

  Future<HilState> readState() async =>
      HilState.fromBytes(await read(HilUuid.state));

  Future<void> requestNotification(List<int> value) =>
      command(HilCommand.notify, value);

  Future<void> requestIndication(List<int> value) =>
      command(HilCommand.indicate, value);

  Future<HilTelemetry> readTelemetry() async =>
      HilTelemetry(await read(HilUuid.telemetry));

  Future<HilTelemetry> readWiredTelemetry() async {
    final serial = _serial;
    if (serial == null) throw StateError('UART fixture control is unavailable');
    return HilTelemetry(await serial.readTelemetry());
  }

  Future<void> armIndicationOnSubscribe() =>
      command(HilCommand.indicateOnSubscribe);

  Future<void> requestNotificationPressure() =>
      command(HilCommand.notifyPressure);

  /// Stops advertising for [pause], starting [after] from now. Commands arrive
  /// over the link, and the fixture advertises only without one, so a pause
  /// that starts later lets a host watch the fixture go away while it scans.
  Future<void> pauseAdvertising(Duration pause,
          {Duration after = Duration.zero}) =>
      command(HilCommand.pauseAdvertising, [
        ..._uint16(_durationMilliseconds(pause, 'pause')),
        ..._uint16(_durationMilliseconds(after, 'after')),
      ]);

  /// Changes what the fixture advertises; see [HilAdvertising]. [extra] goes
  /// after [HilAdvertising.payloadPrefix] in the manufacturer data: up to 4
  /// bytes, or 2 with [HilAdvertising.counter]. Reset restores the default.
  Future<void> setAdvertisingProfile(int flags, {List<int> extra = const []}) =>
      command(HilCommand.setAdvertisingProfile, [flags, ...extra]);

  Future<void> armConnectFault(Duration delay) => command(
      HilCommand.armConnectFault,
      _uint16(_durationMilliseconds(delay, 'delay')));

  // 1: disconnect while pending; 2: reboot while pending; 3: second send while busy.
  Future<void> requestIndicationScenario(int action) {
    RangeError.checkValueInInterval(action, 1, 3, 'action');
    return command(HilCommand.indicationScenario, [action]);
  }

  Future<void> setLongValue(int length) {
    RangeError.checkValueInInterval(length, 0, 512, 'length');
    return command(HilCommand.setLongValue, _uint16(length));
  }

  Future<void> armCccFault(
          {required Duration disconnectAfter,
          required Duration callbackDelay,
          bool reboot = false}) =>
      command(HilCommand.armCccFault, [
        reboot ? 2 : 1,
        ..._uint16(_durationMilliseconds(disconnectAfter, 'disconnectAfter')),
        ..._uint16(_durationMilliseconds(callbackDelay, 'callbackDelay'))
      ]);

  Future<void> requestDisconnect(Duration delay) {
    final milliseconds = delay.inMilliseconds;
    if (milliseconds < 0 || milliseconds > 0xffff) {
      throw RangeError.range(milliseconds, 0, 0xffff, 'delay');
    }
    return command(HilCommand.disconnect, _uint16(milliseconds));
  }

  Future<void> requestNotificationBurst({
    required int count,
    required int size,
    required Duration interval,
  }) =>
      command(HilCommand.notifyBurst, [
        ..._uint16(count),
        ..._uint16(size),
        ..._uint16(interval.inMilliseconds),
      ]);

  Future<void> requestNotificationScript({
    required List<int> sequenceNumbers,
    required int size,
    required Duration interval,
  }) {
    if (sequenceNumbers.isEmpty || sequenceNumbers.length > 64) {
      throw RangeError.range(sequenceNumbers.length, 1, 64, 'sequenceNumbers');
    }
    if (sequenceNumbers.any((sequence) => sequence < 0 || sequence > 0xffff)) {
      throw RangeError('Every sequence number must fit in a uint16');
    }
    if (size < 2 || size > 244) {
      throw RangeError.range(size, 2, 244, 'size');
    }
    final intervalMs = _durationMilliseconds(interval, 'interval');
    return command(HilCommand.notifyScript, [
      ..._uint16(size),
      ..._uint16(intervalMs),
      sequenceNumbers.length,
      ...sequenceNumbers.expand(_uint16),
    ]);
  }

  Future<void> armNotificationOnSubscribe() =>
      command(HilCommand.notifyOnSubscribe);

  Future<void> setAuxiliaryService({required bool enabled}) =>
      command(HilCommand.setAuxiliaryService, [enabled ? 1 : 0]);

  /// Adds or removes the fixture's minimal HID over GATT service (0x1812).
  /// Windows reserves that service for its own driver and denies app access to
  /// its characteristics, so it exercises how a host treats a restricted
  /// service.
  Future<void> setHidService({required bool enabled}) =>
      command(HilCommand.setHidService, [enabled ? 1 : 0]);

  Future<void> scheduleAuxiliaryService({
    required bool enabled,
    required Duration delay,
  }) =>
      command(HilCommand.scheduleAuxiliaryService, [
        enabled ? 1 : 0,
        ..._uint16(_durationMilliseconds(delay, 'delay')),
      ]);

  Future<void> armCccDelay(Duration delay) => command(
        HilCommand.armCccDelay,
        _uint16(_durationMilliseconds(delay, 'delay')),
      );

  Future<Uint8List> readDescriptor() => UniversalBle.readDescriptor(
        deviceId,
        HilUuid.service,
        HilUuid.read,
        HilUuid.descriptor,
        timeout: operationTimeout,
      );

  Future<void> writeDescriptor(List<int> value) => UniversalBle.writeDescriptor(
        deviceId,
        HilUuid.service,
        HilUuid.read,
        HilUuid.descriptor,
        Uint8List.fromList(value),
        timeout: operationTimeout,
      );

  Future<void> armReadFault({
    int attError = 0,
    Duration delay = Duration.zero,
    Duration? disconnectAfter,
  }) =>
      _armOperationFault(
        HilCommand.armReadFault,
        attError: attError,
        delay: delay,
        disconnectAfter: disconnectAfter,
      );

  Future<void> armDiscoveryFault(
          {required Duration delay, Duration? disconnectAfter}) =>
      _armOperationFault(HilCommand.armDiscoveryFault,
          attError: 0, delay: delay, disconnectAfter: disconnectAfter);

  Future<void> armWriteFault({
    int attError = 0,
    Duration delay = Duration.zero,
    Duration? disconnectAfter,
  }) =>
      _armOperationFault(
        HilCommand.armWriteFault,
        attError: attError,
        delay: delay,
        disconnectAfter: disconnectAfter,
      );

  Future<void> armDescriptorReadFault({
    int attError = 0,
    Duration delay = Duration.zero,
    Duration? disconnectAfter,
  }) =>
      _armOperationFault(
        HilCommand.armDescriptorReadFault,
        attError: attError,
        delay: delay,
        disconnectAfter: disconnectAfter,
      );

  Future<void> armDescriptorWriteFault({
    int attError = 0,
    Duration delay = Duration.zero,
    Duration? disconnectAfter,
  }) =>
      _armOperationFault(
        HilCommand.armDescriptorWriteFault,
        attError: attError,
        delay: delay,
        disconnectAfter: disconnectAfter,
      );

  Future<void> _armOperationFault(
    int command, {
    required int attError,
    required Duration delay,
    required Duration? disconnectAfter,
  }) {
    if (attError < 0 || attError > 0xff) {
      throw RangeError.range(attError, 0, 0xff, 'attError');
    }
    final delayMs = _durationMilliseconds(delay, 'delay');
    final disconnectMs = disconnectAfter == null
        ? 0xffff
        : _durationMilliseconds(disconnectAfter, 'disconnectAfter');
    return this.command(command, [
      attError,
      ..._uint16(delayMs),
      ..._uint16(disconnectMs),
    ]);
  }

  Future<void> subscribe(String characteristic, {bool indicate = false}) =>
      indicate
          ? UniversalBle.subscribeIndications(
              deviceId,
              HilUuid.service,
              characteristic,
              timeout: operationTimeout,
            )
          : UniversalBle.subscribeNotifications(
              deviceId,
              HilUuid.service,
              characteristic,
              timeout: operationTimeout,
            );

  Future<void> unsubscribe(String characteristic) => UniversalBle.unsubscribe(
        deviceId,
        HilUuid.service,
        characteristic,
        timeout: operationTimeout,
      );

  Stream<Uint8List> values(String characteristic) =>
      UniversalBle.characteristicValueStream(deviceId, characteristic);

  Stream<bool> get connections => UniversalBle.connectionStream(deviceId);

  static List<int> _uint16(int value) => [value & 0xff, value >> 8 & 0xff];

  /// Encodes a command's `uint16` delay. `0xffff` is excluded because the
  /// five-byte operation faults ([_armOperationFault]) reserve it for their
  /// disconnect delay, where it means "never disconnect"; the other delays
  /// this encodes stop at `0xfffe` too, which no test comes near.
  /// [requestDisconnect] does not use this: the disconnect command has no
  /// sentinel, so `0xffff` is a real delay there.
  static int _durationMilliseconds(Duration value, String name) {
    final milliseconds = value.inMilliseconds;
    if (milliseconds < 0 || milliseconds >= 0xffff) {
      throw RangeError.range(milliseconds, 0, 0xfffe, name);
    }
    return milliseconds;
  }
}
