import 'package:flutter/foundation.dart';
import 'package:universal_ble/src/universal_ble.g.dart';
import 'package:universal_ble/src/utils/device_id.dart';
import 'package:universal_ble/src/utils/universal_ble_filter_util.dart';
import 'package:universal_ble/universal_ble.dart';

class UniversalBlePigeonChannel extends UniversalBlePlatform
    implements UniversalBleCallbackChannel {
  static UniversalBlePigeonChannel? _instance;
  static UniversalBlePigeonChannel get instance =>
      _instance ??= UniversalBlePigeonChannel._();
  late final UniversalBleFilterUtil _bleFilter = UniversalBleFilterUtil();

  UniversalBlePigeonChannel._() {
    UniversalBleCallbackChannel.setUp(this);
  }

  final _channel = UniversalBlePlatformChannel();

  // Native channel calls take the native form of the id; see DeviceId for both conversions.
  String _nativeId(String deviceId) => deviceId.toDeviceId().native;

  @override
  Future<AvailabilityState> getBluetoothAvailabilityState() =>
      _executeWithErrorHandling(() => _channel.getBluetoothAvailabilityState());

  @override
  Future<bool> enableBluetooth() {
    if (!BleCapabilities.supportsBluetoothEnableApi) {
      throw UnsupportedError("Not supported");
    }
    return _executeWithErrorHandling(() => _channel.enableBluetooth());
  }

  @override
  Future<bool> disableBluetooth() {
    if (!BleCapabilities.supportsBluetoothEnableApi) {
      throw UnsupportedError("Not supported");
    }
    return _executeWithErrorHandling(() => _channel.disableBluetooth());
  }

  @override
  Future<void> startScan({
    ScanFilter? scanFilter,
    PlatformConfig? platformConfig,
  }) async {
    await _ensureInitialized(platformConfig);
    _bleFilter.scanFilter = scanFilter;
    await _executeWithErrorHandling(
      () => _channel.startScan(
        scanFilter.toUniversalScanFilter(),
        platformConfig.toUniversalScanConfig(
          skipDuplicates: skipDuplicatesEnabled,
        ),
      ),
    );
  }

  @override
  Future<void> stopScan() =>
      _executeWithErrorHandling(() => _channel.stopScan());

  @override
  Future<bool> isScanning() =>
      _executeWithErrorHandling(() => _channel.isScanning());

  @override
  Future<BleDevice> requestDevice({
    ScanFilter? scanFilter,
    PickerPlatformConfig? platformConfig,
  }) async {
    final options = platformConfig?.apple;
    if (options == null) {
      // Only the Apple implementation routes the picker through this channel.
      // Everywhere else `requestDevice` is unsupported regardless of the
      // config, so don't point callers at Apple-specific options there.
      final isApplePlatform = defaultTargetPlatform == TargetPlatform.iOS ||
          defaultTargetPlatform == TargetPlatform.macOS;
      throw UniversalBleException(
        code: UniversalBleErrorCode.notSupported,
        message: isApplePlatform
            ? 'requestDevice requires PickerPlatformConfig.apple on Apple platforms'
            : 'requestDevice is not supported on this platform',
      );
    }
    final result = await _executeWithErrorHandling(
      () => _channel.requestDevice(options),
    );
    return result.toBleDevice();
  }

  @override
  Future<BleConnectionState> getConnectionState(String deviceId) =>
      _executeWithErrorHandling(
        () => _channel.getConnectionState(_nativeId(deviceId)),
      );

  @override
  Future<void> connect(
    String deviceId, {
    Duration? connectionTimeout,
    bool autoConnect = false,
    ConnectionPlatformConfig? platformConfig,
  }) =>
      _executeWithErrorHandling(
        () => _channel.connect(
          _nativeId(deviceId),
          autoConnect: autoConnect,
          platformConfig: platformConfig,
        ),
      );

  @override
  Future<void> disconnect(String deviceId) =>
      _executeWithErrorHandling(() => _channel.disconnect(_nativeId(deviceId)));

  @override
  Future<List<BleService>> discoverServices(
    String deviceId,
    bool withDescriptors, {
    DiscoverServicesPlatformConfig? platformConfig,
  }) async {
    List<UniversalBleService?> universalBleServices =
        await _executeWithErrorHandling(
      () => _channel.discoverServices(
        _nativeId(deviceId),
        withDescriptors,
        platformConfig,
      ),
    );
    return List<BleService>.from(
      universalBleServices.nonNulls
          .map(
            (e) => e.toBleService(deviceId.toDeviceId().canonical),
          ) // emitted id stays lower-case
          .toList(),
    );
  }

  @override
  Future<void> setNotifiable(
    String deviceId,
    String service,
    String characteristic,
    BleInputProperty bleInputProperty,
  ) {
    return _executeWithErrorHandling(
      () => _channel.setNotifiable(
        _nativeId(deviceId),
        service,
        characteristic,
        bleInputProperty,
      ),
    );
  }

  @override
  Future<Uint8List> readValue(
    String deviceId,
    String service,
    String characteristic, {
    Duration? timeout,
  }) {
    return _executeWithErrorHandling(
      () => _channel.readValue(_nativeId(deviceId), service, characteristic),
    );
  }

  @override
  Future<Uint8List> readDescriptorValue(
    String deviceId,
    String service,
    String characteristic,
    String descriptor, {
    Duration? timeout,
  }) {
    return _executeWithErrorHandling(
      () => _channel.readDescriptorValue(
        _nativeId(deviceId),
        service,
        characteristic,
        descriptor,
      ),
    );
  }

  @override
  Future<void> writeValue(
    String deviceId,
    String service,
    String characteristic,
    Uint8List value,
    BleOutputProperty bleOutputProperty,
  ) {
    return _executeWithErrorHandling(
      () => _channel.writeValue(
        _nativeId(deviceId),
        service,
        characteristic,
        value,
        bleOutputProperty,
      ),
    );
  }

  @override
  Future<void> writeDescriptorValue(
    String deviceId,
    String service,
    String characteristic,
    String descriptor,
    Uint8List value,
  ) {
    return _executeWithErrorHandling(
      () => _channel.writeDescriptorValue(
        _nativeId(deviceId),
        service,
        characteristic,
        descriptor,
        value,
      ),
    );
  }

  @override
  Future<int> requestMtu(String deviceId, int expectedMtu) =>
      _executeWithErrorHandling(
        () => _channel.requestMtu(_nativeId(deviceId), expectedMtu),
      );

  @override
  Future<int> readRssi(String deviceId) =>
      _executeWithErrorHandling(() => _channel.readRssi(_nativeId(deviceId)));

  @override
  Future<void> requestConnectionPriority(
    String deviceId,
    BleConnectionPriority priority,
  ) =>
      _executeWithErrorHandling(
        () => _channel.requestConnectionPriority(_nativeId(deviceId), priority),
      );

  @override
  Future<bool> isPaired(String deviceId) =>
      _executeWithErrorHandling(() => _channel.isPaired(_nativeId(deviceId)));

  @override
  Future<bool> pair(String deviceId) =>
      _executeWithErrorHandling(() => _channel.pair(_nativeId(deviceId)));

  @override
  Future<void> unpair(String deviceId) =>
      _executeWithErrorHandling(() => _channel.unPair(_nativeId(deviceId)));

  @override
  Future<bool> hasPermissions({bool withAndroidFineLocation = false}) =>
      _executeWithErrorHandling(
        () => _channel.hasPermissions(withAndroidFineLocation),
      );

  @override
  Future<void> requestPermissions({bool withAndroidFineLocation = false}) =>
      _executeWithErrorHandling(
        () => _channel.requestPermissions(withAndroidFineLocation),
      );

  @override
  Future<List<BleDevice>> getSystemDevices(List<String>? withServices) async {
    var devices = await _executeWithErrorHandling(
      () => _channel.getSystemDevices(withServices ?? []),
    );
    return List<BleDevice>.from(
      devices.map((e) => e.toBleDevice(isSystemDevice: true)).toList(),
    );
  }

  @override
  Future<void> setLogLevel(BleLogLevel logLevel) =>
      _executeWithErrorHandling(() => _channel.setLogLevel(logLevel));

  /// Executes a platform call with error handling
  /// Converts any errors to UniversalBleException
  Future<T> _executeWithErrorHandling<T>(Future<T> Function() future) async {
    try {
      return await future();
    } catch (error) {
      throw UniversalBleException.fromError(error);
    }
  }

  Future<void> _ensureInitialized(PlatformConfig? platformConfig) async {
    // Request permissions on Apple and Android
    // On Android: If activity is available, requests permissions if needed.
    //             If activity is not available (e.g., ForegroundTask), succeeds
    //             if permissions are already granted, fails otherwise.
    if (defaultTargetPlatform == TargetPlatform.android ||
        defaultTargetPlatform == TargetPlatform.iOS ||
        defaultTargetPlatform == TargetPlatform.macOS) {
      await requestPermissions(
        withAndroidFineLocation:
            platformConfig?.android?.requestLocationPermission ?? false,
      );
    }
  }

  @override
  Future<void> onAvailabilityChanged(AvailabilityState state) async =>
      updateAvailability(state);

  @override
  Future<void> onConnectionChanged(
    String deviceId,
    bool connected,
    String? error,
    UniversalBleErrorCode? errorCode,
    int? nativeErrorCode,
    bool? connectPending,
  ) async {
    if (connectPending == true) {
      updateConnectionWhileConnecting(deviceId);
    } else {
      updateConnection(deviceId, connected, error, errorCode, nativeErrorCode);
    }
  }

  @override
  Future<void> onScanResult(UniversalBleScanResult result) async {
    // Exclusion filter and connectableOnly are handled on Dart side;
    // other scan filters (services, manufacturerData, namePrefix)
    // are handled natively by the platform.
    final bleDevice = result.toBleDevice();
    if (_bleFilter.matchesExclusionFilter(bleDevice)) return;
    if (!_bleFilter.matchesConnectableFilter(bleDevice)) return;
    updateScanResult(bleDevice);
  }

  @override
  Future<void> onValueChanged(
    String deviceId,
    String characteristicId,
    String? serviceId,
    Uint8List value,
    int? timestamp,
  ) async =>
      updateCharacteristicValue(
        deviceId,
        characteristicId,
        value,
        timestamp,
        serviceId: serviceId,
      );

  @override
  Future<void> onPairStateChange(
    String deviceId,
    bool isPaired,
    bool isFailure,
  ) async {
    // A failed bond is an event, not a state: route it around the pairing-state dedup (#325).
    if (isFailure) {
      updatePairingFailure(deviceId);
    } else {
      updatePairingState(deviceId, isPaired);
    }
  }

  @override
  Future<void> onConnectionParametersUpdated(
    BleConnectionParametersChange update,
  ) async =>
      updateConnectionParameters(update);
}

extension _BleServiceExtension on UniversalBleService {
  BleService toBleService(String deviceId) {
    List<BleCharacteristic> bleCharacteristics = [];
    for (UniversalBleCharacteristic? characteristic in characteristics ?? []) {
      if (characteristic == null) continue;
      bleCharacteristics.add(
        BleCharacteristic.withMetaData(
          deviceId: deviceId,
          serviceId: uuid,
          uuid: characteristic.uuid,
          properties: characteristic.properties,
          descriptors: List<BleDescriptor>.from(
            characteristic.descriptors.map((e) => BleDescriptor(e.uuid)),
          ),
        ),
      );
    }
    return BleService(uuid, bleCharacteristics);
  }
}

@visibleForTesting
extension UniversalBleScanResultExtension on UniversalBleScanResult {
  BleDevice toBleDevice({bool? isSystemDevice}) {
    return BleDevice(
      name: name,
      deviceId: deviceId.toDeviceId().canonical,
      rssi: rssi,
      paired: isPaired,
      isSystemDevice: isSystemDevice,
      // `BleDevice` normalises these to full 128-bit lower-case UUIDs and keeps
      // anything unparseable verbatim, so a malformed advertisement value cannot
      // throw here and fail the scan.
      services: services ?? [],
      timestamp: timestamp,
      timestampMicroseconds: timestampMicroseconds,
      manufacturerDataList: manufacturerDataList
              ?.map((e) => ManufacturerData(e.companyIdentifier, e.data))
              .toList() ??
          [],
      serviceData: serviceData ?? {},
      connectable: connectable,
    );
  }
}

@visibleForTesting
extension UniversalDevicePickerResultExtension on UniversalDevicePickerResult {
  BleDevice toBleDevice() => BleDevice(
        deviceId: deviceId.toDeviceId().canonical,
        name: name,
      );
}

extension _ScanFilterExtension on ScanFilter? {
  UniversalScanFilter? toUniversalScanFilter() {
    // Windows crashes if it's null, so we need to pass empty scan filter in this case
    return UniversalScanFilter(
      withServices: this?.withServices.toValidUUIDList() ?? [],
      withNamePrefix: this?.withNamePrefix ?? [],
      withManufacturerData: this?.withManufacturerData ?? [],
      withServiceData: this?.withServiceData.toValidUUIDList() ?? [],
    );
  }
}

extension _PlatformConfigExtension on PlatformConfig? {
  UniversalScanConfig toUniversalScanConfig({bool skipDuplicates = false}) {
    return UniversalScanConfig(
      android: this?.android,
      skipDuplicates: skipDuplicates,
    );
  }
}
