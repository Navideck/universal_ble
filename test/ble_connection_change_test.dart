import 'package:flutter_test/flutter_test.dart';
import 'package:universal_ble/universal_ble.dart';

import 'universal_ble_test_mock.dart';

class _MockPlatform extends UniversalBlePlatformMock {}

/// Reports a failed connection attempt the way Apple and Android do: as a
/// disconnected change, without failing the `connect` call itself.
class _FailedConnectPlatform extends UniversalBlePlatformMock {
  _FailedConnectPlatform(this.error, this.errorCode, this.nativeErrorCode);

  final String error;
  final UniversalBleErrorCode? errorCode;
  final int? nativeErrorCode;

  @override
  Future<void> connect(
    String deviceId, {
    bool autoConnect = false,
    Duration? connectionTimeout,
    ConnectionPlatformConfig? platformConfig,
  }) async {
    updateConnection(deviceId, false, error, errorCode, nativeErrorCode);
  }
}

void main() {
  const deviceId = 'AA:BB:CC:DD:EE:FF';

  test('connectionChangeStream carries message, unified code and native code',
      () async {
    final platform = _MockPlatform();
    final event = platform.connectionChangeStream(deviceId).first;
    platform.updateConnection(deviceId, false, 'Connection Timeout',
        UniversalBleErrorCode.connectionTimeout, 8);
    final update = await event;
    expect(update.deviceId, deviceId.toLowerCase());
    expect(update.isConnected, isFalse);
    expect(update.error, 'Connection Timeout');
    expect(update.errorCode, UniversalBleErrorCode.connectionTimeout);
    expect(update.nativeErrorCode, 8);
  });

  test('connectionChangeStream has null error fields for app-requested changes',
      () async {
    final platform = _MockPlatform();
    final event = platform.connectionChangeStream(deviceId).first;
    platform.updateConnection(deviceId, false);
    final update = await event;
    expect(update.error, isNull);
    expect(update.errorCode, isNull);
    expect(update.nativeErrorCode, isNull);
  });

  test('connectionStream still emits only the bool', () async {
    final platform = _MockPlatform();
    final events = platform.connectionStream(deviceId).take(2).toList();
    platform.updateConnection(deviceId, true);
    platform.updateConnection(
        deviceId,
        false,
        'The connection has timed out unexpectedly.',
        UniversalBleErrorCode.connectionTimeout,
        6);
    expect(await events, [true, false]);
  });

  test('onConnectionChange receives the same change as the stream', () async {
    final platform = _MockPlatform();
    final received = <BleConnectionChange>[];
    platform.onConnectionChange = received.add;
    platform.updateConnection(deviceId, false, 'Unknown Error 257',
        UniversalBleErrorCode.deviceDisconnected, 257);
    expect(received.single.deviceId, deviceId.toLowerCase());
    expect(received.single.isConnected, isFalse);
    expect(received.single.error, 'Unknown Error 257');
    expect(received.single.errorCode, UniversalBleErrorCode.deviceDisconnected);
    expect(received.single.nativeErrorCode, 257);
  });

  test(
      'connectionChangeStream matches a device id reported in a different case',
      () async {
    final platform = _MockPlatform();
    final event = platform.connectionChangeStream(deviceId).first;
    platform.updateConnection(deviceId.toLowerCase(), false, 'x',
        UniversalBleErrorCode.connectionTimeout, 147);
    expect((await event).nativeErrorCode, 147);
  });

  group('connect fails with the change that failed it', () {
    Future<void> expectConnectThrows(
      _FailedConnectPlatform platform,
      UniversalBleErrorCode code,
    ) {
      UniversalBle.setInstance(platform);
      return expectLater(
        UniversalBle.connect(deviceId, timeout: const Duration(seconds: 2)),
        throwsA(
          isA<ConnectionException>()
              .having((e) => e.code, 'code', code)
              .having((e) => e.message, 'message', platform.error)
              .having(
                (e) => e.details,
                'details',
                isA<BleConnectionChange>()
                    .having(
                        (c) => c.deviceId, 'deviceId', deviceId.toLowerCase())
                    .having((c) => c.errorCode, 'errorCode', platform.errorCode)
                    .having((c) => c.nativeErrorCode, 'nativeErrorCode',
                        platform.nativeErrorCode),
              ),
        ),
      );
    }

    test('keeps the unified code and the native code', () async {
      // Android's report of a failed attempt with GATT_ERROR (133).
      await expectConnectThrows(
        _FailedConnectPlatform(
            'Unknown Error 133', UniversalBleErrorCode.connectionFailed, 133),
        UniversalBleErrorCode.connectionFailed,
      );
    });

    test('keeps the native code that tells a deleted bond apart', () async {
      // Apple's didFailToConnect with CBError.peerRemovedPairingInformation.
      await expectConnectThrows(
        _FailedConnectPlatform('Peer removed pairing information',
            UniversalBleErrorCode.connectionFailed, 14),
        UniversalBleErrorCode.connectionFailed,
      );
    });

    test('parses the message when the platform reports no code', () async {
      // Windows reports the message only.
      await expectConnectThrows(
        _FailedConnectPlatform(
            'Failed to get services: Unreachable', null, null),
        UniversalBleErrorCode.connectionFailed,
      );
    });
  });
}
