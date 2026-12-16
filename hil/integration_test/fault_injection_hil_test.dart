import 'dart:async';
import 'dart:convert';
import 'dart:math';

import 'package:flutter/foundation.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:integration_test/integration_test.dart';
import 'package:universal_ble/universal_ble.dart';
import 'package:universal_ble_hil/src/hil_peripheral.dart';

abstract final class _FaultGroup {
  static const connection = 'connection-discovery';
  static const gatt = 'gatt-operations';
  static const delivery = 'notifications-indications';
  static const mtu = 'mtu-resources';
  static const timing = 'timing-sweeps';
}

void main() {
  IntegrationTestWidgetsFlutterBinding.ensureInitialized();

  group('UniversalBle fault insertion tests', () {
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
      if (setupSucceeded) {
        setupSucceeded = false;
        try {
          await peripheral.dispose();
        } catch (_) {
          // A fault scenario may deliberately leave the peripheral offline.
        }
      }
    });

    group('[${_FaultGroup.connection}] advertising and scanning', () {
      testWidgets(
        '[FIT-ADV-001] discovers a peripheral that starts advertising after the scan begins',
        (_) async {
          const pause = Duration(seconds: 4);
          final clock = Stopwatch()..start();
          await peripheral.pauseAdvertising(pause);
          await _leaveForScan(peripheral);
          final seen = await _scanFixture(peripheral, clock,
              until: pause + const Duration(seconds: 6));

          expect(seen, isNotEmpty, reason: 'found once it advertised again');
          expect(seen.first.at, greaterThan(pause - _scanSlack),
              reason: 'nothing reported while the fixture was silent');
        },
        timeout: const Timeout(Duration(minutes: 1)),
      );
      testWidgets(
        '[FIT-ADV-002] stops scanning cleanly when advertising disappears during a scan',
        (_) async {
          final clock = Stopwatch()..start();
          await peripheral.pauseAdvertising(_gap, after: _gapStart);
          await _leaveForScan(peripheral);
          // Stop inside the gap, while nothing is arriving.
          final seen = await _scanFixture(peripheral, clock,
              until: _gapStart + _gap ~/ 2);

          expect(seen.where((result) => result.at < _gapStart), isNotEmpty);
          expect(seen.where((result) => result.at > _gapStart + _scanSlack),
              isEmpty,
              reason: 'nothing reported after the fixture went silent');
          expect(await UniversalBle.isScanning(), isFalse);
        },
        timeout: const Timeout(Duration(minutes: 1)),
      );
      testWidgets(
        '[FIT-ADV-003] rediscovers the peripheral after advertising stops and restarts',
        (_) async {
          final clock = Stopwatch()..start();
          await peripheral.pauseAdvertising(_gap, after: _gapStart);
          await _leaveForScan(peripheral);
          final seen = await _scanFixture(peripheral, clock,
              until: _gapStart + _gap + const Duration(seconds: 4));

          _expectGap(seen, _gapStart, _gap);
        },
        timeout: const Timeout(Duration(minutes: 1)),
      );
      testWidgets(
        '[FIT-ADV-004] reports changed manufacturer data after an advertising restart',
        (_) async {
          const extra = [0xa1, 0xb2, 0xc3, 0xd4];
          await _leaveForScan(peripheral);
          final before = await _scanFixture(peripheral, Stopwatch()..start(),
              until: _shortScan);
          expect(before, isNotEmpty);
          expect(_fixturePayload(before.last.device),
              HilAdvertising.payloadPrefix);

          await peripheral.reconnect();
          await peripheral.setAdvertisingProfile(0, extra: extra);
          await _leaveForScan(peripheral);
          final after = await _scanFixture(peripheral, Stopwatch()..start(),
              until: _shortScan);

          expect(after, isNotEmpty);
          // A new scan starts from what this one receives, not the last one.
          for (final result in after) {
            expect(_fixturePayload(result.device),
                [...HilAdvertising.payloadPrefix, ...extra]);
          }
        },
        timeout: const Timeout(Duration(minutes: 1)),
      );
      testWidgets(
        '[FIT-ADV-005] reports a changed local name after an advertising restart',
        (_) async {
          await peripheral.setAdvertisingProfile(HilAdvertising.otherName);
          await _leaveForScan(peripheral);
          final seen = await _scanFixture(peripheral, Stopwatch()..start(),
              until: _shortScan,
              filter: ScanFilter(
                  withNamePrefix: const [HilAdvertising.alternateName]));

          expect(seen, isNotEmpty,
              reason: 'the name filter matches the advertised name');
          final named = seen.where((result) => _hasName(result.device));
          expect(named, isNotEmpty);
          for (final result in named) {
            expect(result.device.name, HilAdvertising.alternateName);
          }
        },
        timeout: const Timeout(Duration(minutes: 1)),
      );
      testWidgets(
        '[FIT-ADV-006] filters out an advertising profile with a nonmatching service UUID',
        (_) async {
          await peripheral.setAdvertisingProfile(HilAdvertising.otherService);
          await _leaveForScan(peripheral);
          final filtered = await _scanFixture(peripheral, Stopwatch()..start(),
              until: _shortScan,
              filter: ScanFilter(withServices: const [HilUuid.service]));
          final unfiltered = await _scanFixture(
              peripheral, Stopwatch()..start(),
              until: _shortScan);

          expect(filtered, isEmpty);
          expect(unfiltered, isNotEmpty, reason: 'the fixture was advertising');
          expect(
              unfiltered.last.device.services,
              allOf(anyElement(_matchesUuid(HilAdvertising.alternateService)),
                  isNot(anyElement(_matchesUuid(HilUuid.service)))));
        },
        timeout: const Timeout(Duration(minutes: 1)),
      );
      testWidgets(
        '[FIT-ADV-007] accepts the fixture after it restores the matching service UUID',
        (_) async {
          final filter = ScanFilter(withServices: const [HilUuid.service]);
          await peripheral.setAdvertisingProfile(HilAdvertising.otherService);
          await _leaveForScan(peripheral);
          expect(
              await _scanFixture(peripheral, Stopwatch()..start(),
                  until: _shortScan, filter: filter),
              isEmpty);

          await peripheral.reconnect();
          await peripheral.setAdvertisingProfile(0);
          await _leaveForScan(peripheral);
          final seen = await _scanFixture(peripheral, Stopwatch()..start(),
              until: _shortScan, filter: filter);

          expect(seen, isNotEmpty);
          expect(seen.last.device.services,
              anyElement(_matchesUuid(HilUuid.service)));
        },
        timeout: const Timeout(Duration(minutes: 1)),
      );
      testWidgets(
        '[FIT-ADV-008] tolerates repeated advertising start and stop cycles',
        (_) async {
          const gapStart = _gapStart;
          const gap = Duration(milliseconds: 1500);
          for (var round = 0; round < 3; round++) {
            if (round > 0) await peripheral.reconnect();
            final clock = Stopwatch()..start();
            await peripheral.pauseAdvertising(gap, after: gapStart);
            await _leaveForScan(peripheral);
            final seen = await _scanFixture(peripheral, clock,
                until: gapStart + gap + const Duration(seconds: 5));
            _expectGap(seen, gapStart, gap, reason: 'round ${round + 1}');
            expect(await UniversalBle.isScanning(), isFalse);
          }
        },
        timeout: const Timeout(Duration(minutes: 2)),
      );
      testWidgets(
        '[FIT-ADV-009] reports advertising data that changes during a scan, '
        'merged with the scan response',
        (_) async {
          await peripheral.setAdvertisingProfile(HilAdvertising.counter);
          await _leaveForScan(peripheral);
          final seen = await _scanFixture(peripheral, Stopwatch()..start(),
              until: const Duration(seconds: 8));

          // The fixture raises the counter every 200 ms. Windows reports a
          // device about once a second, whatever its advertising interval.
          final counters = [
            for (final result in seen)
              _counter(_fixturePayload(result.device)),
          ];
          debugPrint('FIT-ADV-009: ${seen.length} results, counters '
              '${counters.toSet().length} distinct');
          expect(counters.toSet().length, greaterThanOrEqualTo(4),
              reason: 'a changed advertisement is reported');
          for (var i = 1; i < counters.length; i++) {
            expect(counters[i], greaterThanOrEqualTo(counters[i - 1]),
                reason: 'an older advertisement replaced a newer one');
          }
          // The name comes only in the scan response; once known, every
          // later advertisement is reported with it.
          final firstNamed =
              seen.indexWhere((result) => _hasName(result.device));
          expect(firstNamed, isNot(-1));
          for (final result in seen.skip(firstNamed)) {
            expect(result.device.name, HilPeripheral.deviceName);
          }
        },
        timeout: const Timeout(Duration(minutes: 1)),
      );
      testWidgets(
        '[FIT-ADV-010] reports the name Windows keeps for a device that '
        'advertises none',
        (_) async {
          // The host has connected to the fixture, so Windows knows its name.
          // As on Android and Apple, a device advertising no name is reported
          // with that name, and a name filter matches it by that name.
          await peripheral.setAdvertisingProfile(HilAdvertising.noName);
          await _leaveForScan(peripheral);
          final seen = await _scanFixture(peripheral, Stopwatch()..start(),
              until: _shortScan);
          final byName = await _scanFixture(peripheral, Stopwatch()..start(),
              until: _shortScan,
              filter: ScanFilter(
                  withNamePrefix: const [HilPeripheral.deviceName]));

          expect(seen, isNotEmpty, reason: 'the fixture was advertising');
          final named = seen.where((result) => _hasName(result.device));
          expect(named, isNotEmpty, reason: 'the kept name is reported');
          for (final result in named) {
            expect(result.device.name, HilPeripheral.deviceName);
          }
          // Once known, the name stays on every later result.
          final firstNamed =
              seen.indexWhere((result) => _hasName(result.device));
          expect(seen.skip(firstNamed).every((r) => _hasName(r.device)),
              isTrue);
          expect(byName, isNotEmpty, reason: 'the name filter matches it');
        },
        timeout: const Timeout(Duration(minutes: 1)),
        skip: defaultTargetPlatform != TargetPlatform.windows,
      );
    });

    group('[${_FaultGroup.connection}] connection establishment and teardown',
        () {
      _pending(
        '[FIT-CONN-001] fails within the deadline when advertising stops before connection',
      );
      testWidgets(
        '[FIT-CONN-002] reports one disconnect when the peripheral disconnects immediately after connecting',
        (_) async {
          final events = <bool>[];
          final subscription = peripheral.connections.listen(events.add);
          addTearDown(subscription.cancel);

          await _requestImmediateDisconnect(peripheral);
          await Future<void>.delayed(const Duration(milliseconds: 500));

          expect(events.where((connected) => !connected), hasLength(1));
        },
      );
      testWidgets(
        '[FIT-CONN-003] reconnects after an immediate peripheral disconnect',
        (_) async {
          await _requestImmediateDisconnect(peripheral);

          await peripheral.reconnect();

          expect(
            await UniversalBle.getConnectionState(peripheral.deviceId),
            BleConnectionState.connected,
          );
          expect(
            utf8.decode(await peripheral.read(HilUuid.read)),
            'HIL-READ-V1',
          );
        },
        timeout: const Timeout(Duration(minutes: 2)),
      );
      _pending(
        '[FIT-CONN-004] recovers when the peripheral reboots immediately after connecting',
      );
      _pending(
        '[FIT-CONN-005] ignores completion from a superseded connection attempt',
      );
      testWidgets(
        '[FIT-CONN-006] prevents a superseded connection from tearing down its replacement',
        (_) async {
          await _requestImmediateDisconnect(peripheral);
          UniversalBle.queueType = QueueType.none;
          final events = <bool>[];
          final subscription = peripheral.connections.listen(events.add);
          addTearDown(subscription.cancel);

          await Future.wait([
            UniversalBle.connect(
              peripheral.deviceId,
              timeout: HilPeripheral.connectTimeout,
            ),
            UniversalBle.connect(
              peripheral.deviceId,
              timeout: HilPeripheral.connectTimeout,
            ),
          ]);
          await Future<void>.delayed(const Duration(seconds: 1));

          _expectOneConnectionWithNoLaterDisconnect(events);
          expect(
            utf8.decode(await peripheral.read(HilUuid.read)),
            'HIL-READ-V1',
          );
        },
        timeout: const Timeout(Duration(minutes: 2)),
        skip: defaultTargetPlatform != TargetPlatform.windows,
      );
      testWidgets(
        '[FIT-CONN-007] handles a host disconnect racing a peripheral disconnect',
        (_) async {
          final events = <bool>[];
          final subscription = peripheral.connections.listen(events.add);
          addTearDown(subscription.cancel);

          var attempted = 0;
          var hostFirst = 0;
          var peripheralFirst = 0;
          // The peripheral deadline starts when the fixture accepts the plan.
          // Sweep host teardown before, around, and after that deadline. These
          // are fault offsets, not an ACK grace period. Counters prove that
          // the peripheral plan executed or was cancelled. Event ordering
          // proves which side began teardown first; WinRT may retain the
          // physical link after the application's disconnect returns.
          for (final hostDelayMs in [0, 100, 250, 500]) {
            await peripheral.reset();
            events.clear();
            final disconnected = peripheral.connections
                .firstWhere((connected) => !connected)
                .timeout(HilPeripheral.operationTimeout);
            final disconnectResult = _captureResult(disconnected);
            final clock = Stopwatch()..start();
            debugPrint('FIT-CONN-007 hostDelayMs=$hostDelayMs arming');
            final armResult = await _captureResult(peripheral.requestDisconnect(
              const Duration(milliseconds: 250),
            ));
            if (armResult is _AsyncFailure) {
              if (peripheral.usesWiredControl) {
                Error.throwWithStackTrace(
                    armResult.error, armResult.stackTrace);
              }
              expect(armResult.error, isA<UniversalBleException>());
            }
            debugPrint(
                'FIT-CONN-007 armCompletedMs=${clock.elapsedMilliseconds}');
            await Future<void>.delayed(Duration(milliseconds: hostDelayMs));
            if (events.contains(false)) {
              peripheralFirst++;
            } else {
              hostFirst++;
            }
            debugPrint(
                'FIT-CONN-007 hostDisconnectMs=${clock.elapsedMilliseconds}');
            await UniversalBle.disconnect(
              peripheral.deviceId,
              timeout: HilPeripheral.operationTimeout,
            );
            debugPrint(
                'FIT-CONN-007 hostCompletedMs=${clock.elapsedMilliseconds}');
            expect(await disconnectResult, isFalse);
            expect(events, isNotEmpty);
            expect(events.last, isFalse);
            debugPrint('FIT-CONN-007 reconnecting');
            await peripheral.reconnect();
            final telemetry = await peripheral.readTelemetry();
            expect(telemetry.disconnectTimersArmed, 1);
            expect(
                telemetry.disconnectTimersAttempted +
                    telemetry.disconnectTimersCancelled,
                1);
            expect(telemetry.physicalDisconnects, 1);
            attempted += telemetry.disconnectTimersAttempted;
            debugPrint('FIT-CONN-007 hostDelayMs=$hostDelayMs '
                'attempted=${telemetry.disconnectTimersAttempted} '
                'cancelled=${telemetry.disconnectTimersCancelled}');
            events.clear();
            // Observe beyond the original timer deadline to catch old work
            // disconnecting the replacement link. This is an assertion window.
            await Future<void>.delayed(const Duration(milliseconds: 300));
            expect(events.where((connected) => !connected), isEmpty);
            await _verifyRecovery(peripheral);
          }
          expect(attempted, greaterThan(0),
              reason: 'The peripheral disconnect must actually execute');
          expect(hostFirst, greaterThan(0),
              reason: 'Host teardown must start before the peripheral event');
          expect(peripheralFirst, greaterThan(0),
              reason: 'Peripheral teardown must also precede a host request');
        },
        timeout: const Timeout(Duration(minutes: 2)),
        skip: defaultTargetPlatform == TargetPlatform.android,
      );
      _pending(
        '[FIT-CONN-008] handles two concurrent connect requests without duplicate connected events',
      );
      testWidgets(
        '[FIT-CONN-009] reconnects immediately after a reported link loss',
        (_) async {
          UniversalBle.queueType = QueueType.none;
          final clock = Stopwatch()..start();
          var delayMs = 0;
          void trace(String message) => debugPrintSynchronously(
                'FIT-CONN-009 +${clock.elapsedMilliseconds}ms '
                'delayMs=$delayMs fixture=${peripheral.deviceId} $message',
              );
          final subscription =
              UniversalBle.connectionChangeStream(peripheral.deviceId)
                  .listen((event) => trace('event $event'));
          addTearDown(subscription.cancel);

          // The fixture ACK is not evidence that the link is down.
          // Start at the host's disconnect event, without waiting for a
          // settling period or retrying a failed connection or read.
          for (final delay in <Duration>[
            Duration.zero,
            const Duration(milliseconds: 1),
            const Duration(milliseconds: 5),
            const Duration(milliseconds: 10),
            const Duration(milliseconds: 25),
          ]) {
            delayMs = delay.inMilliseconds;
            await _requestDisconnectAndWait(
              peripheral,
              Duration.zero,
              trace: trace,
              afterDisconnect: () async {
                if (delay > Duration.zero) await Future<void>.delayed(delay);

                trace('connect begin; queue=none, no retries');
                await UniversalBle.connect(
                  peripheral.deviceId,
                  timeout: HilPeripheral.connectTimeout,
                );
                trace('connect returned; immediate read begin');
                final value = utf8.decode(await peripheral.read(HilUuid.read));
                trace('read returned: $value');
                expect(
                  value,
                  'HIL-READ-V1',
                  reason:
                      'Reconnect delay after link loss: ${delay.inMilliseconds} ms',
                );
              },
            );
          }
        },
        timeout: const Timeout(Duration(minutes: 3)),
        skip: defaultTargetPlatform != TargetPlatform.windows,
      );
      testWidgets(
        '[FIT-CONN-010] reconnects after repeated peripheral disconnect cycles',
        (_) async {
          const cycles = 5;
          for (var cycle = 0; cycle < cycles; cycle++) {
            await _requestImmediateDisconnect(peripheral);
            await peripheral.reconnect();
            expect(
              (await peripheral.readState()).contractRevision,
              HilPeripheral.contractRevision,
            );
          }
        },
        timeout: const Timeout(Duration(minutes: 3)),
      );
      _pending(
        '[FIT-CONN-011] reconnects after repeated peripheral reboot cycles',
      );
      _pending(
        '[FIT-CONN-012] remains usable after a connection timeout followed by a successful connection',
      );
      // Android's BLE stack can emit transitional disconnect events during
      // rapid reconnection (e.g. when the old connection cleanup races with
      // the new connection establishment). This test asserts a strict
      // alternating disconnect/connect event order that only holds on
      // platforms whose BLE stacks do not produce such transient events
      // (Windows via WinRT).
      testWidgets(
        '[FIT-CONN-013] emits connection events in order during rapid disconnect and reconnect cycles',
        (_) async {
          const cycles = 5;
          final events = <bool>[];
          final clock = Stopwatch()..start();
          var currentCycle = 0;
          void trace(String message) => debugPrintSynchronously(
                'FIT-CONN-013 +${clock.elapsedMilliseconds}ms '
                'cycle=$currentCycle fixture=${peripheral.deviceId} $message',
              );
          final subscription =
              UniversalBle.connectionChangeStream(peripheral.deviceId).listen(
            (event) {
              events.add(event.isConnected);
              trace('event #${events.length}: $event');
            },
          );
          addTearDown(subscription.cancel);

          for (var cycle = 0; cycle < cycles; cycle++) {
            currentCycle = cycle + 1;
            await _requestDisconnectAndWait(
              peripheral,
              Duration.zero,
              trace: trace,
            );
            trace('reconnect begin');
            await peripheral.reconnect(trace: trace);
            await _waitUntil(
              () async =>
                  events.where((connected) => connected).length >= cycle + 1,
            );
            trace('cycle complete; events=$events');
          }
          await Future<void>.delayed(const Duration(milliseconds: 300));
          trace('final event order=$events');

          expect(
            events,
            orderedEquals(
              List<bool>.generate(cycles * 2, (index) => index.isOdd),
            ),
          );
        },
        timeout: const Timeout(Duration(minutes: 3)),
        skip: defaultTargetPlatform == TargetPlatform.android,
      );
      _pending(
        '[FIT-CONN-014] does not emit a stale connection failure after a newer connection succeeds',
      );
      testWidgets(
        '[FIT-CONN-015] survives repeated immediate connections after discovery',
        (_) async {
          const cycles = int.fromEnvironment(
            'HIL_COLD_CONNECT_CYCLES',
            defaultValue: 20,
          );

          for (var cycle = 0; cycle < cycles; cycle++) {
            try {
              await UniversalBle.disconnect(
                peripheral.deviceId,
                timeout: HilPeripheral.operationTimeout,
              );
              final discovered = await _discoverHilPeripheral(peripheral);

              // Connect immediately after discovery. Do not use
              // HilPeripheral.reconnect(), because its retry loop would hide a
              // failed first connection attempt.
              await UniversalBle.connect(
                discovered.deviceId,
                timeout: HilPeripheral.connectTimeout,
              );

              final services = await UniversalBle.discoverServices(
                discovered.deviceId,
                withDescriptors: false,
                timeout: HilPeripheral.operationTimeout,
              );
              expect(
                services.map((service) => service.uuid),
                anyElement(_isHilService),
                reason: 'HIL service missing after cold-connect cycle '
                    '${cycle + 1}/$cycles',
              );
              expect(
                utf8.decode(
                  await UniversalBle.read(
                    discovered.deviceId,
                    HilUuid.service,
                    HilUuid.read,
                    timeout: HilPeripheral.operationTimeout,
                  ),
                ),
                'HIL-READ-V1',
                reason: 'GATT read failed after cold-connect cycle '
                    '${cycle + 1}/$cycles',
              );
            } catch (error, stackTrace) {
              Error.throwWithStackTrace(
                StateError(
                  'Cold-connect cycle ${cycle + 1}/$cycles failed: $error',
                ),
                stackTrace,
              );
            }
          }
        },
        timeout: const Timeout(Duration(minutes: 5)),
        skip: defaultTargetPlatform != TargetPlatform.windows,
      );
    });

    group(
        '[${_FaultGroup.connection}] service discovery and GATT database changes',
        () {
      _pending(
        '[FIT-DISC-001] fails safely when the peripheral disconnects during service discovery',
      );
      _pending(
        '[FIT-DISC-002] recovers when the peripheral reboots during service discovery',
      );
      _pending(
        '[FIT-DISC-003] rediscovers services after the fixture boots with an alternate GATT profile',
      );
      _pending(
        '[FIT-DISC-004] does not reuse a removed characteristic after reconnect',
      );
      _pending(
        '[FIT-DISC-005] observes changed characteristic properties after reconnect',
      );
      _pending(
        '[FIT-DISC-006] observes a newly added descriptor after reconnect',
      );
      testWidgets(
        '[FIT-DISC-007] reports services added and removed while connected',
        (_) async {
          // Discovery reads the service list from the device, so no reconnect
          // is needed to see the change. Subscription refresh across Service
          // Changed is covered by FIT-DISC-008 through FIT-DISC-011.
          expect(
            await _hasService(peripheral, HilUuid.auxiliaryService),
            isFalse,
          );

          await peripheral.setAuxiliaryService(enabled: true);
          await _waitUntil(
            () => _hasService(peripheral, HilUuid.auxiliaryService),
          );
          expect(
            utf8.decode(
              await UniversalBle.read(
                peripheral.deviceId,
                HilUuid.auxiliaryService,
                HilUuid.auxiliaryRead,
                timeout: HilPeripheral.operationTimeout,
              ),
            ),
            'AUXILIARY-V1',
          );

          await peripheral.setAuxiliaryService(enabled: false);
          await _waitUntil(
            () async =>
                !await _hasService(peripheral, HilUuid.auxiliaryService),
          );
          await expectLater(
            UniversalBle.read(
              peripheral.deviceId,
              HilUuid.auxiliaryService,
              HilUuid.auxiliaryRead,
              timeout: HilPeripheral.operationTimeout,
            ),
            throwsA(isA<UniversalBleException>()),
          );
        },
      );
      testWidgets(
        '[FIT-DISC-008] preserves an active subscription across Service Changed',
        (_) async {
          await peripheral.subscribe(HilUuid.notify);

          var received = peripheral.values(HilUuid.notify).first;
          await peripheral.requestNotification([0x80]);
          expect(await received.timeout(HilPeripheral.operationTimeout), [
            0x80,
          ]);

          await peripheral.setAuxiliaryService(enabled: true);
          await _waitUntil(
            () => _hasService(peripheral, HilUuid.auxiliaryService),
          );

          received = peripheral.values(HilUuid.notify).first;
          await peripheral.requestNotification([0x81]);
          expect(await received.timeout(HilPeripheral.operationTimeout), [
            0x81,
          ]);

          await peripheral.setAuxiliaryService(enabled: false);
          await _waitUntil(
            () async =>
                !await _hasService(peripheral, HilUuid.auxiliaryService),
          );

          received = peripheral.values(HilUuid.notify).first;
          await peripheral.requestNotification([0x82]);
          expect(await received.timeout(HilPeripheral.operationTimeout), [
            0x82,
          ]);
        },
      );
      testWidgets(
        '[FIT-DISC-009] defers Service Changed cleanup until an active read completes',
        (_) async {
          await peripheral.armReadFault(delay: const Duration(seconds: 2));
          await peripheral.scheduleAuxiliaryService(
            enabled: true,
            delay: const Duration(milliseconds: 100),
          );

          expect(
            utf8.decode(await peripheral.read(HilUuid.read)),
            'HIL-READ-V1',
          );
          await _waitUntil(
            () => _hasService(peripheral, HilUuid.auxiliaryService),
          );
          expect(
            utf8.decode(await peripheral.read(HilUuid.read)),
            'HIL-READ-V1',
          );
        },
      );
      testWidgets(
        '[FIT-DISC-010] defers Service Changed cleanup until an active write completes',
        (_) async {
          await peripheral.armWriteFault(delay: const Duration(seconds: 2));
          await peripheral.scheduleAuxiliaryService(
            enabled: true,
            delay: const Duration(milliseconds: 100),
          );

          await peripheral.write(HilUuid.write, [0x91]);
          await _waitUntil(
            () => _hasService(peripheral, HilUuid.auxiliaryService),
          );
          expect(await peripheral.read(HilUuid.writeMirror), [0x91]);
        },
      );
      testWidgets(
        '[FIT-DISC-011] retries Service Changed after an overlapping CCC operation',
        (_) async {
          UniversalBle.queueType = QueueType.none;
          await peripheral.armCccDelay(const Duration(seconds: 2));
          await peripheral.scheduleAuxiliaryService(
            enabled: true,
            delay: const Duration(milliseconds: 100),
          );

          await peripheral.subscribe(HilUuid.notify);
          UniversalBle.queueType = QueueType.global;
          await _waitUntil(
            () => _hasService(peripheral, HilUuid.auxiliaryService),
          );
          final received = peripheral.values(HilUuid.notify).first;
          await peripheral.requestNotification([0x92]);
          expect(await received.timeout(HilPeripheral.operationTimeout), [
            0x92,
          ]);
        },
        skip: kIsWeb,
      );
      _pending('[FIT-DISC-012] handles a large vanilla GATT service table');
      _pending(
        '[FIT-DISC-013] remains usable after one service discovery returns an ATT error',
      );
      _pending(
        '[FIT-DISC-014] ignores discovery completion from a superseded connection',
      );
    });

    group('[${_FaultGroup.gatt}] read faults', () {
      testWidgets(
        '[FIT-READ-001] reports an ATT read error without disconnecting',
        (_) async {
          await peripheral.armReadFault(attError: 0x0e);
          await expectLater(
            peripheral.read(HilUuid.read),
            throwsA(isA<UniversalBleException>()),
          );

          expect(
            await UniversalBle.getConnectionState(peripheral.deviceId),
            BleConnectionState.connected,
          );
          expect(
            utf8.decode(await peripheral.read(HilUuid.read)),
            'HIL-READ-V1',
          );
        },
      );
      _pending(
        '[FIT-READ-002] reports an insufficient authentication read error',
      );
      _pending(
        '[FIT-READ-003] reports an insufficient authorization read error',
      );
      _pending('[FIT-READ-004] reports an invalid offset during a long read');
      testWidgets('[FIT-READ-005] returns an empty characteristic value', (
        _,
      ) async {
        await peripheral.setReadValue(const []);
        expect(await peripheral.read(HilUuid.read), isEmpty);
      });
      testWidgets('[FIT-READ-006] returns values at ATT payload boundaries', (
        _,
      ) async {
        for (final size in [1, 20, 22, 23, 64, 128, 244]) {
          final expected = List<int>.generate(size, (index) => index & 0xff);
          await peripheral.setReadValue(expected);
          expect(await peripheral.read(HilUuid.read), orderedEquals(expected));
        }
      });
      testWidgets(
        '[FIT-READ-007] times out a deliberately blocked read callback',
        (_) async {
          await peripheral.armReadFault(delay: const Duration(seconds: 11));
          final stopwatch = Stopwatch()..start();
          await expectLater(
            peripheral.read(HilUuid.read),
            throwsA(isA<TimeoutException>()),
          );
          stopwatch.stop();
          expect(
            stopwatch.elapsed,
            allOf(
              greaterThanOrEqualTo(const Duration(seconds: 9)),
              lessThan(const Duration(seconds: 12)),
            ),
          );
          await Future<void>.delayed(const Duration(seconds: 2));

          expect(
            utf8.decode(await peripheral.read(HilUuid.read)),
            'HIL-READ-V1',
          );
        },
        timeout: const Timeout(Duration(minutes: 1)),
      );
      testWidgets(
        '[FIT-READ-008] fails safely when the peripheral disconnects before the read callback returns',
        (_) async {
          await peripheral.armReadFault(
            delay: const Duration(seconds: 1),
            disconnectAfter: const Duration(milliseconds: 50),
          );
          await expectLater(peripheral.read(HilUuid.read), throwsA(anything));
          await _waitForDisconnect(peripheral);

          await peripheral.reconnect();
          expect(
            utf8.decode(await peripheral.read(HilUuid.read)),
            'HIL-READ-V1',
          );
        },
        timeout: const Timeout(Duration(minutes: 2)),
      );
      _pending(
        '[FIT-READ-009] fails safely when the peripheral reboots during a read',
      );
      testWidgets(
        '[FIT-READ-010] ignores a read completion from a previous connection',
        (_) async {
          UniversalBle.queueType = QueueType.none;
          await peripheral.armReadFault(
            delay: const Duration(seconds: 5),
            disconnectAfter: const Duration(milliseconds: 50),
          );
          final oldRead = _captureResult(peripheral.read(HilUuid.read));
          await _waitForDisconnect(peripheral);

          final events = <bool>[];
          final subscription = peripheral.connections.listen(events.add);
          addTearDown(subscription.cancel);
          await peripheral.reconnect();
          expect(await oldRead, isA<_AsyncFailure>());
          await Future<void>.delayed(const Duration(milliseconds: 300));

          _expectOneConnectionWithNoLaterDisconnect(events);
          expect(
            utf8.decode(await peripheral.read(HilUuid.read)),
            'HIL-READ-V1',
          );
        },
        timeout: const Timeout(Duration(minutes: 2)),
        skip: defaultTargetPlatform != TargetPlatform.windows,
      );
      // Android serializes GATT operations at the platform level and rejects
      // concurrent reads on the same device. This test disables app-layer
      // queueing (QueueType.none) to exercise concurrent platform-native
      // operations, which only works on platforms whose BLE stacks support
      // concurrent GATT transactions (Windows via WinRT).
      testWidgets(
        '[FIT-READ-011] completes concurrent reads on different characteristics independently',
        (_) async {
          UniversalBle.queueType = QueueType.none;
          final values = await Future.wait([
            peripheral.read(HilUuid.read),
            peripheral.read(HilUuid.state),
            peripheral.read(HilUuid.writeMirror),
          ]);

          expect(utf8.decode(values[0]), 'HIL-READ-V1');
          expect(
            HilState.fromBytes(values[1]).contractRevision,
            HilPeripheral.contractRevision,
          );
          expect(values[2], isEmpty);
        },
        skip: defaultTargetPlatform == TargetPlatform.android,
      );
      _pending(
        '[FIT-READ-012] recovers with a successful read after every injected read failure',
      );
    });

    group('[${_FaultGroup.gatt}] write-with-response faults', () {
      testWidgets(
        '[FIT-WRITE-001] reports an ATT write error without disconnecting',
        (_) async {
          await peripheral.armWriteFault(attError: 0x0e);
          await expectLater(
            peripheral.write(HilUuid.write, [0x01]),
            throwsA(isA<UniversalBleException>()),
          );

          expect(
            await UniversalBle.getConnectionState(peripheral.deviceId),
            BleConnectionState.connected,
          );
          await peripheral.write(HilUuid.write, [0x02]);
          expect(await peripheral.read(HilUuid.writeMirror), [0x02]);
        },
      );
      _pending(
        '[FIT-WRITE-002] reports an insufficient authentication write error',
      );
      _pending(
        '[FIT-WRITE-003] reports an insufficient authorization write error',
      );
      _pending('[FIT-WRITE-004] reports an invalid offset during a long write');
      _pending('[FIT-WRITE-005] reports an invalid attribute length');
      testWidgets(
        '[FIT-WRITE-006] times out a deliberately blocked write callback',
        (_) async {
          await peripheral.armWriteFault(delay: const Duration(seconds: 11));
          final stopwatch = Stopwatch()..start();
          await expectLater(
            peripheral.write(HilUuid.write, [0x06]),
            throwsA(isA<TimeoutException>()),
          );
          stopwatch.stop();
          expect(
            stopwatch.elapsed,
            allOf(
              greaterThanOrEqualTo(const Duration(seconds: 9)),
              lessThan(const Duration(seconds: 12)),
            ),
          );
          await Future<void>.delayed(const Duration(seconds: 2));

          await peripheral.write(HilUuid.write, [0x60]);
          expect(await peripheral.read(HilUuid.writeMirror), [0x60]);
        },
        timeout: const Timeout(Duration(minutes: 1)),
      );
      testWidgets(
        '[FIT-WRITE-007] fails safely when the peripheral disconnects before acknowledging a write',
        (_) async {
          await peripheral.armWriteFault(
            delay: const Duration(seconds: 1),
            disconnectAfter: const Duration(milliseconds: 50),
          );
          await expectLater(
            peripheral.write(HilUuid.write, [0x07]),
            throwsA(anything),
          );
          await _waitForDisconnect(peripheral);

          await peripheral.reconnect();
          await peripheral.write(HilUuid.write, [0x70]);
          expect(await peripheral.read(HilUuid.writeMirror), [0x70]);
        },
        timeout: const Timeout(Duration(minutes: 2)),
      );
      _pending(
        '[FIT-WRITE-008] defines the result when the peripheral disconnects after accepting a write',
      );
      _pending(
        '[FIT-WRITE-009] fails safely when the peripheral reboots during a write',
      );
      testWidgets(
        '[FIT-WRITE-010] ignores a write completion from a previous connection',
        (_) async {
          UniversalBle.queueType = QueueType.none;
          await peripheral.armWriteFault(
            delay: const Duration(seconds: 5),
            disconnectAfter: const Duration(milliseconds: 50),
          );
          final oldWrite = _captureResult(
            peripheral.write(HilUuid.write, [0x10]),
          );
          await _waitForDisconnect(peripheral);

          final events = <bool>[];
          final subscription = peripheral.connections.listen(events.add);
          addTearDown(subscription.cancel);
          await peripheral.reconnect();
          expect(await oldWrite, isA<_AsyncFailure>());
          await Future<void>.delayed(const Duration(milliseconds: 300));

          _expectOneConnectionWithNoLaterDisconnect(events);
          await peripheral.write(HilUuid.write, [0x11]);
          expect(await peripheral.read(HilUuid.writeMirror), [0x11]);
        },
        timeout: const Timeout(Duration(minutes: 2)),
        skip: defaultTargetPlatform != TargetPlatform.windows,
      );
      _pending(
        '[FIT-WRITE-011] completes concurrent writes to different characteristics independently',
      );
      _pending(
        '[FIT-WRITE-012] recovers with a verified mirrored write after every injected write failure',
      );
    });

    group('[${_FaultGroup.gatt}] write-without-response faults', () {
      _pending(
        '[FIT-WNR-001] remains connected when the peripheral rejects a command write',
      );
      _pending(
        '[FIT-WNR-002] detects through the firmware journal that a command write was not accepted',
      );
      _pending(
        '[FIT-WNR-003] handles peripheral disconnect immediately after a command write',
      );
      _pending(
        '[FIT-WNR-004] handles peripheral reboot during a stream of command writes',
      );
      _pending(
        '[FIT-WNR-005] applies backpressure during a sustained command-write burst',
      );
      _pending(
        '[FIT-WNR-006] preserves accepted command-write ordering under load',
      );
      _pending(
        '[FIT-WNR-007] reconnects and writes successfully after command-write buffer exhaustion',
      );
    });

    group('[${_FaultGroup.gatt}] descriptor faults', () {
      testWidgets(
        '[FIT-DESC-001] reports an ATT descriptor read error and recovers',
        (_) async {
          await peripheral.armDescriptorReadFault(attError: 0x0e);
          await expectLater(
            peripheral.readDescriptor(),
            throwsA(isA<UniversalBleException>()),
          );

          expect(
            utf8.decode(await peripheral.readDescriptor()),
            'HIL-DESCRIPTOR-V1',
          );
        },
      );

      testWidgets(
        '[FIT-DESC-002] reports an ATT descriptor write error and recovers',
        (_) async {
          await peripheral.armDescriptorWriteFault(attError: 0x0e);
          await expectLater(
            peripheral.writeDescriptor([0x21]),
            throwsA(isA<UniversalBleException>()),
          );

          await peripheral.writeDescriptor([0x22]);
          expect(await peripheral.readDescriptor(), [0x22]);
        },
      );

      testWidgets(
        '[FIT-DESC-003] fails safely when the peripheral disconnects during a descriptor read',
        (_) async {
          await peripheral.armDescriptorReadFault(
            delay: const Duration(seconds: 1),
            disconnectAfter: const Duration(milliseconds: 50),
          );
          await expectLater(peripheral.readDescriptor(), throwsA(anything));
          await _waitForDisconnect(peripheral);

          await peripheral.reconnect();
          expect(
            utf8.decode(await peripheral.readDescriptor()),
            'HIL-DESCRIPTOR-V1',
          );
        },
        timeout: const Timeout(Duration(minutes: 2)),
      );

      testWidgets(
        '[FIT-DESC-004] fails safely when the peripheral disconnects during a descriptor write',
        (_) async {
          await peripheral.armDescriptorWriteFault(
            delay: const Duration(seconds: 1),
            disconnectAfter: const Duration(milliseconds: 50),
          );
          await expectLater(
            peripheral.writeDescriptor([0x41]),
            throwsA(anything),
          );
          await _waitForDisconnect(peripheral);

          await peripheral.reconnect();
          await peripheral.writeDescriptor([0x42]);
          expect(await peripheral.readDescriptor(), [0x42]);
        },
        timeout: const Timeout(Duration(minutes: 2)),
      );
    });

    group('[${_FaultGroup.delivery}] notification subscription faults', () {
      _pending(
        '[FIT-SUB-001] fails safely when the peripheral disconnects during CCC enable',
      );
      _pending(
        '[FIT-SUB-002] fails safely when the peripheral reboots during CCC enable',
      );
      _pending(
        '[FIT-SUB-003] reports authorization rejection of a CCC enable write',
      );
      _pending(
        '[FIT-SUB-004] times out a deliberately blocked CCC enable authorization callback',
      );
      testWidgets(
        '[FIT-SUB-005] receives a notification emitted before CCC enable completes',
        (_) async {
          final firstValue = peripheral.values(HilUuid.notify).first;
          await peripheral.armNotificationOnSubscribe();

          await peripheral.subscribe(HilUuid.notify);

          expect(
            utf8.decode(
              await firstValue.timeout(HilPeripheral.operationTimeout),
            ),
            'CCC-ENABLED',
          );
        },
      );
      _pending(
        '[FIT-SUB-006] allows subscription recovery after a failed CCC enable',
      );
      _pending(
        '[FIT-SUB-007] fails safely when the peripheral disconnects during CCC disable',
      );
      _pending(
        '[FIT-SUB-008] fails safely when the peripheral reboots during CCC disable',
      );
      _pending(
        '[FIT-SUB-009] reports authorization rejection of a CCC disable write',
      );
      _pending(
        '[FIT-SUB-010] allows unsubscribe recovery after a failed CCC disable',
      );
      _pending(
        '[FIT-SUB-011] serializes overlapping enable and disable operations on one characteristic',
      );
      _pending(
        '[FIT-SUB-012] keeps operations on different characteristics independent',
      );
      testWidgets(
        '[FIT-SUB-013] does not retain a subscription from a previous connection',
        (_) async {
          await peripheral.subscribe(HilUuid.notify);
          expect((await peripheral.readState()).notificationsEnabled, isTrue);
          await _requestImmediateDisconnect(peripheral);
          await peripheral.reconnect();

          expect((await peripheral.readState()).notificationsEnabled, isFalse);
          await peripheral.subscribe(HilUuid.notify);
          final received = peripheral.values(HilUuid.notify).first;
          await peripheral.requestNotification([0x13]);
          expect(await received.timeout(HilPeripheral.operationTimeout), [
            0x13,
          ]);
        },
        timeout: const Timeout(Duration(minutes: 2)),
      );
      testWidgets(
        '[FIT-SUB-014] does not register duplicate callbacks after repeated resubscription',
        (_) async {
          for (var cycle = 0; cycle < 5; cycle++) {
            await peripheral.subscribe(HilUuid.notify);
            await peripheral.unsubscribe(HilUuid.notify);
          }
          await peripheral.subscribe(HilUuid.notify);

          final values = <List<int>>[];
          final subscription =
              peripheral.values(HilUuid.notify).listen(values.add);
          addTearDown(subscription.cancel);
          await peripheral.requestNotification([0x14]);
          await _waitUntil(() async => values.isNotEmpty);
          await Future<void>.delayed(const Duration(milliseconds: 300));

          expect(values, [
            [0x14],
          ]);
        },
      );
      testWidgets(
        '[FIT-SUB-015] remains usable after rapid subscribe and unsubscribe cycles',
        (_) async {
          for (var cycle = 0; cycle < 10; cycle++) {
            await peripheral.subscribe(HilUuid.notify);
            await peripheral.unsubscribe(HilUuid.notify);
          }
          await peripheral.subscribe(HilUuid.notify);
          final received = peripheral.values(HilUuid.notify).first;
          await peripheral.requestNotification([0x15]);
          expect(await received.timeout(HilPeripheral.operationTimeout), [
            0x15,
          ]);
        },
      );
    });

    group('[${_FaultGroup.delivery}] notification delivery faults', () {
      testWidgets(
        '[FIT-NOTIFY-001] receives a notification emitted immediately after CCC enable',
        (_) async {
          final received = peripheral.values(HilUuid.notify).first;
          await peripheral.subscribe(HilUuid.notify);
          await peripheral.requestNotification([0x01]);
          expect(await received.timeout(HilPeripheral.operationTimeout), [
            0x01,
          ]);
        },
      );
      testWidgets(
        '[FIT-NOTIFY-002] does not deliver values after CCC disable completes',
        (_) async {
          await peripheral.subscribe(HilUuid.notify);
          await peripheral.unsubscribe(HilUuid.notify);
          final values = <List<int>>[];
          final subscription =
              peripheral.values(HilUuid.notify).listen(values.add);
          addTearDown(subscription.cancel);

          await expectLater(
            peripheral.requestNotification([0x02]),
            throwsA(anything),
          );
          await Future<void>.delayed(const Duration(milliseconds: 300));
          expect(values, isEmpty);
        },
      );
      testWidgets(
        '[FIT-NOTIFY-003] detects an intentionally omitted sequence number',
        (_) async {
          const expected = [0, 1, 3, 4];
          await peripheral.subscribe(HilUuid.notify);
          final received = peripheral.values(HilUuid.notify).take(4).toList();

          await peripheral.requestNotificationScript(
            sequenceNumbers: expected,
            size: 8,
            interval: const Duration(milliseconds: 20),
          );

          final sequences = (await received.timeout(
            HilPeripheral.operationTimeout,
          ))
              .map((value) => _uint16(value, 0));
          expect(sequences, orderedEquals(expected));
          expect(sequences, isNot(contains(2)));
        },
      );
      testWidgets(
        '[FIT-NOTIFY-004] preserves an intentionally duplicated sequence number exactly once per packet',
        (_) async {
          const expected = [0, 1, 1, 2];
          await peripheral.subscribe(HilUuid.notify);
          final received = peripheral.values(HilUuid.notify).take(4).toList();

          await peripheral.requestNotificationScript(
            sequenceNumbers: expected,
            size: 8,
            interval: const Duration(milliseconds: 20),
          );

          final sequences = (await received.timeout(
            HilPeripheral.operationTimeout,
          ))
              .map((value) => _uint16(value, 0));
          expect(sequences, orderedEquals(expected));
          expect(sequences.where((sequence) => sequence == 1), hasLength(2));
        },
      );
      testWidgets(
        '[FIT-NOTIFY-005] preserves intentionally reordered application sequence numbers as received',
        (_) async {
          const expected = [0, 2, 1, 3];
          await peripheral.subscribe(HilUuid.notify);
          final received = peripheral.values(HilUuid.notify).take(4).toList();

          await peripheral.requestNotificationScript(
            sequenceNumbers: expected,
            size: 8,
            interval: const Duration(milliseconds: 20),
          );

          final sequences = (await received.timeout(
            HilPeripheral.operationTimeout,
          ))
              .map((value) => _uint16(value, 0));
          expect(sequences, orderedEquals(expected));
        },
      );
      testWidgets(
        '[FIT-NOTIFY-006] receives alternating minimum and maximum payload sizes',
        (_) async {
          await peripheral.subscribe(HilUuid.notify);
          final received = peripheral.values(HilUuid.notify).take(4).toList();
          final maximum = List<int>.generate(244, (index) => index & 0xff);

          await peripheral.requestNotification([0]);
          await peripheral.requestNotification(maximum);
          await peripheral.requestNotification([1]);
          await peripheral.requestNotification(maximum.reversed.toList());

          expect(await received.timeout(HilPeripheral.operationTimeout), [
            [0],
            maximum,
            [1],
            maximum.reversed.toList(),
          ]);
        },
      );
      _pending(
        '[FIT-NOTIFY-007] keeps two notification characteristics isolated under interleaved load',
      );
      testWidgets(
        '[FIT-NOTIFY-008] reports disconnect during a notification burst without hanging',
        (_) async {
          await peripheral.subscribe(HilUuid.notify);
          final values = <List<int>>[];
          final subscription =
              peripheral.values(HilUuid.notify).listen(values.add);
          addTearDown(subscription.cancel);
          await peripheral.requestNotificationBurst(
            count: 100,
            size: 64,
            interval: const Duration(milliseconds: 10),
          );
          await _requestDisconnectAndWait(
            peripheral,
            const Duration(milliseconds: 100),
          );
          expect(values, isNotEmpty);
          expect(values.length, lessThan(100));
          await peripheral.reconnect();
          expect(
            (await peripheral.readState()).contractRevision,
            HilPeripheral.contractRevision,
          );
        },
        timeout: const Timeout(Duration(minutes: 2)),
      );
      _pending(
        '[FIT-NOTIFY-009] reports reboot during a notification burst without hanging',
      );
      testWidgets(
        '[FIT-NOTIFY-010] receives a clean sequence after reconnect and resubscribe',
        (_) async {
          await peripheral.subscribe(HilUuid.notify);
          await _requestImmediateDisconnect(peripheral);
          await peripheral.reconnect();
          await peripheral.subscribe(HilUuid.notify);
          final received = peripheral.values(HilUuid.notify).take(5).toList();
          await peripheral.requestNotificationBurst(
            count: 5,
            size: 8,
            interval: const Duration(milliseconds: 20),
          );

          final values = await received.timeout(HilPeripheral.operationTimeout);
          expect(
            values.map((value) => _uint16(value, 0)),
            orderedEquals([0, 1, 2, 3, 4]),
          );
        },
        timeout: const Timeout(Duration(minutes: 2)),
      );
      _pending(
        '[FIT-NOTIFY-011] handles Zephyr notification buffer backpressure without native failure',
      );
      testWidgets(
        '[FIT-NOTIFY-012] completes teardown while notifications are still queued',
        (_) async {
          await peripheral.subscribe(HilUuid.notify);
          final values = <List<int>>[];
          final subscription =
              peripheral.values(HilUuid.notify).listen(values.add);
          addTearDown(subscription.cancel);
          await peripheral.requestNotificationBurst(
            count: 500,
            size: 64,
            interval: const Duration(milliseconds: 1),
          );
          await _waitUntil(() async => values.length >= 10);

          await UniversalBle.disconnect(
            peripheral.deviceId,
            timeout: HilPeripheral.operationTimeout,
          );
          await peripheral.reconnect();
          expect(
            (await peripheral.readState()).contractRevision,
            HilPeripheral.contractRevision,
          );
        },
        timeout: const Timeout(Duration(minutes: 2)),
      );
    });

    group('[${_FaultGroup.delivery}] indication delivery faults', () {
      testWidgets(
        '[FIT-IND-001] receives an indication emitted immediately after CCC enable',
        (_) async {
          final values = <List<int>>[];
          final subscription =
              peripheral.values(HilUuid.indicate).listen(values.add);
          addTearDown(subscription.cancel);
          await peripheral.armIndicationOnSubscribe();
          await peripheral.subscribe(HilUuid.indicate, indicate: true);
          await _waitUntil(() async => values.isNotEmpty);
          expect(values, [utf8.encode('IND-CCC-ENABLED')]);
          await _waitUntil(() async =>
              (await peripheral.readTelemetry()).indicationsCompleted == 1);
        },
      );
      for (final reboot in [false, true]) {
        testWidgets(
          reboot
              ? '[FIT-IND-003] handles peripheral reboot while an indication is outstanding'
              : '[FIT-IND-002] handles peripheral disconnect while an indication is outstanding',
          (_) async {
            await peripheral.subscribe(HilUuid.indicate, indicate: true);
            final before = await peripheral.readTelemetry();
            final disconnected = _captureResult(_waitForDisconnect(peripheral));
            final result = await _captureResult(
                peripheral.requestIndicationScenario(reboot ? 2 : 1));
            expect(await disconnected, isNot(isA<_AsyncFailure>()));
            if (result is _AsyncFailure) {
              if (peripheral.usesWiredControl) {
                Error.throwWithStackTrace(result.error, result.stackTrace);
              }
              expect(result.error, isA<UniversalBleException>());
            }
            await peripheral.reconnect();
            final after = await peripheral.readTelemetry();
            if (reboot) {
              expect(after.bootCount, greaterThan(before.bootCount));
            } else {
              expect(after.indicationFaultsTriggered, 1);
            }
            expect(utf8.decode(await peripheral.read(HilUuid.read)),
                'HIL-READ-V1');
          },
        );
      }
      testWidgets(
        '[FIT-IND-004] prevents a second indication from corrupting an outstanding indication',
        (_) async {
          final values = <List<int>>[];
          final subscription =
              peripheral.values(HilUuid.indicate).listen(values.add);
          addTearDown(subscription.cancel);
          await peripheral.subscribe(HilUuid.indicate, indicate: true);
          await peripheral.requestIndicationScenario(3);
          await _waitUntil(() async =>
              (await peripheral.readTelemetry()).indicationsCompleted == 1);
          expect((await peripheral.readTelemetry()).indicationsRejected, 1);
          // ATT confirmation can precede delivery through the platform channel.
          await _waitUntil(() async => values.length == 1);
          expect(values, [utf8.encode('IND-FIRST')]);
          await peripheral.requestIndication(utf8.encode('AFTER-BUSY'));
          await _waitUntil(() async => values.length == 2);
          expect(values.last, utf8.encode('AFTER-BUSY'));
        },
      );
      testWidgets(
        '[FIT-IND-005] resumes indication delivery after reconnect and resubscribe',
        (_) async {
          final values = <List<int>>[];
          final subscription =
              peripheral.values(HilUuid.indicate).listen(values.add);
          addTearDown(subscription.cancel);
          await peripheral.subscribe(HilUuid.indicate, indicate: true);
          await peripheral.requestIndication([1, 2, 3]);
          await _waitUntil(() async => values.length == 1);
          await _requestImmediateDisconnect(peripheral);
          await peripheral.reconnect();
          await peripheral.subscribe(HilUuid.indicate, indicate: true);
          await peripheral.requestIndication([4, 5, 6]);
          await _waitUntil(() async => values.length == 2);
          expect(values, [
            [1, 2, 3],
            [4, 5, 6]
          ]);
        },
      );
      testWidgets(
        '[FIT-IND-006] keeps indication and notification characteristics independent',
        (_) async {
          final indications = <List<int>>[];
          final notifications = <List<int>>[];
          final first =
              peripheral.values(HilUuid.indicate).listen(indications.add);
          final second =
              peripheral.values(HilUuid.notify).listen(notifications.add);
          addTearDown(first.cancel);
          addTearDown(second.cancel);
          await peripheral.subscribe(HilUuid.indicate, indicate: true);
          await peripheral.subscribe(HilUuid.notify);
          for (var index = 0; index < 5; index++) {
            await peripheral.requestIndication([0x49, index]);
            await peripheral.requestNotification([0x4e, index]);
            await _waitUntil(() async =>
                indications.length == index + 1 &&
                notifications.length == index + 1);
            await _waitUntil(() async =>
                !(await peripheral.readTelemetry()).indicationPending);
          }
          expect(indications, List.generate(5, (index) => [0x49, index]));
          expect(notifications, List.generate(5, (index) => [0x4e, index]));
        },
      );
    });

    group('[${_FaultGroup.mtu}] MTU, long values, and resource pressure', () {
      _unsupported(
        '[FIT-MTU-001] handles disconnect while querying the negotiated MTU',
        'Windows reads local MTU metadata; no fixture-side query callback to interrupt.',
      );
      _unsupported(
        '[FIT-MTU-002] handles reboot while querying the negotiated MTU',
        'Windows reads local MTU metadata; no fixture-side query callback to interrupt.',
      );
      testWidgets(
        '[FIT-MTU-003] reads and writes at MTU minus ATT header boundaries',
        (_) async {
          final mtu = (await peripheral.readState()).mtu;
          expect(mtu, inInclusiveRange(23, 247));
          for (final length in [mtu - 4, mtu - 3]) {
            final value = List.generate(length, (index) => index & 0xff);
            await peripheral.write(HilUuid.write, value);
            expect(await peripheral.read(HilUuid.writeMirror), value);
            await peripheral.setLongValue(length);
            expect(await peripheral.read(HilUuid.read), value);
          }
        },
      );
      testWidgets(
        '[FIT-MTU-004] handles values larger than one ATT payload through supported long operations',
        (_) async {
          final mtu = (await peripheral.readState()).mtu;
          for (final length in [mtu + 1, HilPeripheral.maxWriteLength]) {
            final value = List.generate(length, (index) => index & 0xff);
            await peripheral.setLongValue(length);
            expect(await peripheral.read(HilUuid.read), value);
            await peripheral.write(HilUuid.write, value);
            expect(await peripheral.read(HilUuid.writeMirror), value);
          }
          await peripheral.setLongValue(512);
          expect(await peripheral.read(HilUuid.read),
              List.generate(512, (index) => index & 0xff));
        },
      );
      testWidgets(
        '[FIT-MTU-005] reports an oversized value rejected by the peripheral',
        (_) async {
          await peripheral.write(HilUuid.write, [1, 2, 3]);
          await expectLater(
              peripheral.write(HilUuid.write,
                  List.filled(HilPeripheral.maxWriteLength + 1, 0x55)),
              throwsA(isA<UniversalBleException>()));
          // Prove that an oversized prepare was never committed.
          expect((await peripheral.readTelemetry()).oversizedWritesRejected,
              greaterThan(0));
          expect(await peripheral.read(HilUuid.writeMirror), [1, 2, 3]);
          await peripheral.write(HilUuid.write, [4, 5, 6]);
          expect(await peripheral.read(HilUuid.writeMirror), [4, 5, 6]);
        },
      );
      testWidgets(
        '[FIT-MTU-006] recovers after peripheral notification-buffer exhaustion',
        (_) async {
          final values = <List<int>>[];
          final subscription =
              peripheral.values(HilUuid.notify).listen(values.add);
          addTearDown(subscription.cancel);
          await peripheral.subscribe(HilUuid.notify);
          await peripheral.requestNotificationPressure();
          await _waitUntil(() async {
            final state = await peripheral.readTelemetry();
            return state.pressureAccepted +
                        state.pressureRejected +
                        state.pressureErrors ==
                    128 &&
                state.pressureCompleted == state.pressureAccepted &&
                values.length == state.pressureAccepted;
          });
          final telemetry = await peripheral.readTelemetry();
          expect(telemetry.pressureAccepted, greaterThan(0));
          expect(telemetry.pressureRejected, greaterThan(0));
          expect(telemetry.pressureErrors, 0);
          expect(values, everyElement(utf8.encode('PRESSURE')));
          await peripheral.requestNotification(utf8.encode('AFTER-PRESSURE'));
          await _waitUntil(
              () async => values.length == telemetry.pressureAccepted + 1);
          expect(values.last, utf8.encode('AFTER-PRESSURE'));
          await _verifyRecovery(peripheral);
        },
      );
      _unsupported(
        '[FIT-MTU-007] recovers after peripheral prepare-write queue exhaustion',
        'The public BLE API cannot queue raw Prepare Writes without executing them.',
      );
      testWidgets(
        '[FIT-MTU-008] remains stable while payload sizes alternate around the negotiated boundary',
        (_) async {
          final boundary = (await peripheral.readState()).mtu - 3;
          for (var cycle = 0; cycle < 3; cycle++) {
            for (final length in [boundary - 1, boundary, boundary + 1]) {
              final value =
                  List.generate(length, (index) => (index + cycle) & 0xff);
              await peripheral.write(HilUuid.write, value);
              expect(await peripheral.read(HilUuid.writeMirror), value);
            }
          }
        },
      );
    });

    group(
        '[${_FaultGroup.connection}] pairing, bonding, and encrypted attributes',
        () {
      _unsupportedPairing(
        '[FIT-SMP-001] triggers pairing when an encrypted read is attempted',
      );
      _unsupportedPairing(
        '[FIT-SMP-002] triggers pairing when an encrypted write is attempted',
      );
      _unsupportedPairing(
          '[FIT-SMP-003] reports a rejected passkey pairing attempt');
      _unsupportedPairing(
          '[FIT-SMP-004] reports a peripheral-cancelled pairing attempt');
      _unsupportedPairing(
        '[FIT-SMP-005] reports disconnect during pairing without hanging',
      );
      _unsupportedPairing(
        '[FIT-SMP-006] reconnects and accesses encrypted attributes with a valid bond',
      );
      _unsupportedPairing(
        '[FIT-SMP-007] reports access failure after the peripheral deletes its bond',
      );
      _unsupportedPairing(
        '[FIT-SMP-008] repairs successfully after both sides remove the bond',
      );
    });

    group('[${_FaultGroup.timing}] deterministic timing sweeps and recovery',
        () {
      testWidgets(
        '[FIT-RACE-001] sweeps disconnect timing across connection establishment',
        (_) async {
          for (final milliseconds in [0, 25, 100, 350]) {
            await peripheral.reset();
            await peripheral
                .armConnectFault(Duration(milliseconds: milliseconds));
            await peripheral.close();
            await _discoverHilPeripheral(peripheral);
            // The one-shot plan survives the host disconnect and starts at
            // the next firmware connection callback. A sufficiently early
            // failure may prevent Windows from emitting any "connected" event.
            await _connectThroughFixtureFault(peripheral);
            await peripheral.reconnect();
            final telemetry = await peripheral.readTelemetry();
            expect(telemetry.connectFaultsTriggered, 1);
            expect(telemetry.physicalDisconnects, greaterThanOrEqualTo(2));
            await peripheral.reset();
            await _verifyRecovery(peripheral);
          }
        },
        timeout: const Timeout(Duration(minutes: 4)),
      );
      testWidgets(
        '[FIT-RACE-002] sweeps disconnect timing across service discovery',
        (_) async {
          for (final milliseconds in [0, 25, 100, 350]) {
            await peripheral.reset();
            await peripheral.armDiscoveryFault(
                delay: const Duration(milliseconds: 300),
                disconnectAfter: Duration(milliseconds: milliseconds));
            await peripheral.close();
            await _discoverHilPeripheral(peripheral);
            // Both connect and discoverServices() read the service list from
            // the device, so either can reach the fixture.
            await _connectThroughFixtureFault(peripheral);
            await peripheral.reconnect();
            final telemetry = await peripheral.readTelemetry();
            expect(telemetry.discoveryFaultsTriggered, 1);
            expect(telemetry.physicalDisconnects, greaterThanOrEqualTo(2));
            await peripheral.reset();
            await _verifyRecovery(peripheral);
          }
        },
        timeout: const Timeout(Duration(minutes: 4)),
      );
      for (final operation in ['read', 'write', 'enable', 'disable']) {
        final id = {
          'read': '003',
          'write': '004',
          'enable': '005',
          'disable': '006'
        }[operation];
        testWidgets('[FIT-RACE-$id] sweeps disconnect timing across $operation',
            (_) async {
          for (final milliseconds in [0, 25, 100, 350]) {
            await _runTimingScenario(peripheral, operation, milliseconds);
          }
        }, timeout: const Timeout(Duration(minutes: 4)));
      }
      testWidgets(
        '[FIT-RACE-007] repeats each injected fault with a clean recovery probe',
        (_) async {
          for (var repetition = 0; repetition < 2; repetition++) {
            for (final operation in ['read', 'write']) {
              if (operation == 'read') {
                await peripheral.armReadFault(attError: 0x0e);
                await expectLater(peripheral.read(HilUuid.read),
                    throwsA(isA<UniversalBleException>()));
              } else {
                await peripheral.armWriteFault(attError: 0x0e);
                await expectLater(peripheral.write(HilUuid.write, [0xff]),
                    throwsA(isA<UniversalBleException>()));
              }
              await _verifyRecovery(peripheral);
              await _runTimingScenario(peripheral, operation, 25);
            }
          }
        },
        timeout: const Timeout(Duration(minutes: 4)),
      );
      testWidgets(
        '[FIT-RACE-008] replays a timing sweep from a recorded scenario seed',
        (_) async {
          const seed =
              int.fromEnvironment('HIL_SCENARIO_SEED', defaultValue: 316);
          final random = Random(seed);
          const operations = ['read', 'write', 'enable', 'disable'];
          const delays = [0, 25, 100, 350];
          for (var step = 0; step < 6; step++) {
            final operation = operations[random.nextInt(operations.length)];
            final delay = delays[random.nextInt(delays.length)];
            // Copy the seed and trace from the test log to replay this scenario.
            debugPrint(
                'HIL_SCENARIO_SEED=$seed step=$step operation=$operation disconnectAfterMs=$delay callbackDelayMs=300');
            await _runTimingScenario(peripheral, operation, delay);
          }
        },
        timeout: const Timeout(Duration(minutes: 6)),
      );
    });
  });
}

void _pending(String description) {
  testWidgets(description, (_) async {
    fail(
      'Remove skip only after the matching firmware scenario and assertions exist.',
    );
  }, skip: true);
}

void _unsupported(String description, String reason) {
  test(description, () {}, skip: reason);
}

void _unsupportedPairing(String description) => _unsupported(description,
    'The fixture has no SMP/encrypted-attribute profile. UniversalBle has pair/unpair, but no unattended Windows consent or passkey control.');

Future<void> _connectThroughFixtureFault(HilPeripheral peripheral) async {
  final result = await _captureResult(UniversalBle.connect(peripheral.deviceId,
      timeout: HilPeripheral.connectTimeout));
  if (result is _AsyncFailure) {
    expect(result.error, isA<UniversalBleException>());
  }
}

Future<void> _verifyRecovery(HilPeripheral peripheral) async {
  expect(utf8.decode(await peripheral.read(HilUuid.read)), 'HIL-READ-V1');
  await peripheral.write(HilUuid.write, [0x52, 0x45, 0x43]);
  expect(await peripheral.read(HilUuid.writeMirror), [0x52, 0x45, 0x43]);
}

Future<void> _runTimingScenario(
        HilPeripheral peripheral, String operation, int milliseconds) =>
    _runTimingScenarioOnce(peripheral, operation, milliseconds).timeout(
        const Duration(seconds: 45),
        onTimeout: () => throw TimeoutException(
            'Timing scenario did not finish: $operation disconnectAfterMs=$milliseconds callbackDelayMs=300'));

Future<void> _runTimingScenarioOnce(
    HilPeripheral peripheral, String operation, int milliseconds) async {
  await peripheral.reset();
  if (operation == 'disable') await peripheral.subscribe(HilUuid.notify);
  const callbackDelay = Duration(milliseconds: 300);
  final disconnectAfter = Duration(milliseconds: milliseconds);
  if (operation == 'read') {
    await peripheral.armReadFault(
        delay: callbackDelay, disconnectAfter: disconnectAfter);
  } else if (operation == 'write') {
    await peripheral.armWriteFault(
        delay: callbackDelay, disconnectAfter: disconnectAfter);
  } else {
    await peripheral.armCccFault(
        disconnectAfter: disconnectAfter, callbackDelay: callbackDelay);
  }
  final disconnected = _captureResult(peripheral.connections
      .firstWhere((connected) => !connected)
      .timeout(HilPeripheral.operationTimeout));
  final Future<Object?> action = switch (operation) {
    'read' => peripheral.read(HilUuid.read),
    'write' => peripheral.write(HilUuid.write, [0x41, 0x42]),
    'enable' => peripheral.subscribe(HilUuid.notify),
    'disable' => peripheral.unsubscribe(HilUuid.notify),
    _ => throw ArgumentError.value(operation),
  };
  final result = await _captureResult(action);
  expect(await disconnected, isNot(isA<_AsyncFailure>()));
  if (milliseconds < callbackDelay.inMilliseconds) {
    expect(result, isA<_AsyncFailure>(),
        reason:
            '$operation must not succeed before its blocked callback returns');
    expect((result as _AsyncFailure).error, isA<UniversalBleException>());
  } else if (result is _AsyncFailure) {
    // A later disconnect can still precede delivery of the ATT response to Windows.
    expect(result.error, isA<UniversalBleException>());
  }
  // Snapshot the fault before recovery can add unrelated disconnects.
  final scenario = '$operation disconnectAfterMs=$milliseconds';
  final wired = peripheral.usesWiredControl;
  late HilTelemetry telemetry;
  if (wired) {
    // WinRT can report disconnection before the fixture sees link teardown.
    await _waitUntil(() async {
      telemetry = await peripheral.readWiredTelemetry();
      return telemetry.physicalDisconnects != 0;
    });
  } else {
    await peripheral.reconnect();
    telemetry = await peripheral.readTelemetry();
  }
  expect(telemetry.disconnectTimersArmed, 1);
  expect(telemetry.disconnectTimersAttempted, 1);
  expect(telemetry.disconnectTimersCancelled, 0);
  expect(telemetry.physicalDisconnects, 1, reason: scenario);
  if (operation == 'enable' || operation == 'disable') {
    expect(telemetry.cccFaultsTriggered, 1);
  }
  if (wired) {
    await peripheral.reconnect(
      trace: (message) =>
          debugPrintSynchronously('HIL timing $scenario: $message'),
    );
    final recovered = await peripheral.readWiredTelemetry();
    debugPrintSynchronously('HIL timing $scenario: physical disconnects '
        '${telemetry.physicalDisconnects} before recovery, '
        '${recovered.physicalDisconnects} after recovery');
  }
  await peripheral.reset();
  await _verifyRecovery(peripheral);
}

Future<void> _waitForDisconnect(HilPeripheral peripheral) async {
  if (await UniversalBle.getConnectionState(peripheral.deviceId) ==
      BleConnectionState.disconnected) {
    return;
  }
  await peripheral.connections
      .firstWhere((connected) => !connected)
      .timeout(HilPeripheral.operationTimeout);
}

Future<BleDevice> _discoverHilPeripheral(HilPeripheral peripheral) async {
  final result = Completer<BleDevice>();
  final fixtureId = UniversalBle.canonicalDeviceId(peripheral.deviceId);
  final subscription = UniversalBle.scanStream.listen((device) {
    if (!result.isCompleted &&
        device.deviceId == fixtureId &&
        (device.name == HilPeripheral.deviceName ||
            device.services.any(_isHilService))) {
      result.complete(device);
    }
  });

  try {
    await UniversalBle.startScan(
      scanFilter: ScanFilter(
        withServices: const [HilUuid.service],
        withNamePrefix: const [HilPeripheral.deviceName],
      ),
    );
    return await result.future.timeout(HilPeripheral.scanTimeout);
  } finally {
    await UniversalBle.stopScan();
    await subscription.cancel();
  }
}

bool _isHilService(String uuid) =>
    BleUuidParser.compareStrings(uuid, HilUuid.service);

Future<bool> _hasService(HilPeripheral peripheral, String serviceUuid) async {
  final services = await peripheral.discover(withDescriptors: false);
  return services.any(
    (service) => BleUuidParser.compareStrings(service.uuid, serviceUuid),
  );
}

Future<void> _requestImmediateDisconnect(HilPeripheral peripheral) async {
  await _requestDisconnectAndWait(peripheral, Duration.zero);
}

Future<void> _requestDisconnectAndWait(
  HilPeripheral peripheral,
  Duration delay, {
  void Function(String message)? trace,
  Future<void> Function()? afterDisconnect,
}) async {
  final disconnected = _captureResult(_waitForDisconnect(peripheral));
  final command = _captureResult(() async {
    trace?.call(
        'request peripheral disconnect; delayMs=${delay.inMilliseconds}');
    await peripheral.requestDisconnect(delay);
    trace?.call('fixture acknowledged disconnect command');
  }());

  if (!peripheral.usesWiredControl) await command;
  final event = await disconnected;
  if (event is! _AsyncFailure) {
    trace?.call('host observed disconnected');
    try {
      await afterDisconnect?.call();
    } finally {
      await command;
    }
  }
  final result = await command;
  if (result is _AsyncFailure) {
    trace?.call('fixture disconnect command failed: ${result.error}');
    if (peripheral.usesWiredControl || event is _AsyncFailure) {
      Error.throwWithStackTrace(result.error, result.stackTrace);
    }
  }
  if (event is _AsyncFailure) {
    Error.throwWithStackTrace(event.error, event.stackTrace);
  }
}

/// When a delayed advertising pause starts in FIT-ADV-002/003, and how long
/// it lasts. The start leaves time for the disconnect and the first results.
const _gapStart = Duration(seconds: 5);
const _gap = Duration(seconds: 4);

/// How far a result's arrival may trail the advertisement it reports. Windows
/// reports a device about once a second, so the windows that must see a
/// result last several seconds.
const _scanSlack = Duration(milliseconds: 500);
const _shortScan = Duration(seconds: 5);

typedef _ScanResult = ({Duration at, BleDevice device});

/// The fixture advertises only without a connection. A peripheral-initiated
/// disconnect drops the link at once; Windows can keep it for a while after
/// the host's own disconnect.
Future<void> _leaveForScan(HilPeripheral peripheral) async {
  await peripheral.requestDisconnect(const Duration(milliseconds: 100));
  await _waitUntil(() async =>
      await UniversalBle.getConnectionState(peripheral.deviceId) ==
      BleConnectionState.disconnected);
}

/// Scans until [until] on [clock] and returns each result for the fixture,
/// matched by device ID so a changed name or service still counts, with the
/// [clock] time it arrived.
Future<List<_ScanResult>> _scanFixture(
  HilPeripheral peripheral,
  Stopwatch clock, {
  required Duration until,
  ScanFilter? filter,
}) async {
  final id = UniversalBle.canonicalDeviceId(peripheral.deviceId);
  final seen = <_ScanResult>[];
  final subscription = UniversalBle.scanStream.listen((device) {
    if (UniversalBle.canonicalDeviceId(device.deviceId) == id) {
      seen.add((at: clock.elapsed, device: device));
    }
  });
  try {
    await UniversalBle.startScan(scanFilter: filter);
    final remaining = until - clock.elapsed;
    if (remaining > Duration.zero) await Future<void>.delayed(remaining);
  } finally {
    await UniversalBle.stopScan();
    await subscription.cancel();
  }
  return seen;
}

/// Results arrive before the pause and after it, and none during it.
void _expectGap(List<_ScanResult> seen, Duration start, Duration gap,
    {String? reason}) {
  final end = start + gap;
  expect(seen.where((result) => result.at < start), isNotEmpty,
      reason: reason);
  expect(
      seen.where((result) =>
          result.at > start + _scanSlack && result.at < end - _scanSlack),
      isEmpty,
      reason: '${reason ?? ''} nothing reported while the fixture was silent');
  expect(seen.where((result) => result.at > end), isNotEmpty,
      reason: '${reason ?? ''} found again once it advertised');
}

/// The fixture's manufacturer data payload, after its company ID.
List<int> _fixturePayload(BleDevice device) => device.manufacturerDataList
    .firstWhere((data) => data.companyId == HilAdvertising.companyId)
    .payload
    .toList();

bool _hasName(BleDevice device) => device.name?.isNotEmpty ?? false;

int _counter(List<int> payload) =>
    payload[payload.length - 2] | payload[payload.length - 1] << 8;

Matcher _matchesUuid(String uuid) => predicate<String>(
    (candidate) => BleUuidParser.compareStrings(candidate, uuid), uuid);

Future<void> _waitUntil(
  Future<bool> Function() condition, {
  Duration timeout = HilPeripheral.operationTimeout,
}) async {
  final deadline = DateTime.now().add(timeout);
  while (DateTime.now().isBefore(deadline)) {
    if (await condition()) {
      return;
    }
    await Future<void>.delayed(const Duration(milliseconds: 25));
  }
  fail('Condition was not satisfied within $timeout');
}

int _uint16(List<int> value, int offset) =>
    value[offset] | value[offset + 1] << 8;

Future<Object?> _captureResult(Future<Object?> operation) async {
  try {
    return await operation;
  } catch (error, stackTrace) {
    return _AsyncFailure(error, stackTrace);
  }
}

final class _AsyncFailure {
  const _AsyncFailure(this.error, this.stackTrace);

  final Object error;
  final StackTrace stackTrace;
}

void _expectOneConnectionWithNoLaterDisconnect(List<bool> events) {
  expect(events.where((connected) => connected), hasLength(1));
  expect(events.last, isTrue);
}
