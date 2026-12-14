import 'package:flutter/services.dart';
import 'package:flutter_test/flutter_test.dart';
import 'package:universal_ble/src/universal_ble.g.dart';
import 'package:universal_ble/src/universal_ble_exceptions.dart';
import 'package:universal_ble/src/utils/universal_ble_error_parser.dart';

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
