import 'package:flutter/services.dart';
import 'package:universal_ble/src/models/ble_connection_change.dart';
import 'package:universal_ble/src/universal_ble.g.dart';
import 'package:universal_ble/src/utils/universal_ble_error_parser.dart';

/// Base exception class for all BLE errors with typed error codes
class UniversalBleException implements Exception {
  final UniversalBleErrorCode code;
  final String message;

  /// Extra context for [code]. Its type depends on the failure, so check it
  /// before use:
  ///
  /// * A command cancelled by `disconnect` or `clearQueue`: the canonical
  ///   (lower-case) device id of the owner whose command was cancelled, a
  ///   [String]. On Web it is the opaque id verbatim.
  /// * A read, write or subscription the peripheral refused: the raw native
  ///   code, as a [String].
  /// * A [ConnectionException] from a connection change that carries an error:
  ///   that [BleConnectionChange].
  /// * A [UniversalBleErrorCode.pluginException]: a [PluginExceptionDetails]
  ///   with the exception class and plugin-side stack, when the platform
  ///   reported them.
  ///
  /// Other failures hold what the platform or the original error gave, if
  /// anything.
  final dynamic details;

  UniversalBleException({
    required this.code,
    required this.message,
    this.details,
  });

  @override
  String toString() =>
      "UniversalBleException: Code: $code, Message: $message, Details: $details";

  factory UniversalBleException.fromError(dynamic error) {
    String message = error.toString();
    dynamic details = error;
    final code = UniversalBleErrorParser.getCode(error);
    if (error is PlatformException) {
      message = error.message ?? error.details?.toString() ?? error.code;
      details = code == UniversalBleErrorCode.pluginException
          ? UniversalBleErrorParser.getPluginExceptionDetails(error)
          : error.details;
    }
    return UniversalBleException(
      code: code,
      message: message,
      details: details,
    );
  }
}

/// Structured details of a [UniversalBleException] whose code is
/// [UniversalBleErrorCode.pluginException].
///
/// The plugin's own native code threw an uncaught exception. The fields are
/// populated when the platform reported them; either can be `null`.
class PluginExceptionDetails {
  const PluginExceptionDetails({
    this.exceptionClass,
    this.stackTrace,
  });

  /// The exception class or type name reported by the platform, for example
  /// `NullPointerException` on Android or a Swift error type on Apple.
  final String? exceptionClass;

  /// The plugin-side stack trace, when the platform captured one.
  final String? stackTrace;

  @override
  String toString() =>
      'PluginExceptionDetails(exceptionClass: $exceptionClass, stackTrace: $stackTrace)';
}

/// Exception thrown when connection-related errors occur
class ConnectionException extends UniversalBleException {
  ConnectionException._({
    required super.code,
    required super.message,
    super.details,
  });

  ConnectionException([dynamic error])
      : this._(
          code: UniversalBleErrorParser.getCode(error),
          message: _errorParser(error),
          details: _exceptionDetails(error),
        );
}

/// Exception thrown when pairing-related errors occur
class PairingException extends UniversalBleException {
  PairingException._({
    required super.code,
    required super.message,
    super.details,
  });

  /// Legacy constructor for backward compatibility
  PairingException([dynamic error])
      : this._(
          code: UniversalBleErrorParser.getCode(error),
          message: _errorParser(error),
          details: _exceptionDetails(error),
        );
}

/// Exception thrown when Web Bluetooth API is globally disabled
class WebBluetoothGloballyDisabled extends UniversalBleException {
  WebBluetoothGloballyDisabled({
    super.code = UniversalBleErrorCode.webBluetoothGloballyDisabled,
    required super.message,
    super.details,
  });
}

dynamic _exceptionDetails(dynamic error) {
  if (error is PlatformException &&
      UniversalBleErrorParser.getCode(error) ==
          UniversalBleErrorCode.pluginException) {
    return UniversalBleErrorParser.getPluginExceptionDetails(error);
  }
  if (error is UniversalBleException &&
      error.code == UniversalBleErrorCode.pluginException &&
      error.details is PluginExceptionDetails) {
    return error.details;
  }
  return error;
}

/// Legacy error parser for backward compatibility
String _errorParser(dynamic error) {
  if (error == null) {
    return "Failed";
  } else if (error is PlatformException) {
    return error.message ?? error.details ?? error.code ?? 'Unknown error';
  } else if (error is String) {
    return error;
  } else if (error is BleConnectionChange) {
    return _errorParser(error.error);
  } else if (error is UniversalBleException) {
    return error.message;
  } else {
    return error.toString();
  }
}
