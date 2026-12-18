// No TCC prompts, active keyboard registrations, data store writes or
// screen, camera, microphone, contacts, calendar or BLE access.
#if HIRSEL_ALL_TESTS
import AppKit
import CoreLocation
import CoreSpotlight

private func word(_ n: Int) -> Data { withUnsafeBytes(of: UInt32(n).littleEndian) { Data($0) } }
private func field(_ s: String) -> Data { word(s.utf8.count) + Data(s.utf8) }

@MainActor private func rejects(_ failure: Failure, _ operation: () async throws -> Void) async throws {
    do {
        try await operation()
        fatalError("Expected \(failure)")
    } catch let error as Failure {
        precondition(error == failure, "Expected \(failure), got \(error)")
    }
}

@MainActor
private final class Shortcuts: ShortcutRegistry {
    var pressed: (@MainActor () -> Void)?
    var removed = 0

    func register(scan: UInt32, modifiers: UInt32, pressed: @escaping @MainActor () -> Void) throws -> UInt32 {
        precondition(scan == 8 && modifiers != 0 && self.pressed == nil)
        self.pressed = pressed
        return 42
    }

    func unregister(_ token: UInt32) {
        precondition(token == 42 && pressed != nil)
        pressed = nil
        removed += 1
    }
}

@MainActor
private func checkShortcuts(_ w: NSWindow) async throws {
    let fake = Shortcuts()
    let keys = HotKeyService()
    keys.registry = fake
    var actions: [UInt32] = []
    keys.start { action, data in
        precondition(data.length == 0)
        actions.append(action)
    }
    for mask in [0, 1, 16, 255] {
        try await rejects(.invalid) {
            _ = try await keys.perform(1, data: word(17) + word(8) + word(mask), window: w)
        }
    }
    let chord = word(17) + word(8) + word(10)
    _ = try await keys.perform(1, data: chord, window: w)
    try await rejects(.conflict) { _ = try await keys.perform(1, data: chord, window: w) }
    fake.pressed?()
    precondition(actions == [17])
    _ = try await keys.perform(2, data: word(17), window: w)
    precondition(fake.removed == 1)
    _ = try await keys.perform(1, data: chord, window: w)
    keys.invalidate()
    precondition(fake.removed == 2 && fake.pressed == nil)
}

@MainActor
private func checkMedia(_ w: NSWindow) async throws {
    let capture = CapturedData()
    let first = try capture.keep(Data([1, 2, 3]), type: "public.jpeg")
    let info = try JSONDecoder().decode(CapturedData.Info.self, from: first)
    let id = word(Int(info.revision))
    let body = try capture.perform(1001, id + word(1) + word(2))
    precondition(body == Data([2, 3]))
    try await rejects(.invalid) { _ = try capture.perform(1001, id + word(2) + word(2)) }
    try await rejects(.invalid) { _ = try capture.perform(1001, id + word(0) + word(0)) }
    _ = try capture.keep(Data([42]), type: "com.apple.m4a-audio", duration: 10)
    try await rejects(.notFound) { _ = try capture.perform(1002, id) }
    let other = CapturedData()
    try await rejects(.notFound) { _ = try other.perform(1001, id + word(0) + word(1)) }
    let url: URL
    do {
        let file = try RecordingFile(extension: "mp4")
        url = file.url
        try body.write(to: url)
        let chunk = try await file.read()
        precondition(chunk == body)
    }
    precondition(!FileManager.default.fileExists(atPath: url.deletingLastPathComponent().path))
    let screen = ScreenService()
    try await rejects(.invalid) { _ = try await screen.perform(3, data: word(0), window: w) }
    precondition(!w.isVisible)
    try await rejects(.notAllowed) { _ = try await screen.perform(3, data: word(2), window: w) }
    try await rejects(.notFound) { _ = try await screen.perform(4, data: Data(), window: w) }
    try await rejects(.invalid) { _ = try await MicrophoneService().perform(3, data: word(601), window: w) }
    let audio = AudioService()
    try await rejects(.notFound) { _ = try await audio.perform(5, data: Data(), window: w) }
    _ = try await audio.perform(7, data: word(5), window: w)
    _ = try await audio.perform(8, data: word(0) + body, window: w)
    try await rejects(.invalid) { _ = try await audio.perform(8, data: word(1) + body, window: w) }
    try await rejects(.invalid) { _ = try await audio.perform(9, data: Data(), window: w) }
    _ = try await audio.perform(4, data: Data(), window: w)
    try await rejects(.invalid) { _ = try await audio.perform(8, data: word(2) + body, window: w) }
}

@MainActor
func checkDevices(_ w: NSWindow) async throws {
    let protected: [(Service, String)] = [
        (CameraService(), "NSCameraUsageDescription"), (MicrophoneService(), "NSMicrophoneUsageDescription"),
        (LocationService(), "NSLocationUsageDescription"), (ContactsService(), "NSContactsUsageDescription"),
        (CalendarService(), "NSCalendarsFullAccessUsageDescription"), (BluetoothService(), "NSBluetoothAlwaysUsageDescription"),
    ]
    for (service, description) in protected {
        precondition(!AppAccess.description(description))
        for method in [1, 2] as [UInt32] {
            let code = try await service.perform(method, data: Data(), window: w)
            precondition(code == DeviceAccess.missingDescription.data)
            try await rejects(.invalid) { _ = try await service.perform(method, data: word(0), window: w) }
        }
        service.invalidate()
    }
    let fix = try LocationFix(CLLocation(latitude: 51.4, longitude: 4.1))
    precondition(fix.latitude == 51.4 && fix.longitude == 4.1)
    try await rejects(.unavailable) { _ = try LocationFix(CLLocation(latitude: 91, longitude: 0)) }
    try await rejects(.invalid) { _ = try bluetoothUUID("invalid") }
    for value in ["180F", "0000180F", "0000180f-0000-1000-8000-00805f9b34fb"] { _ = try bluetoothUUID(value) }
    try await rejects(.notFound) {
        _ = try await BluetoothService().perform(4, data: word(43) + field("2A19"), window: w)
    }
    try await rejects(.invalid) { _ = try await ContactsService().perform(3, data: field("  ") + word(8), window: w) }
    try await rejects(.invalid) { _ = try await CalendarService().perform(3, data: Data(count: 20), window: w) }
    try await rejects(.notAllowed) { _ = try await LocationService().perform(3, data: Data(), window: w) }
    let cloud = ICloudService()
    precondition(!ICloudService.hasKVS() && !ICloudService.allows("iCloud.example.fixture"))
    try await rejects(.notAllowed) { _ = try await cloud.perform(2, data: field("test"), window: w) }
    try await rejects(.notAllowed) { _ = try await cloud.perform(10, data: field("iCloud.example.fixture"), window: w) }
    let fields = field("work") + field("Title") + field("A summary")
    let item = try SpotlightService.item(fields + word(10) + word(1) + field("word"))
    precondition(item.uniqueIdentifier == "hirsel.ui.v1.work" && item.attributeSet.title == "Title")
    precondition(item.attributeSet.keywords == ["word"])
    try await rejects(.invalid) { _ = try SpotlightService.item(fields + word(0) + word(0)) }
    let done = Response<Int>()
    let value = try await done.wait(seconds: 1) { done.resolve(31); done.resolve(32) }
    precondition(value == 31)
    let pending = Response<Int>()
    let wait = Task { try await pending.wait(seconds: 30) {} }
    await Task.yield()
    wait.cancel()
    do { _ = try await wait.value; fatalError("Expected cancellation") }
    catch is CancellationError {}
    catch Failure.cancelled {}
    try await checkShortcuts(w)
    try await checkMedia(w)
    print("Device service permission, cleanup and wire tests passed.")
}
#endif
