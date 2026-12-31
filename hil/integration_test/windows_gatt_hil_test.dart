import 'dart:convert';

import 'package:flutter/foundation.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:integration_test/integration_test.dart';
import 'package:universal_ble/universal_ble.dart';
import 'package:universal_ble_hil/src/hil_peripheral.dart';

/// Windows GATT client: an operation looks its characteristic up the first
/// time it uses it and keeps it for the connection, until a service change or
/// a link loss.
void main() {
  IntegrationTestWidgetsFlutterBinding.ensureInitialized();

  group('[windows-gatt]', () {
    late HilPeripheral peripheral;
    var setupSucceeded = false;

    setUp(() async {
      setupSucceeded = false;
      await UniversalBle.requestPermissions();
      peripheral = await HilPeripheral.open();
      setupSucceeded = true;
    });

    tearDown(() async {
      UniversalBle.queueType = QueueType.global;
      if (!setupSucceeded) return;
      setupSucceeded = false;
      try {
        if (await UniversalBle.getConnectionState(peripheral.deviceId) !=
            BleConnectionState.connected) {
          await peripheral.reconnect();
        }
        await peripheral.reset();
      } finally {
        await peripheral.dispose();
      }
    });

    testWidgets(
      '[WIN-GATT-001] reads, writes, subscribes and uses descriptors without '
      'discovering services',
      (_) async {
        await _reconnectWithoutDiscovery(peripheral);
        await _expectOperationsWork(peripheral);
      },
      skip: defaultTargetPlatform != TargetPlatform.windows,
    );

    testWidgets(
      '[WIN-GATT-002] keeps a subscription notifying across service changes',
      (_) async {
        await peripheral.subscribe(HilUuid.notify);
        await _expectNotification(peripheral, [0x02, 0x01]);

        for (final enabled in [true, false]) {
          await peripheral.setAuxiliaryService(enabled: enabled);
          // Discovery reads the service list from the device; the
          // notification verifies the subscription survives the change.
          await _eventually(
            () async =>
                (await peripheral.discover()).any(
                  (service) => BleUuidParser.compareStrings(
                    service.uuid,
                    HilUuid.auxiliaryService,
                  ),
                ) ==
                enabled,
          );
          await _expectNotification(peripheral, [0x02, enabled ? 0x02 : 0x03]);
        }
        await peripheral.unsubscribe(HilUuid.notify);
      },
      skip: defaultTargetPlatform != TargetPlatform.windows,
    );

    testWidgets(
      '[WIN-GATT-003] works after a reconnect without discovering again',
      (_) async {
        for (var cycle = 0; cycle < 3; cycle++) {
          await _reconnectWithoutDiscovery(peripheral);
          expect(
            utf8.decode(await peripheral.read(HilUuid.read)),
            'HIL-READ-V1',
          );
        }
        await _expectOperationsWork(peripheral);
      },
      skip: defaultTargetPlatform != TargetPlatform.windows,
    );

    testWidgets(
      '[WIN-GATT-004] runs concurrent operations on one service while a '
      'subscription is active',
      (_) async {
        // Each operation looks up its own objects for the same service; none
        // may close the service the others, or the subscription, are using.
        UniversalBle.queueType = QueueType.none;
        await peripheral.subscribe(HilUuid.notify);
        for (var round = 0; round < 5; round++) {
          final value = [0x40 + round];
          await Future.wait([
            for (var i = 0; i < 4; i++)
              peripheral
                  .read(HilUuid.read)
                  .then((v) => expect(utf8.decode(v), 'HIL-READ-V1')),
            peripheral.write(HilUuid.write, value),
            peripheral.readState(),
            peripheral.readDescriptor().then(
                  (v) => expect(utf8.decode(v), 'HIL-DESCRIPTOR-V1'),
                ),
          ]);
          expect(
            await peripheral.read(HilUuid.writeMirror),
            orderedEquals(value),
          );
        }
        await _expectNotification(peripheral, [0x04, 0x01]);
        await peripheral.unsubscribe(HilUuid.notify);
      },
      skip: defaultTargetPlatform != TargetPlatform.windows,
    );

    testWidgets(
      '[WIN-GATT-005] issues writes the app does not await in call order',
      (_) async {
        // Writes that find their characteristic cached go out as they are
        // called, the others once the requests before them are out. Either
        // way the value written last is the one the peripheral keeps.
        UniversalBle.queueType = QueueType.none;
        const count = 20;
        for (final withoutResponse in [false, true]) {
          final before = await peripheral.readState();
          final writes = <Future<void>>[];
          for (var i = 0; i < count; i++) {
            writes.add(peripheral.write(
              withoutResponse ? HilUuid.writeWithoutResponse : HilUuid.write,
              [0x60, i],
              withoutResponse: withoutResponse,
            ));
            if (withoutResponse) {
              // Windows 10 drops Write Without Response commands submitted
              // closer together than this; keep them unawaited but leave the
              // stack time to drain between submissions.
              await Future<void>.delayed(const Duration(milliseconds: 50));
            }
          }
          await Future.wait(writes);
          await _eventually(
            () async {
              final state = await peripheral.readState();
              return withoutResponse
                  ? state.writesWithoutResponse -
                          before.writesWithoutResponse ==
                      count
                  : state.writesWithResponse - before.writesWithResponse ==
                      count;
            },
            timeout: const Duration(seconds: 30),
          );
          expect(
            await peripheral.read(
              withoutResponse
                  ? HilUuid.writeWithoutResponseMirror
                  : HilUuid.writeMirror,
            ),
            orderedEquals([0x60, count - 1]),
          );
        }
      },
      timeout: const Timeout(Duration(minutes: 2)),
      skip: defaultTargetPlatform != TargetPlatform.windows,
    );

    testWidgets(
      '[WIN-GATT-006] issues a burst of unawaited writes to a characteristic '
      'not looked up yet, in call order',
      (_) async {
        // The first write looks the characteristic up; the others wait for
        // their turn and find it cached, so none times out behind the lookup.
        UniversalBle.queueType = QueueType.none;
        await _reconnectWithoutDiscovery(peripheral);
        const count = 100;
        final before = await peripheral.readState();
        await Future.wait([
          for (var i = 0; i < count; i++)
            peripheral.write(
              HilUuid.write,
              [0x70, i],
              // The whole burst is slower on Windows 10; the default 10 s
              // per-call timeout only covers one request on faster hosts.
              timeout: const Duration(seconds: 45),
            ),
        ]);
        final after = await peripheral.readState();
        expect(after.writesWithResponse - before.writesWithResponse, count);
        expect(
          await peripheral.read(HilUuid.writeMirror),
          orderedEquals([0x70, count - 1]),
        );
      },
      timeout: const Timeout(Duration(minutes: 3)),
      skip: defaultTargetPlatform != TargetPlatform.windows,
    );

    testWidgets(
      '[WIN-GATT-007] subscribes to several characteristics of one service in '
      'turn, then discovers services twice',
      (_) async {
        // Windows 10 denied a request with AccessDenied once an earlier one
        // had used another characteristic of the same service (#418). On a
        // fresh connection, each request here looks up a characteristic of
        // the HIL service that no request has used yet.
        await _reconnectWithoutDiscovery(peripheral);
        await peripheral.subscribe(HilUuid.notify);
        await peripheral.subscribe(HilUuid.indicate, indicate: true);
        await peripheral.subscribe(HilUuid.multi);
        final state = await peripheral.readState();
        expect(state.notificationsEnabled, isTrue);
        expect(state.indicationsEnabled, isTrue);
        expect(state.multiNotificationsEnabled, isTrue);
        expect(utf8.decode(await peripheral.read(HilUuid.read)), 'HIL-READ-V1');

        // Discovery queries every service again while the subscriptions hold
        // their characteristics. A service denied to it would be left out of
        // the list without an error.
        for (var pass = 1; pass <= 2; pass++) {
          final hil = (await peripheral.discover()).where(
            (service) =>
                BleUuidParser.compareStrings(service.uuid, HilUuid.service),
          );
          expect(hil, hasLength(1), reason: 'discovery pass $pass');
          expect(
            hil.single.characteristics,
            hasLength(11),
            reason: 'discovery pass $pass',
          );
        }

        await _expectNotification(peripheral, [0x07, 0x01]);
        final indication = peripheral.values(HilUuid.indicate).first;
        await peripheral.requestIndication([0x07, 0x02]);
        expect(
          await indication.timeout(HilPeripheral.operationTimeout),
          orderedEquals([0x07, 0x02]),
        );
        for (final characteristic in [
          HilUuid.notify,
          HilUuid.indicate,
          HilUuid.multi,
        ]) {
          await peripheral.unsubscribe(characteristic);
        }
      },
      skip: defaultTargetPlatform != TargetPlatform.windows,
    );
  });
}

/// Disconnects and connects again through the plain API, which, unlike
/// [HilPeripheral.reconnect], does not discover services.
Future<void> _reconnectWithoutDiscovery(HilPeripheral peripheral) async {
  await UniversalBle.disconnect(peripheral.deviceId);
  await _eventually(
    () async =>
        await UniversalBle.getConnectionState(peripheral.deviceId) ==
        BleConnectionState.disconnected,
  );
  await UniversalBle.connect(
    peripheral.deviceId,
    timeout: HilPeripheral.operationTimeout,
  );
}

Future<void> _expectOperationsWork(HilPeripheral peripheral) async {
  expect(utf8.decode(await peripheral.read(HilUuid.read)), 'HIL-READ-V1');

  await peripheral.write(HilUuid.write, [0x5a, 0xa5]);
  expect(
    await peripheral.read(HilUuid.writeMirror),
    orderedEquals([0x5a, 0xa5]),
  );

  expect(utf8.decode(await peripheral.readDescriptor()), 'HIL-DESCRIPTOR-V1');
  final descriptor = Uint8List.fromList([0x01, 0x80]);
  await peripheral.writeDescriptor(descriptor);
  expect(await peripheral.readDescriptor(), orderedEquals(descriptor));

  await peripheral.subscribe(HilUuid.notify);
  await _expectNotification(peripheral, [0x01, 0x01]);
  await peripheral.unsubscribe(HilUuid.notify);
}

Future<void> _expectNotification(
  HilPeripheral peripheral,
  List<int> expected,
) async {
  final received = peripheral.values(HilUuid.notify).first;
  await peripheral.requestNotification(expected);
  expect(
    await received.timeout(HilPeripheral.operationTimeout),
    orderedEquals(expected),
  );
}

Future<void> _eventually(
  Future<bool> Function() predicate, {
  Duration timeout = HilPeripheral.operationTimeout,
}) async {
  final deadline = DateTime.now().add(timeout);
  Object? lastError;
  while (DateTime.now().isBefore(deadline)) {
    try {
      if (await predicate()) return;
    } catch (error) {
      lastError = error;
    }
    await Future<void>.delayed(const Duration(milliseconds: 100));
  }
  fail('Condition was not satisfied within $timeout'
      '${lastError == null ? '' : ': $lastError'}');
}
