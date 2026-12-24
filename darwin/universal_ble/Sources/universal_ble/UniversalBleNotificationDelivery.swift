import Foundation

/// A pending request to change a characteristic's notification or indication
/// state, waiting for CoreBluetooth's confirmation callback.
protocol NotificationStateRequest {
  var deviceId: String { get }
  var characteristicId: String { get }
  var serviceId: String? { get }
  /// Whether the request enables values rather than disabling them.
  var requestsEnable: Bool { get }
}

extension NotificationStateRequest {
  /// Whether this request belongs to the given characteristic instance.
  /// Device IDs are case-insensitive addresses; characteristic and service
  /// UUIDs arrive in canonical lower-case form.
  func matches(deviceId: String, characteristicId: String, serviceId: String?) -> Bool {
    self.deviceId.caseInsensitiveCompare(deviceId) == .orderedSame &&
      self.characteristicId == characteristicId &&
      self.serviceId == serviceId
  }
}

/// Whether a value CoreBluetooth delivered for a characteristic belongs to an
/// active subscription.
///
/// `CBCharacteristic.isNotifying` becomes `true` only when
/// `peripheral(_:didUpdateNotificationStateFor:error:)` is delivered. A
/// peripheral may notify from its CCC enable handler as soon as it processes
/// the write, and CoreBluetooth can deliver that value through
/// `peripheral(_:didUpdateValueFor:error:)` first. Treating a pending enable
/// request as subscribed forwards the value instead of dropping it, as Windows
/// does by installing its handler before the CCC write (#422).
enum UniversalBleNotificationDelivery {
  static func acceptsValue(isNotifying: Bool, pendingEnable: Bool) -> Bool {
    isNotifying || pendingEnable
  }

  /// Whether a value should reach Dart: either the characteristic is notifying
  /// or `pendingRequests` holds an enable request for this exact
  /// characteristic instance.
  static func acceptsValue<Request: NotificationStateRequest>(
    isNotifying: Bool,
    pendingRequests: [Request],
    deviceId: String,
    characteristicId: String,
    serviceId: String?
  ) -> Bool {
    let pendingEnable = pendingRequests.contains { request in
      request.requestsEnable &&
        request.matches(
          deviceId: deviceId,
          characteristicId: characteristicId,
          serviceId: serviceId
        )
    }
    return acceptsValue(isNotifying: isNotifying, pendingEnable: pendingEnable)
  }
}
