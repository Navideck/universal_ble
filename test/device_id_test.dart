import 'dart:async';
import 'package:universal_ble/src/utils/ble_command_queue.dart';
import 'package:universal_ble/universal_ble.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:universal_ble/src/utils/device_id.dart';

import 'universal_ble_test_mock.dart';

class _OpaqueDevicePlatform extends UniversalBlePlatformMock {
  @override
  bool get hasAddressDeviceIds => false;
}

/// [DeviceId] is the one place device-id case conversion lives: the canonical form the Dart layer
/// emits/matches/keys by, and the native form channel calls take.
void main() {
  // The two sides of the casing rule at the command queue: an address owner is
  // folded, an opaque (Web) token is not.
  test('disconnect cancels a differently cased address owner', () async {
    final queue = BleCommandQueue(queueType: QueueType.global, isAddress: true);
    final release = Completer<void>();
    final active = queue.queueCommandWithoutTimeout(() => release.future,
        deviceId: 'AA:BB:CC:DD:EE:FF');
    var ran = false;
    final pending = queue.queueCommandWithoutTimeout(() async {
      ran = true;
    }, deviceId: 'AA:BB:CC:DD:EE:FF');
    final cancelled = expectLater(
      pending,
      throwsA(
        isA<UniversalBleException>()
            .having(
                (e) => e.code, 'code', UniversalBleErrorCode.operationCancelled)
            .having((e) => e.details, 'details', 'aa:bb:cc:dd:ee:ff'),
      ),
    );
    await queue.runTeardown(() async => release.complete(),
        deviceId: 'aa:bb:cc:dd:ee:ff');
    await active;
    await cancelled;
    expect(ran, isFalse);
  });

  test('disconnect preserves differently cased opaque Web owners', () async {
    final queue =
        BleCommandQueue(queueType: QueueType.global, isAddress: false);
    final release = Completer<void>();
    final active = queue.queueCommandWithoutTimeout(() => release.future,
        deviceId: 'WebToken');
    final pending = queue.queueCommandWithoutTimeout(() async => 'preserved',
        deviceId: 'WebToken');
    await queue.runTeardown(() async => release.complete(),
        deviceId: 'webtoken');
    await active;
    expect(await pending, 'preserved');
  });
  const upper = 'AA:BB:CC:DD:EE:FF';
  const lower = 'aa:bb:cc:dd:ee:ff';

  group('address ids', () {
    test('canonicalise to lower-case whatever case the platform reports', () {
      expect(DeviceId.address(upper).canonical, lower);
      expect(DeviceId.address(lower).canonical, lower);
      expect(
          DeviceId.of('Aa:Bb:Cc:Dd:Ee:Ff', isAddress: true).canonical, lower);
    });

    test('convert to upper-case for native calls', () {
      // Android's getRemoteDevice throws on a lower-case MAC.
      expect(DeviceId.address(lower).native, upper);
      expect(DeviceId.address(upper).native, upper);
    });

    test('round-trip through both forms is stable', () {
      final id = DeviceId.address(upper);
      expect(DeviceId.address(id.native).canonical, id.canonical);
      expect(DeviceId.address(id.canonical).native, id.native);
    });

    test('the two cases are the same DeviceId', () {
      expect(DeviceId.address(upper), DeviceId.address(lower));
      expect(
          DeviceId.address(upper).hashCode, DeviceId.address(lower).hashCode);
    });

    test('handles Apple UUID addresses', () {
      const upperUuid = 'E621E1F8-C36C-495A-93FC-0C247A3E6E5F';
      const lowerUuid = 'e621e1f8-c36c-495a-93fc-0c247a3e6e5f';
      expect(DeviceId.address(upperUuid).canonical, lowerUuid);
      expect(DeviceId.address(lowerUuid).native, upperUuid);
      expect(DeviceId.address(upperUuid), DeviceId.address(lowerUuid));
    });
  });

  group('opaque ids', () {
    // Chromium reports Base64 of a random value; folding one corrupts it.
    const opaque = 'mHZbW+PZqBpUlZlVQrPzOQ==';

    test('keeps the original token when reporting a pending reconnect',
        () async {
      final platform = _OpaqueDevicePlatform();
      final event = platform.connectionChangeStream(opaque).first;
      final otherEvent =
          platform.connectionChangeStream(opaque.toLowerCase()).first;

      platform.updateConnection(opaque.toLowerCase(), true);
      platform.updateConnectionWhileConnecting(opaque);

      final change = await event;
      expect(change.deviceId, opaque);
      expect(change.isConnected, isFalse);
      expect(change.connectPending, isTrue);
      expect((await otherEvent).connectPending, isFalse);
    });

    test('are carried through untouched in both forms', () {
      expect(DeviceId.opaque(opaque).canonical, opaque);
      expect(DeviceId.opaque(opaque).native, opaque);
    });

    test('differing only in case are different devices', () {
      expect(
        DeviceId.opaque(opaque),
        isNot(DeviceId.opaque(opaque.toLowerCase())),
      );
    });
  });

  test('DeviceId primary constructor defaults to address device id', () {
    expect(DeviceId(upper).canonical, lower);
    expect(DeviceId(upper).native, upper);
    expect(DeviceId(upper), DeviceId.address(upper));
  });

  test('DeviceId.of picks the kind the platform reports', () {
    expect(DeviceId.of(upper, isAddress: true), DeviceId.address(upper));
    expect(DeviceId.of(upper, isAddress: false), DeviceId.opaque(upper));
  });

  test('toString is the canonical form, so ids interpolate consistently', () {
    expect('${DeviceId.address(upper)}', lower);
  });

  group('String.toDeviceId extension', () {
    test('defaults to address device id', () {
      expect(upper.toDeviceId().canonical, lower);
      expect(lower.toDeviceId().native, upper);
      expect(upper.toDeviceId(), DeviceId.address(upper));
    });

    test('supports opaque device id when isAddress is false', () {
      const opaque = 'mHZbW+PZqBpUlZlVQrPzOQ==';
      expect(opaque.toDeviceId(isAddress: false).canonical, opaque);
      expect(opaque.toDeviceId(isAddress: false).native, opaque);
      expect(opaque.toDeviceId(isAddress: false), DeviceId.opaque(opaque));
    });

    test('supports null-safe navigation via ?. operator', () {
      const String? nullId = null;
      expect(nullId?.toDeviceId().canonical, isNull);
      expect(nullId?.toDeviceId().native, isNull);

      String? maybeId(bool present) => present ? upper : null;
      expect(maybeId(true)?.toDeviceId().canonical, lower);
      expect(maybeId(true)?.toDeviceId().native, upper);
      expect(maybeId(false)?.toDeviceId().canonical, isNull);
    });
  });

  group('DeviceId.looksLikeAddress', () {
    test('identifies MAC addresses with colons or hyphens', () {
      expect(DeviceId.looksLikeAddress('AA:BB:CC:DD:EE:FF'), isTrue);
      expect(DeviceId.looksLikeAddress('aa:bb:cc:dd:ee:ff'), isTrue);
      expect(DeviceId.looksLikeAddress('AA-BB-CC-DD-EE-FF'), isTrue);
      expect(DeviceId.looksLikeAddress('aabbccddeeff'), isTrue);
    });

    test('identifies 128-bit UUID addresses', () {
      expect(
        DeviceId.looksLikeAddress('E621E1F8-C36C-495A-93FC-0C247A3E6E5F'),
        isTrue,
      );
      expect(
        DeviceId.looksLikeAddress('e621e1f8-c36c-495a-93fc-0c247a3e6e5f'),
        isTrue,
      );
    });

    test('rejects arbitrary custom queue names and opaque tokens', () {
      expect(DeviceId.looksLikeAddress('Sync'), isFalse);
      expect(DeviceId.looksLikeAddress('sync'), isFalse);
      expect(DeviceId.looksLikeAddress('custom_queue'), isFalse);
      expect(DeviceId.looksLikeAddress('mHZbW+PZqBpUlZlVQrPzOQ=='), isFalse);
    });
  });
}
