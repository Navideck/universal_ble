import CoreBluetooth
import Foundation

#if os(macOS)
  import FlutterMacOS
#else
  import Flutter
#endif

// Run with ./darwin/test/run_peripheral_reliability_tests.sh; no radio required.
@main
struct PeripheralReliabilityTests {
  static func main() {
    // Optional ObjC delegates can silently stop dispatching if argument labels
    // change. Keep every restoration/registration selector compiler checked.
    _ = #selector(UniversalBlePeripheralPlugin.peripheralManager(_:didAdd:error:))
    _ = #selector(UniversalBlePeripheralPlugin.peripheralManager(_:willRestoreState:))
    _ = #selector(UniversalBlePeripheralPlugin.peripheralManager(_:central:didSubscribeTo:))
    _ = #selector(UniversalBlePeripheralPlugin.peripheralManager(_:central:didUnsubscribeFrom:))
    _ = #selector(UniversalBlePeripheralPlugin.peripheralManager(_:didReceiveRead:))
    _ = #selector(UniversalBlePeripheralPlugin.peripheralManager(_:didReceiveWrite:))
    precondition(Int64(19).toCBATTErrorCode() == .unlikelyError)
    testDeinitServiceCleanup()
    for value in ["1812", "00001812-0000-1000-8000-00805F9B34FB",
      "00001812-0000-1000-8000-00805f9b34fb", "180F"]
    {
      let uuid = UniversalBlePeripheralPlugin.advertisingServiceUuid(value)
      precondition(uuid.data.count == 2, "SIG services must use 16-bit advertising fields")
      precondition(uuid.uuid128Str == CBUUID(string: value).uuid128Str)
    }
    for value in ["12345678-1234-5678-9ABC-DEF012345678",
      "12345678-0000-1000-8000-00805F9B34FB"]
    {
      let uuid = UniversalBlePeripheralPlugin.advertisingServiceUuid(value)
      precondition(uuid.data.count == 16, "Do not truncate custom or 32-bit service UUIDs")
      precondition(uuid.uuid128Str == CBUUID(string: value).uuid128Str)
    }
    for value in ["2908", "00002908-0000-1000-8000-00805F9B34FB"] {
      let reference = PeripheralDescriptor(
        uuid: value, value: FlutterStandardTypedData(bytes: Data([3, 1])),
        permissions: [.readable]).toCBMutableDescriptor()
      precondition(reference.uuid.data.count == 2)
      precondition(reference.value as? Data == Data([3, 1]))
      // Native restoration reconstructs this descriptor before calling Dart.
      let restored = CBMutableDescriptor(type: reference.uuid, value: nil)
      precondition(restored.uuid.uuidString == "2908")
    }
    var queue = PeripheralNotificationQueue<Int>()
    var delivered = [Int]()
    var settled = [Int]()
    queue.append(1)
    queue.drain({ _ in false }, onSent: { settled.append($0) })
    queue.append(2)
    queue.drain({
      delivered.append($0)
      return true
    }, onSent: { settled.append($0) })
    precondition(delivered.isEmpty, "New release must not bypass blocked press")
    precondition(settled.isEmpty, "A blocked element is not settled until it is sent")
    precondition(queue.pending.count == 2, "A refused element stays queued")
    queue.resume()
    queue.drain({
      delivered.append($0)
      return true
    }, onSent: { settled.append($0) })
    precondition(delivered == [1, 2])
    precondition(settled == [1, 2], "Each accepted element is reported exactly once")
    queue.append(3)
    queue.drain { _ in false }
    let dropped = queue.removeAll { $0 == 3 }
    precondition(dropped == [3], "removeAll(where:) must return what it discarded")
    queue.append(4)
    queue.drain({
      delivered.append($0)
      return true
    }, onSent: { settled.append($0) })
    precondition(delivered == [1, 2, 4], "Old session input must be discarded")
    precondition(settled == [1, 2, 4], "A discarded element is never reported as sent")

    var cleared = PeripheralNotificationQueue<Int>()
    cleared.append(7)
    cleared.append(8)
    let removedAll = cleared.removeAll()
    precondition(removedAll == [7, 8], "removeAll must return what it discarded")
    precondition(cleared.isEmpty && cleared.pending.isEmpty)
    cleared.append(9)
    cleared.drain({ $0 == 9 }, onSent: { settled.append($0) })
    precondition(settled == [1, 2, 4, 9], "The queue must be reusable after removal")

    var headIndexed = PeripheralNotificationQueue<Int>()
    for value in 0..<200 { headIndexed.append(value) }
    var drained = [Int]()
    headIndexed.drain({
      drained.append($0)
      return true
    })
    precondition(drained == Array(0..<200) && headIndexed.isEmpty)
    precondition(headIndexed.pending.isEmpty)

    var reports = PeripheralNotificationQueue<(central: Int, characteristic: Int)>()
    reports.append((1, 1))
    reports.append((1, 2))
    reports.append((2, 1))
    reports.drain { _ in false }
    reports.removeAll { $0.central == 1 && $0.characteristic == 1 }
    reports.resume()
    var remaining = [Int]()
    reports.drain { remaining.append($0.central * 10 + $0.characteristic); return true }
    precondition(remaining == [12, 21], "Unsubscribe must preserve other reports and clients")

    let input = PeripheralCharacteristic(
      uuid: "2A4D", properties: [.read, .notify],
      permissions: [.readEncryptionRequired], value: FlutterStandardTypedData(bytes: Data([0, 0])),
      instanceId: "consumerInput", requireEncryptedNotifications: true)
    let cbInput = input.toCBCharacteristic()
    precondition(cbInput.value == nil)
    precondition(cbInput.properties.contains(.notifyEncryptionRequired))
    precondition(!cbInput.properties.contains(.notify))
    let output = PeripheralCharacteristic(
      uuid: "2A4D", properties: [.read, .write],
      permissions: [.readable, .writeable], value: FlutterStandardTypedData(bytes: Data([0])),
      instanceId: "keyboardOutput")
    precondition(output.toCBCharacteristic().value == nil)
    let staticRead = PeripheralCharacteristic(
      uuid: "2A4B", properties: [.read],
      permissions: [.readable], value: FlutterStandardTypedData(bytes: Data([1, 2])))
    precondition(staticRead.toCBCharacteristic().value == Data([1, 2]))

    let service = PeripheralService(uuid: "1812", primary: true, characteristics: [input, output])
      .toCBService()
    let registry = PeripheralServiceRegistry()
    registry.restore(
      service,
      identities: [
        ["uuid": "2A4D", "instanceId": "consumerInput"],
        ["uuid": "2A4D", "instanceId": "keyboardOutput"],
      ])
    precondition(
      registry.characteristic("2A4D", instanceId: "consumerInput") === service.characteristics![0])
    precondition(
      registry.characteristic("2A4D", instanceId: "keyboardOutput") === service.characteristics![1])
    registry.register(
      service, modelCharacteristics: [input, output],
      mutableCharacteristics: service.characteristics!)
    precondition(registry.allServices.count == 1, "Rebinding must reuse restored service")
    precondition(registry.service("00001812-0000-1000-8000-00805F9B34FB") === service)
    precondition(
      registry.characteristic("00002a4d-0000-1000-8000-00805f9b34fb", instanceId: "consumerInput")
        === service.characteristics![0])
    registry.remove(service)
    precondition(registry.characteristic("2A4D", instanceId: "consumerInput") == nil)
    testServiceRegistrationOrder(input: input, output: output)
    testRestoredServiceDeduplication(input: input, output: output)
    testServiceCleanupState()
    testWriteRequests()
    testNotificationAcceptance()
    print("Peripheral native reliability checks passed")
  }

  static func testRestoredServiceDeduplication(
    input: PeripheralCharacteristic, output: PeripheralCharacteristic
  ) {
    let info1 = PeripheralService(uuid: "180A", primary: true, characteristics: []).toCBService()
    let hid1 = PeripheralService(uuid: "1812", primary: true, characteristics: [input, output])
      .toCBService()
    let battery1 = PeripheralService(uuid: "180F", primary: true, characteristics: []).toCBService()
    let extra = PeripheralService(
      uuid: "7D2F0002-0000-1000-8000-00805F9B34FB", primary: true, characteristics: []
    ).toCBService()
    let info2 = PeripheralService(
      uuid: "0000180a-0000-1000-8000-00805f9b34fb", primary: true, characteristics: []
    ).toCBService()
    let hid2 = PeripheralService(
      uuid: "00001812-0000-1000-8000-00805f9b34fb", primary: true, characteristics: [input, output]
    ).toCBService()

    let (kept, duplicates) = PeripheralServiceRegistry.deduplicateRestoredServices([
      info1, hid1, battery1, extra, info2, hid2,
    ])
    precondition(kept.count == 4, "Each unique service UUID must be kept once")
    precondition(kept[0] === info1 && kept[1] === hid1 && kept[2] === battery1 && kept[3] === extra)
    precondition(duplicates.count == 2, "Later duplicate copies must be returned for removal")
    precondition(duplicates[0] === info2 && duplicates[1] === hid2)

    let (subscribedKept, subscribedDuplicates) =
      PeripheralServiceRegistry.deduplicateRestoredServices(
        [info1, hid1, battery1, extra, info2, hid2],
        hasSubscribers: { $0 === info2 })
    precondition(
      subscribedKept.count == 4 && subscribedKept[0] === info2
        && subscribedKept[1] === hid1 && subscribedKept[2] === battery1
        && subscribedKept[3] === extra,
      "A subscribed duplicate replaces an unsubscribed copy without changing its publication slot")
    precondition(
      subscribedDuplicates.count == 2 && subscribedDuplicates[0] === info1
        && subscribedDuplicates[1] === hid2)

    let (uniqueKept, uniqueDuplicates) = PeripheralServiceRegistry.deduplicateRestoredServices([
      info2, hid2, battery1,
    ])
    precondition(uniqueKept.count == 3 && uniqueDuplicates.isEmpty)
  }

  static func testDeinitServiceCleanup() {
    precondition(UniversalBlePeripheralPlugin.shouldRemoveServicesOnDeinit(restorationIdentifier: nil))
    precondition(
      !UniversalBlePeripheralPlugin.shouldRemoveServicesOnDeinit(
        restorationIdentifier: "com.example.peripheral.restoration"))
    let first = PeripheralService(uuid: "180A", primary: true, characteristics: []).toCBService()
    let second = PeripheralService(uuid: "180F", primary: true, characteristics: []).toCBService()
    var removed = [CBMutableService]()
    UniversalBlePeripheralPlugin.removeServicesOnDeinit(
      restorationIdentifier: nil,
      registeredServices: [first],
      pendingServices: [second, first],
      remove: { removed.append($0) })
    precondition(
      removed.count == 2 && removed[0] === first && removed[1] === second,
      "Non-restoration teardown must remove only this engine's services once each")
    removed.removeAll()
    UniversalBlePeripheralPlugin.removeServicesOnDeinit(
      restorationIdentifier: "com.example.peripheral.restoration",
      registeredServices: [first],
      pendingServices: [second],
      remove: { removed.append($0) })
    precondition(removed.isEmpty, "Restoration teardown must preserve published services")
  }

  static func testServiceCleanupState() {
    let first = PeripheralService(uuid: "180A", primary: true, characteristics: []).toCBService()
    let second = PeripheralService(uuid: "180F", primary: true, characteristics: []).toCBService()
    var cleanup = PeripheralServiceCleanupState()

    cleanup.deferRemoval(first)
    cleanup.deferRemoval(first)
    cleanup.deferRemoval(second)
    precondition(cleanup.pendingRemovals.count == 2)
    precondition(cleanup.pendingRemovalUUIDs == [first.uuid.uuid128Str, second.uuid.uuid128Str])
    precondition(cleanup.persistedCleanup.pendingRemovalUUIDs == cleanup.pendingRemovalUUIDs)
    if case .removals(let removals) = cleanup.takePowerOnCleanup() {
      precondition(removals.count == 2 && removals[0] === first && removals[1] === second)
    } else {
      preconditionFailure("Deferred removals must run in order on the next power-on")
    }
    precondition(cleanup.persistedCleanup.pendingRemovalUUIDs.isEmpty)
    if case .none = cleanup.takePowerOnCleanup() {} else {
      preconditionFailure("Cleanup must be consumed once")
    }

    // Deferred removals survive an engine teardown: the next engine restores
    // the intent by UUID and removes the restored service instead of adopting it.
    cleanup.deferRemoval(first)
    let persistedRemoval = cleanup.persistedCleanup
    cleanup.discardPendingRemovals()
    var next = PeripheralServiceCleanupState()
    next.restorePersisted(persistedRemoval)
    precondition(next.isPendingRemoval(of: first))
    precondition(!next.isPendingRemoval(of: second))
    var normalized = PeripheralServiceCleanupState()
    normalized.restorePersisted(
      .init(
        resetRequested: false,
        pendingRemovalUUIDs: ["180A", "0000180a-0000-1000-8000-00805f9b34fb"]))
    precondition(normalized.pendingRemovalUUIDs == [first.uuid.uuid128Str])
    normalized.completePendingRemoval(of: first)
    precondition(normalized.pendingRemovalUUIDs.isEmpty)
    precondition(!next.beginRestoration())
    precondition(next.pendingRemovals.isEmpty && next.isPendingRemoval(of: first))
    let restoredFirst = PeripheralService(uuid: "180A", primary: true, characteristics: [])
      .toCBService()
    next.deferRemoval(restoredFirst)
    if case .removals(let removals) = next.takePowerOnCleanup() {
      precondition(removals.count == 1 && removals[0] === restoredFirst)
    } else {
      preconditionFailure("Restored pending removals must run on power-on")
    }
    precondition(next.persistedCleanup.pendingRemovalUUIDs.isEmpty)

    // Displaced duplicate removal must not mark the UUID as pending removal.
    cleanup.deferRemoval(first, recordRemovalUUID: false)
    precondition(cleanup.pendingRemovalUUIDs.isEmpty)
    if case .removals(let removals) = cleanup.takePowerOnCleanup() {
      precondition(removals.count == 1 && removals[0] === first)
    } else {
      preconditionFailure("Duplicate removal must still run on power-on")
    }
    precondition(cleanup.persistedCleanup.pendingRemovalUUIDs.isEmpty)

    cleanup.requestClearWhileNotReady()
    precondition(cleanup.persistedCleanup.resetRequested)
    var restoredClear = PeripheralServiceCleanupState()
    restoredClear.restorePersisted(cleanup.persistedCleanup)
    precondition(restoredClear.beginRestoration(), "Clear before restoration must discard restored services")
    precondition(restoredClear.needsResetBeforeReadd)
    if case .resetAll = restoredClear.takePowerOnCleanup() {} else {
      preconditionFailure("Restoration must preserve the pending native reset")
    }
    precondition(!restoredClear.needsResetBeforeReadd && restoredClear.persistedCleanup.resetRequested == false)

    cleanup.deferRemoval(first)
    cleanup.adapterLost()
    precondition(
      cleanup.pendingRemovals.isEmpty && cleanup.pendingRemovalUUIDs.isEmpty
        && cleanup.needsResetBeforeReadd && cleanup.persistedCleanup.resetRequested)
    if case .resetAll = cleanup.takePowerOnCleanup() {} else {
      preconditionFailure("Adapter loss must reset before re-adding models")
    }

    cleanup.requestClearWhileNotReady()
    cleanup.clearWhileReady()
    precondition(!cleanup.needsResetBeforeReadd && !cleanup.persistedCleanup.resetRequested)
    if case .none = cleanup.takePowerOnCleanup() {} else {
      preconditionFailure("Clearing while ready must not schedule another reset")
    }

    cleanup.deferRemoval(first)
    precondition(!cleanup.beginRestoration())
    precondition(cleanup.pendingRemovals.isEmpty && !cleanup.needsResetBeforeReadd)
    precondition(
      cleanup.isPendingRemoval(of: first),
      "Restoration must retain pending removal UUIDs for restored services")
  }

  static func testServiceRegistrationOrder(
    input: PeripheralCharacteristic, output: PeripheralCharacteristic
  ) {
    let information = PeripheralService(uuid: "180A", primary: true, characteristics: [])
    let battery = PeripheralService(uuid: "180F", primary: true, characteristics: [])
    let hid = PeripheralService(uuid: "1812", primary: true, characteristics: [input, output])
    var models = PeripheralServiceModels()
    for model in [information, battery, hid] { models.set(model) }
    let initialOrder = models.values.map { CBUUID(string: $0.uuid).uuid128Str }
    let registry = PeripheralServiceRegistry()
    for _ in 0..<3 {
      // Adapter loss clears native objects, but retains the model order used
      // by the next poweredOn registration pass.
      registry.clear()
      for model in models.values {
        let service = model.toCBService()
        registry.register(
          service, modelCharacteristics: model.characteristics,
          mutableCharacteristics: service.characteristics ?? [])
      }
      precondition(registry.allServices.map { $0.uuid.uuid128Str } == initialOrder)
    }
    let reboundBattery = PeripheralService(
      uuid: "0000180f-0000-1000-8000-00805f9b34fb", primary: true, characteristics: [])
    models.set(reboundBattery)
    precondition(models.values.map { CBUUID(string: $0.uuid).uuid128Str } == initialOrder)
    models.remove("0000180F-0000-1000-8000-00805F9B34FB")
    precondition(models.values.map { $0.uuid } == ["180A", "1812"])
    models.set(battery)
    precondition(models.values.map { $0.uuid } == ["180A", "1812", "180F"])
    models.removeAll()
    precondition(models.values.isEmpty)

    let restoredHid = hid.toCBService()
    let restoredBattery = battery.toCBService()
    registry.clear()
    for service in [restoredHid, restoredBattery] {
      models.reserve(service.uuid.uuidString)
      registry.restore(
        service, identities: service === restoredHid
          ? [["uuid": "2A4D", "instanceId": "consumerInput"],
            ["uuid": "2A4D", "instanceId": "keyboardOutput"]] : [])
    }
    // Dart can rebind in a different order from native restoration. Keep the
    // native publication order and characteristic identities in either case.
    for model in [battery, hid] {
      models.set(model)
      let service = registry.service(model.uuid)!
      registry.register(
        service, modelCharacteristics: model.characteristics,
        mutableCharacteristics: service.characteristics ?? [])
    }
    precondition(models.values.map { $0.uuid } == ["1812", "180F"])
    precondition(registry.service("1812") === restoredHid)
    precondition(
      registry.characteristic("2A4D", instanceId: "consumerInput")
        === restoredHid.characteristics![0])
    precondition(
      registry.characteristic("2A4D", instanceId: "keyboardOutput")
        === restoredHid.characteristics![1])
    models.reserve("180A")
    models.remove("180A")
    models.set(information)
    precondition(models.values.map { $0.uuid } == ["1812", "180F", "180A"])
  }

  static func testWriteRequests() {
    var generation = 0
    var events = [() -> Void]()
    var completions = [(Result<PeripheralWriteRequestResult?, PigeonError>) -> Void]()
    var mutations = [Int]()
    var responses = [(request: Int, status: CBATTError.Code)]()
    func receive(_ requests: [Int]) {
      let capturedGeneration = generation
      UniversalBlePeripheralPlugin.handleWriteRequests(
        requests,
        isCurrent: { capturedGeneration == generation },
        emit: { events.append($0) },
        dispatch: { request, completion in
          mutations.append(request)
          completions.append(completion)
        },
        respond: { responses.append(($0, $1)) })
    }
    receive([])
    precondition(events.isEmpty && mutations.isEmpty && responses.isEmpty)
    receive([1, 2])
    precondition(events.isEmpty && mutations.isEmpty && completions.isEmpty)
    precondition(responses.count == 1 && responses[0].request == 1)
    precondition(responses[0].status == .requestNotSupported)

    receive([3])
    events.removeFirst()()
    precondition(mutations == [3] && responses.count == 1)
    completions.removeFirst()(.success(nil))
    precondition(responses.count == 2 && responses[1].status == .success)

    receive([4])
    events.removeFirst()()
    completions.removeFirst()(.success(PeripheralWriteRequestResult(
      status: Int64(CBATTError.Code.writeNotPermitted.rawValue))))
    precondition(responses.count == 3 && responses[2].status == .writeNotPermitted)

    receive([5])
    events.removeFirst()()
    completions.removeFirst()(.failure(PigeonError(code: "test", message: nil, details: nil)))
    precondition(responses.count == 4 && responses[3].status == .requestNotSupported)

    receive([6])
    generation += 1  // Adapter/service loss while an event waits for Dart.
    events.removeFirst()()
    precondition(mutations == [3, 4, 5] && completions.isEmpty)
    precondition(responses.count == 5 && responses[4].status == .requestNotSupported)

    receive([7])
    events.removeFirst()()
    generation += 1  // Adapter/service loss during an asynchronous Dart handler.
    completions.removeFirst()(.success(nil))
    precondition(mutations == [3, 4, 5, 7])
    precondition(responses.count == 6 && responses[5].status == .requestNotSupported)
    precondition(responses.map { $0.request } == [1, 3, 4, 5, 6, 7])
    precondition(events.isEmpty && completions.isEmpty)

    // Stale GATT cache safety checks (Issue #365):
    // When CoreBluetooth returns an attribute of the wrong class (e.g. CBService inside characteristics),
    // safe accessors must not trap with "NSArray element failed to match the Swift Array Element type".
    class MockCorruptedAttributeContainer: NSObject {
      @objc var characteristics: NSArray

      init(characteristics: NSArray) {
        self.characteristics = characteristics
        super.init()
      }
    }

    let serviceClass = NSClassFromString("CBService") as! NSObject.Type
    let fakeService = serviceClass.init()
    let corruptedContainer = MockCorruptedAttributeContainer(
      characteristics: NSArray(array: [fakeService])
    )
    let charAttrs: GattAttributeArray<CBCharacteristic> = corruptedContainer.gattAttributeArray(forKey: "characteristics")
    precondition(charAttrs.hasForeign, "Must detect foreign attribute in characteristics")
    precondition(charAttrs.foreignClassNames.contains("CBService"), "Must report CBService as foreign")
    precondition(charAttrs.attributes?.isEmpty == true, "Must filter out invalid characteristics")

    // Empty or unset attributes return nil without marking foreign
    let emptyContainer = NSObject()
    let unsetAttrs: GattAttributeArray<CBCharacteristic> = emptyContainer.gattAttributeArray(forKey: "characteristics")
    precondition(!unsetAttrs.hasForeign)
    precondition(unsetAttrs.attributes == nil)

    // PigeonError preservation in toFlutterError
    let customError = PigeonError(code: "custom", message: "msg", details: "det")
    let converted = customError.toFlutterError()
    precondition(converted.code == "custom" && converted.message == "msg" && (converted.details as? String) == "det")
  }

  static func testNotificationAcceptance() {
    let deviceId = "11111111-2222-3333-4444-555555555555"
    let characteristicId = "2a4d"
    let serviceId = "180d"
    let enable = CharacteristicNotifyFuture(
      deviceId: deviceId,
      characteristicId: characteristicId,
      serviceId: serviceId,
      requestsEnable: true,
      result: { _ in }
    )
    let disable = CharacteristicNotifyFuture(
      deviceId: deviceId,
      characteristicId: characteristicId,
      serviceId: serviceId,
      requestsEnable: false,
      result: { _ in }
    )
    precondition(UniversalBleNotificationDelivery.acceptsValue(
      isNotifying: false,
      pendingRequests: [enable],
      deviceId: deviceId.lowercased(),
      characteristicId: characteristicId,
      serviceId: serviceId
    ))
    precondition(!UniversalBleNotificationDelivery.acceptsValue(
      isNotifying: false,
      pendingRequests: [disable],
      deviceId: deviceId,
      characteristicId: characteristicId,
      serviceId: serviceId
    ))
    precondition(UniversalBleNotificationDelivery.acceptsValue(
      isNotifying: true,
      pendingRequests: [CharacteristicNotifyFuture](),
      deviceId: deviceId,
      characteristicId: characteristicId,
      serviceId: serviceId
    ))
  }
}
