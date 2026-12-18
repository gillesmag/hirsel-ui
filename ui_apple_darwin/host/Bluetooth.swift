#if HIRSEL_BLUETOOTH
import AppKit
import CoreBluetooth

// CoreBluetooth raises an Objective-C exception for malformed UUID text.
func bluetoothUUID(_ text: String) throws -> CBUUID {
    let short = [4, 8].contains(text.utf8.count) && text.utf8.allSatisfy {
        (48...57).contains($0) || (65...70).contains($0) || (97...102).contains($0)
    }
    guard short || (text.utf8.count == 36 && UUID(uuidString: text) != nil) else { throw Failure.invalid }
    return CBUUID(string: text)
}

private struct Accessory: Encodable, Sendable {
    let token: UInt32
    let name: String
    let signal_dbm: Int
}

// Delegate calls use the main queue. A new manager for each request keeps
// callbacks for a cancelled connection out of its successor.
@MainActor
private final class BluetoothRequest: NSObject, @preconcurrency CBCentralManagerDelegate, @preconcurrency CBPeripheralDelegate {
    private let ready = Response<DeviceAccess>()
    private let read = Response<Data>()
    private var central: CBCentralManager?
    private var connected: CBPeripheral?
    private var service: CBUUID?
    private var characteristic: CBUUID?
    private var discovered: [UUID: Accessory] = [:]
    private static var next: UInt32 = 0

    func prepare() async throws -> DeviceAccess {
        try await ready.wait(seconds: 120) {
            central = CBCentralManager(delegate: self, queue: .main,
                                       options: [CBCentralManagerOptionShowPowerAlertKey: false])
        }
    }

    func close() {
        ready.fail(.cancelled)
        read.fail(.cancelled)
        if let central, central.state == .poweredOn {
            if central.isScanning { central.stopScan() }
            if let connected { central.cancelPeripheralConnection(connected) }
        }
        connected?.delegate = nil
        central?.delegate = nil
        connected = nil
        central = nil
    }

    func centralManagerDidUpdateState(_ central: CBCentralManager) {
        let status = BluetoothService.status()
        if status != .notDetermined { ready.resolve(status) }
        if central.state != .poweredOn { read.fail(.unavailable) }
    }

    func nearby(_ service: CBUUID, seconds: Int) async throws -> [UUID: Accessory] {
        guard let central, central.state == .poweredOn else { throw Failure.unavailable }
        self.service = service
        central.scanForPeripherals(withServices: [service])
        let deadline = ContinuousClock.now.advanced(by: .seconds(seconds))
        while ContinuousClock.now < deadline && discovered.count < 50 {
            try await Task.sleep(for: .milliseconds(100))
            guard central.state == .poweredOn else { throw Failure.unavailable }
        }
        central.stopScan()
        try BluetoothService.status().require()
        return discovered
    }

    func centralManager(_ central: CBCentralManager, didDiscover peripheral: CBPeripheral,
                        advertisementData: [String: Any], rssi RSSI: NSNumber) {
        guard central.isScanning, discovered.count < 50, discovered[peripheral.identifier] == nil,
              Self.next < .max else { return }
        let name = advertisementData[CBAdvertisementDataLocalNameKey] as? String ?? peripheral.name ?? ""
        Self.next += 1
        discovered[peripheral.identifier] = Accessory(token: Self.next, name: String(name.prefix(128)),
                                                       signal_dbm: RSSI.intValue)
    }

    func value(id: UUID, service: CBUUID, characteristic: CBUUID) async throws -> Data {
        guard let central, central.state == .poweredOn else { throw Failure.unavailable }
        guard let peripheral = central.retrievePeripherals(withIdentifiers: [id]).first else { throw Failure.notFound }
        connected = peripheral
        self.service = service
        self.characteristic = characteristic
        peripheral.delegate = self
        return try await read.wait(seconds: 15) { central.connect(peripheral) }
    }

    func centralManager(_ central: CBCentralManager, didConnect peripheral: CBPeripheral) {
        guard connected === peripheral, let service else { return }
        peripheral.discoverServices([service])
    }

    func centralManager(_ central: CBCentralManager, didFailToConnect peripheral: CBPeripheral, error: Error?) {
        read.fail(.unavailable)
    }

    func centralManager(_ central: CBCentralManager, didDisconnectPeripheral peripheral: CBPeripheral, error: Error?) {
        read.fail(.unavailable)
    }

    func peripheral(_ peripheral: CBPeripheral, didDiscoverServices error: Error?) {
        guard connected === peripheral, error == nil, let characteristic,
              let selected = peripheral.services?.first(where: { $0.uuid == service }) else {
            read.fail(.notFound)
            return
        }
        peripheral.discoverCharacteristics([characteristic], for: selected)
    }

    func peripheral(_ peripheral: CBPeripheral, didDiscoverCharacteristicsFor service: CBService, error: Error?) {
        guard connected === peripheral, error == nil, service.uuid == self.service,
              let field = service.characteristics?.first(where: { $0.uuid == characteristic }) else {
            read.fail(.notFound)
            return
        }
        guard field.properties.contains(.read) else { read.fail(.notAllowed); return }
        peripheral.readValue(for: field)
    }

    func peripheral(_ peripheral: CBPeripheral, didUpdateValueFor field: CBCharacteristic, error: Error?) {
        guard connected === peripheral, field.uuid == characteristic, field.service?.uuid == service else { return }
        guard error == nil, let data = field.value else { read.fail(.failed); return }
        guard data.count <= 512 else { read.fail(.overflow); return }
        read.resolve(data)
    }
}

@MainActor
@objc(happle_BluetoothV1)
final class BluetoothService: Service {
    private var active: BluetoothRequest?
    private var peers: [UInt32: UUID] = [:]
    private var advertised: CBUUID?

    static func status() -> DeviceAccess {
        if let missing = AppAccess.missing("NSBluetoothAlwaysUsageDescription", sandbox: "com.apple.security.device.bluetooth") {
            return missing
        }
        switch CBManager.authorization {
        case .allowedAlways: return .authorized
        case .notDetermined: return .notDetermined
        case .restricted: return .restricted
        default: return .denied
        }
    }

    override func stopListening() {
        active?.close()
        peers.removeAll()
        advertised = nil
    }

    override func perform(_ method: UInt32, data: Data, window: NSWindow) async throws -> Data {
        var input = Input(data)
        if method == 1 || method == 2 {
            try input.end()
            if method == 1 || Self.status() != .notDetermined { return Self.status().data }
        }
        guard active == nil else { throw Failure.busy }
        let request = BluetoothRequest()
        active = request
        defer {
            request.close()
            active = nil
        }
        switch method {
        case 2: return try await request.prepare().data
        case 3:
            let service = try bluetoothUUID(input.string(limit: 36))
            let seconds = try input.count()
            try input.end()
            guard (1...15).contains(seconds) else { throw Failure.invalid }
            try Self.status().require()
            try await request.prepare().require()
            let found = try await request.nearby(service, seconds: seconds)
            try Task.checkCancellation()
            peers = Dictionary(uniqueKeysWithValues: found.map { ($0.value.token, $0.key) })
            advertised = service
            return try encoded(found.values.sorted { $0.token < $1.token })
        case 4:
            let token = UInt32(try input.count())
            let field = try bluetoothUUID(input.string(limit: 36))
            try input.end()
            guard let id = peers[token], let advertised else { throw Failure.notFound }
            try Self.status().require()
            try await request.prepare().require()
            return try await request.value(id: id, service: advertised, characteristic: field)
        case 5:
            try input.end()
            peers.removeAll()
            advertised = nil
            return Data()
        default: throw Failure.unsupported
        }
    }
}
#endif
