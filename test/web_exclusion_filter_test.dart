@TestOn('browser')
library;

import 'dart:js_interop';
import 'dart:js_interop_unsafe';
import 'dart:typed_data';

import 'package:flutter_test/flutter_test.dart';
import 'package:universal_ble/src/universal_ble_web/universal_ble_web.dart';
import 'package:universal_ble/universal_ble.dart';

/// Installs a `navigator.bluetooth` that records the options of
/// `requestDevice` and then closes the chooser without a device.
List<JSObject> _installFakeBluetooth() {
  final requests = <JSObject>[];
  final bluetooth = JSObject()
    ..['getAvailability'] = (() => Future.value(true.toJS).toJS).toJS
    ..['addEventListener'] = ((JSAny? type, JSAny? listener) {}).toJS
    ..['requestDevice'] = ((JSObject options) {
      requests.add(options);
      return Future<JSAny?>.error('chooser closed').toJS;
    }).toJS;
  globalContext.getProperty<JSObject>('Object'.toJS).callMethod<JSAny?>(
        'defineProperty'.toJS,
        globalContext['navigator'],
        'bluetooth'.toJS,
        JSObject()
          ..['value'] = bluetooth
          ..['configurable'] = true.toJS,
      );
  return requests;
}

void main() {
  Future<JSObject> requestedExclusionFilter(ExclusionFilter filter) async {
    final requests = _installFakeBluetooth();
    await expectLater(
      UniversalBleWeb.instance.requestDevice(
        scanFilter: ScanFilter(
          withServices: ['180d'],
          exclusionFilters: [filter],
        ),
      ),
      throwsA(
        predicate((error) => '$error'.contains('chooser closed')),
      ),
    );
    return (requests.single['exclusionFilters'] as JSArray<JSObject>)
        .toDart
        .single;
  }

  test('passes manufacturer data exclusion filters to the browser', () async {
    final filter = await requestedExclusionFilter(
      ExclusionFilter(
        manufacturerDataFilter: [
          ManufacturerDataFilter(
            companyIdentifier: 0xFFFF,
            payloadPrefix: Uint8List.fromList([0x80]),
            payloadMask: Uint8List.fromList([0x80]),
          ),
        ],
      ),
    );

    final data =
        (filter['manufacturerData'] as JSArray<JSObject>).toDart.single;
    expect((data['companyIdentifier'] as JSNumber).toDartInt, 0xFFFF);
    expect((data['dataPrefix'] as JSArrayBuffer).toDart.asUint8List(), [0x80]);
    expect((data['mask'] as JSArrayBuffer).toDart.asUint8List(), [0x80]);
  });

  test('passes service exclusion filters to the browser', () async {
    final filter = await requestedExclusionFilter(
      ExclusionFilter(services: ['180f']),
    );

    expect(
      (filter['services'] as JSArray<JSString>).toDart.map((s) => s.toDart),
      ['0000180f-0000-1000-8000-00805f9b34fb'],
    );
  });
}
