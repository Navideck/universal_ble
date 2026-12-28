// UniversalBleNotificationDelivery on its own — no Flutter, no CoreBluetooth.
// Run Tests/run_notification_delivery_test.sh on a Mac.
import Foundation

var failures = 0
var checks = 0
func check(_ ok: Bool, _ what: String, line: Int = #line) {
  checks += 1
  if ok { print("ok    \(what)") } else { failures += 1; print("FAIL  \(what)  (line \(line))") }
}

struct Request: NotificationStateRequest {
  let deviceId: String
  let characteristicId: String
  let serviceId: String?
  let requestsEnable: Bool
}

let device = "11111111-2222-3333-4444-555555555555"
let characteristic = "2a4d"
let service = "180d"

func request(
  deviceId: String = device,
  characteristicId: String = characteristic,
  serviceId: String? = service,
  enable: Bool = true
) -> Request {
  Request(
    deviceId: deviceId,
    characteristicId: characteristicId,
    serviceId: serviceId,
    requestsEnable: enable
  )
}

func accepts(
  isNotifying: Bool,
  _ pending: [Request],
  deviceId: String = device,
  characteristicId: String = characteristic,
  serviceId: String? = service
) -> Bool {
  UniversalBleNotificationDelivery.acceptsValue(
    isNotifying: isNotifying,
    pendingRequests: pending,
    deviceId: deviceId,
    characteristicId: characteristicId,
    serviceId: serviceId
  )
}

// 1. Without a subscription, only the characteristic's own isNotifying flag
//    admits values.
check(
  !accepts(isNotifying: false, []),
  "baseline: a value before any subscription is refused"
)
check(
  accepts(isNotifying: true, []),
  "baseline: a value on an active subscription is accepted"
)

// 2. issue #422: the value sent from a CCC enable handler can arrive before
//    didUpdateNotificationStateFor, while isNotifying is still false.
check(
  accepts(isNotifying: false, [request()]),
  "early value: a pending enable for this characteristic is accepted"
)
check(
  accepts(isNotifying: false, [request(deviceId: device.lowercased())]),
  "early value: the device id is matched case-insensitively"
)

// 3. Only enabling requests grant early delivery; a pending disable does not
//    change the existing isNotifying rule.
check(
  !accepts(isNotifying: false, [request(enable: false)]),
  "pending disable: does not make a non-notifying characteristic accept"
)
check(
  accepts(isNotifying: true, [request(enable: false)]),
  "pending disable: still accepts while isNotifying is true"
)

// 4. A pending enable covers exactly one characteristic instance.
check(
  !accepts(isNotifying: false, [request(characteristicId: "2a4e")]),
  "scoping: another characteristic is refused"
)
check(
  !accepts(isNotifying: false, [request(serviceId: "180f")]),
  "scoping: another service with the same characteristic is refused"
)
check(
  !accepts(isNotifying: false, [request(serviceId: nil)]),
  "scoping: a missing service does not match a named service"
)
check(
  accepts(isNotifying: false, [request(serviceId: nil)], serviceId: nil),
  "scoping: matching missing services are accepted"
)
check(
  !accepts(isNotifying: false, [request(deviceId: "other-device")]),
  "scoping: another device is refused"
)

// 5. Any matching enable among unrelated pending requests is enough.
check(
  accepts(
    isNotifying: false,
    [request(enable: false), request(characteristicId: "2a4e"), request()]
  ),
  "multiple: one matching enable is accepted"
)
check(
  !accepts(
    isNotifying: false,
    [request(enable: false), request(serviceId: "180f"), request(deviceId: "other-device")]
  ),
  "multiple: no matching enable is refused"
)

// 6. The directly supplied pending flag follows the same rule.
check(
  UniversalBleNotificationDelivery.acceptsValue(isNotifying: false, pendingEnable: true),
  "flag: pending enable accepts while not notifying"
)
check(
  !UniversalBleNotificationDelivery.acceptsValue(isNotifying: false, pendingEnable: false),
  "flag: no pending enable refuses while not notifying"
)
check(
  UniversalBleNotificationDelivery.acceptsValue(isNotifying: true, pendingEnable: false),
  "flag: notifying accepts without a pending enable"
)

print("\(checks - failures)/\(checks) passed")
exit(failures == 0 ? 0 : 1)
