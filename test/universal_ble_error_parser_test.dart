import 'package:flutter/services.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:universal_ble/src/utils/universal_ble_error_parser.dart';
import 'package:universal_ble/universal_ble.dart';

import 'universal_ble_test_mock.dart';

class _FailingConnectPlatform extends UniversalBlePlatformMock {
  _FailingConnectPlatform(this.error);

  final Object error;

  @override
  Future<void> connect(
    String deviceId, {
    bool autoConnect = false,
    Duration? connectionTimeout,
    ConnectionPlatformConfig? platformConfig,
  }) async {
    throw error;
  }
}

void main() {
  group(UniversalBleErrorParser, () {
    group('getCode', () {
      test('preserves web connection failure codes through wrapping', () {
        final error = UniversalBleException(
          code: UniversalBleErrorCode.connectionFailed,
          message:
              'Web GATT connection failed: NetworkError: Connection failed',
          details: 'NetworkError: Connection failed',
        );
        final wrapped = ConnectionException(error);
        expect(wrapped.code, UniversalBleErrorCode.connectionFailed);
        expect(wrapped.message, contains('NetworkError: Connection failed'));
        expect(wrapped.details, same(error));
      });

      test('classifies a Windows unreachable callback as connection failed',
          () {
        expect(
          UniversalBleErrorParser.getCode(
            'Failed to get services: Unreachable',
          ),
          UniversalBleErrorCode.connectionFailed,
        );
      });

      test('classifies a Windows access callback as unauthorized', () {
        expect(
          UniversalBleErrorParser.getCode(
            'Failed to get services: AccessDenied',
          ),
          UniversalBleErrorCode.bluetoothUnauthorized,
        );
      });

      test('classifies a missing Windows device as connection failed', () {
        expect(
          UniversalBleErrorParser.getCode('Failed to get device'),
          UniversalBleErrorCode.connectionFailed,
        );
      });

      test('classifies a Windows protocol callback as failed', () {
        expect(
          UniversalBleErrorParser.getCode(
            'Failed to get services: ProtocolError',
          ),
          UniversalBleErrorCode.failed,
        );
      });

      test('does not classify unrelated messages by substring', () {
        expect(
          UniversalBleErrorParser.getCode(
            'Request failed after the service became unreachable',
          ),
          UniversalBleErrorCode.unknownError,
        );
      });

      test('classifies an uncaught Android throwable as pluginException', () {
        final error = PlatformException(
          code: 'NullPointerException',
          message: 'java.lang.NullPointerException',
          details: 'Cause: null, Stacktrace: java.lang.NullPointerException\n'
              '\tat com.navideck.universal_ble.UniversalBlePlugin.connect(SourceFile:369)\n',
        );

        expect(
          UniversalBleErrorParser.getCode(error),
          UniversalBleErrorCode.pluginException,
        );
        final exception = UniversalBleException.fromError(error);
        expect(exception.code, UniversalBleErrorCode.pluginException);
        expect(exception.details, isA<PluginExceptionDetails>());
        final details = exception.details as PluginExceptionDetails;
        expect(details.exceptionClass, 'NullPointerException');
        expect(
          details.stackTrace,
          contains('UniversalBlePlugin.connect'),
        );
      });

      test('extracts an Apple throwable class from the message', () {
        final error = PlatformException(
          code: 'The operation could not be completed',
          message: 'DecodingError',
          details: 'Stacktrace: [0 Runner 0x0000000100 + 1]',
        );

        final details =
            UniversalBleErrorParser.getPluginExceptionDetails(error);
        expect(UniversalBleErrorParser.getCode(error),
            UniversalBleErrorCode.pluginException);
        expect(details?.exceptionClass, 'DecodingError');
        expect(details?.stackTrace, '[0 Runner 0x0000000100 + 1]');
      });

      test('keeps unknown numeric codes as unknownError', () {
        expect(
          UniversalBleErrorParser.getCode(
            PlatformException(code: '9999'),
          ),
          UniversalBleErrorCode.unknownError,
        );
      });

      test('keeps mapped platform codes unchanged', () {
        expect(
          UniversalBleErrorParser.getCode(PlatformException(code: '6')),
          UniversalBleErrorCode.bluetoothNotEnabled,
        );
        expect(
          UniversalBleErrorParser.getCode(
              PlatformException(code: 'channel-error')),
          UniversalBleErrorCode.channelError,
        );
      });

      test('keeps deliberate non-numeric platform errors unknown', () {
        for (final error in [
          PlatformException(
            code: 'invalid-arguments',
            message: 'Malformed characteristic',
          ),
          PlatformException(
            code: 'not-found',
            message: 'Service not found',
          ),
          PlatformException(
            code: 'ambiguous-characteristic',
            message: 'Characteristic UUID exists in multiple services',
          ),
          PlatformException(
            code: 'service-add-failed',
            message: 'Service already exists',
          ),
          PlatformException(
            code: 'bluetooth-advertise-permission-denied',
            message: 'Bluetooth advertise permission denied',
          ),
        ]) {
          expect(
            UniversalBleErrorParser.getCode(error),
            UniversalBleErrorCode.unknownError,
            reason: error.code,
          );
        }
      });

      test('classifies an uncaught Windows native exception', () {
        final error = PlatformException(
          code: 'std::bad_alloc',
          message: 'Error',
        );
        expect(
          UniversalBleErrorParser.getCode(error),
          UniversalBleErrorCode.pluginException,
        );
      });
    });

    group('connection exception', () {
      test('keeps pluginException details when wrapping a plugin exception',
          () async {
        final platformError = PlatformException(
          code: 'NullPointerException',
          message: 'java.lang.NullPointerException',
          details: 'Cause: null, Stacktrace: java.lang.NullPointerException\n'
              '\tat com.navideck.universal_ble.UniversalBlePlugin.connect(SourceFile:369)\n',
        );
        UniversalBle.setInstance(
          _FailingConnectPlatform(
              UniversalBleException.fromError(platformError)),
        );

        await expectLater(
          UniversalBle.connect(
            'AA:BB:CC:DD:EE:FF',
            timeout: const Duration(milliseconds: 200),
          ),
          throwsA(
            isA<ConnectionException>()
                .having(
                  (e) => e.code,
                  'code',
                  UniversalBleErrorCode.pluginException,
                )
                .having(
                  (e) => e.message,
                  'message',
                  'java.lang.NullPointerException',
                )
                .having(
                    (e) => e.details, 'details', isA<PluginExceptionDetails>())
                .having(
                  (e) => (e.details as PluginExceptionDetails).exceptionClass,
                  'exceptionClass',
                  'NullPointerException',
                ),
          ),
        );
      });
    });

    group('extractBlueZAttErrorCode', () {
      test('reads the ATT code that follows the phrase', () {
        expect(
          UniversalBleErrorParser.extractBlueZAttErrorCode(
            'GDBus.Error:org.bluez.Error.Failed: Operation failed with ATT '
            'error: 0x0F',
          ),
          '15',
        );
      });

      test('prefers the ATT code over an unrelated hex value', () {
        expect(
          UniversalBleErrorParser.extractBlueZAttErrorCode(
            'write failed (handle 0xdead) with ATT error: 0x0f',
          ),
          '15',
        );
      });

      test('falls back to a bare hex value when the phrase is absent', () {
        expect(
          UniversalBleErrorParser.extractBlueZAttErrorCode('error code 0x1A'),
          '26',
        );
      });

      test('returns null when the message has no code', () {
        expect(
          UniversalBleErrorParser.extractBlueZAttErrorCode('not connected'),
          isNull,
        );
      });
    });
  });
}
