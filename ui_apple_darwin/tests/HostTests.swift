// No StoreKit transactions, keychain entries or signing identities are used.
import AppKit
import Security
import LocalAuthentication

private func u32(_ value: Int) -> Data {
    withUnsafeBytes(of: UInt32(value).littleEndian) { Data($0) }
}

private func text(_ s: String) -> Data { u32(s.utf8.count) + Data(s.utf8) }

@MainActor private func expect(_ failure: Failure, _ operation: () async throws -> Void) async throws {
    do {
        try await operation()
        fatalError("Expected \(failure)")
    } catch let e as Failure {
        precondition(e == failure)
    }
}

@MainActor
private final class FakeStore: StoreBackend {
    var canPay = true
    var pending = true
    var verificationFailure = false
    var finished: [UInt64] = []
    var restored = false
    var purchases = 0
    var hasProduct = false
    let transaction = StoreTransaction(id: "123", original_id: "99", product_id: "app.pro", kind: "NonConsumable",
        account_token: "", environment: "Xcode", jws: "fixture", purchased_ms: 1790000000000,
        expires_ms: 0, revoked_ms: 0, upgraded: false)

    func products(_ ids: [String]) async throws -> [StoreProduct] {
        precondition(ids == ["app.pro"])
        hasProduct = true
        return [StoreProduct(product_id: "app.pro", kind: "NonConsumable", name: "Pro",
            description: "Tools", display_price: "€ 1,29", price: "1.29", currency: "EUR")]
    }

    func purchase(_ id: String, _ token: UUID?, _ window: NSWindow) async throws -> StoreTransaction? {
        precondition(hasProduct && id == "app.pro" && token != nil)
        purchases += 1
        if verificationFailure { throw Failure.unverified }
        return pending ? nil : transaction
    }

    func snapshot(unfinished: Bool) async throws -> StoreSnapshot {
        return StoreSnapshot(verified: unfinished && !finished.isEmpty ? [] : [transaction], unverified: 1)
    }

    func restore() async throws { restored = true }
    func finish(_ id: UInt64) async throws { finished.append(id) }

    func listen(_ update: @escaping (StoreTransaction?) -> Void) async {
        update(nil)
        update(transaction)
    }
}

// One actor is the exclusive caller of the mock API, just as it is for
// the real keychain operations. Inspect all attributes before accepting.
private final class MemoryKeychain: KeychainAPI, @unchecked Sendable {
    private var item: Data?

    private func check(_ q: Attributes) {
        precondition(!Thread.isMainThread)
        precondition(q[kSecClass as String] as? String == kSecClassGenericPassword as String)
        precondition(q[kSecAttrAccessGroup as String] as? String == "TEST.org.fixture")
        precondition(q[kSecAttrService as String] as? String == "TEST.org.fixture.hirsel.v1")
        precondition(q[kSecAttrAccount as String] as? String == "session")
        precondition(q[kSecAttrSynchronizable as String] as? Bool == false)
        precondition(q[kSecUseDataProtectionKeychain as String] as? Bool == true)
        precondition((q[kSecUseAuthenticationContext as String] as? LAContext)?.interactionNotAllowed == true)
    }

    private func checkChanges(_ q: Attributes) {
        precondition(q[kSecAttrAccessible as String] as? String == kSecAttrAccessibleWhenUnlockedThisDeviceOnly as String)
        precondition(q[kSecValueData as String] is Data)
    }

    func copy(_ query: Attributes) -> (OSStatus, Data?) {
        check(query)
        precondition(query[kSecReturnData as String] as? Bool == true)
        return (item == nil ? errSecItemNotFound : errSecSuccess, item)
    }

    func add(_ query: Attributes) -> OSStatus {
        check(query)
        checkChanges(query)
        if item != nil { return errSecDuplicateItem }
        item = query[kSecValueData as String] as? Data
        return errSecSuccess
    }

    func update(_ query: Attributes, _ changes: Attributes) -> OSStatus {
        check(query)
        checkChanges(changes)
        item = changes[kSecValueData as String] as? Data
        return errSecSuccess
    }

    func delete(_ query: Attributes) -> OSStatus {
        check(query)
        if item == nil { return errSecItemNotFound }
        item = nil
        return errSecSuccess
    }
}

@main
private struct HostTests {
    @MainActor private final class FakePhotoLibrary: PhotoLibraryBackend {
        var permission = PhotoAuthorization.denied
        var loads = 0
        func status() -> PhotoAuthorization { permission }
        func request() async -> PhotoAuthorization { fatalError("Unexpected permission request") }
        func load(_ identifier: String, network: Bool, limit: Int) async throws -> PhotoBytes {
            precondition(!network && identifier == "fixture")
            loads += 1
            return PhotoBytes(identifier: identifier, filename: "nested/📷.png",
                              type: "public.png", data: Data([0, 1, 2, 255]))
        }
    }

    @MainActor static func checkPhotos(_ window: NSWindow) async throws {
        let photos = PhotoService()
        #if HIRSEL_PHOTO_LIBRARY
        precondition(photos.library?.status() == .missingDescription)
        #else
        precondition(photos.library == nil)
        #endif
        let mock = FakePhotoLibrary()
        photos.library = mock
        let input = u32(4) + u32(0) + text("fixture")
        try await expect(.unavailable) {
            _ = try await photos.perform(1, data: u32(4) + u32(1), window: window)
        }
        try await expect(.denied) { _ = try await photos.perform(4, data: input, window: window) }
        precondition(mock.loads == 0)
        mock.permission = .limited
        let metadata = try await photos.perform(4, data: input, window: window)
        let info = try JSONSerialization.jsonObject(with: metadata) as! [String: Any]
        precondition(info["filename"] as? String == "📷.png" && info["byte_count"] as? Int == 4)
        let revision = u32(info["revision"] as! Int)
        let read = revision + u32(1) + u32(3)
        let bytes = try await photos.perform(5, data: read, window: window)
        precondition(bytes == Data([1, 2, 255]))
        try await expect(.invalid) {
            _ = try await photos.perform(5, data: revision + u32(2) + u32(3), window: window)
        }
        try await expect(.overflow) {
            _ = try await photos.perform(4, data: u32(3) + u32(0) + text("fixture"), window: window)
        }
        let unchanged = try await photos.perform(5, data: read, window: window)
        precondition(unchanged == bytes)
        let replacement = try await photos.perform(4, data: input, window: window)
        let info2 = try JSONSerialization.jsonObject(with: replacement) as! [String: Any]
        let current = u32(info2["revision"] as! Int)
        try await expect(.notFound) { _ = try await photos.perform(5, data: read, window: window) }
        try await expect(.notFound) { _ = try await photos.perform(6, data: revision, window: window) }
        _ = try await photos.perform(6, data: current, window: window)
        try await expect(.notFound) { _ = try await photos.perform(6, data: current, window: window) }

        let url = FileManager.default.temporaryDirectory.appendingPathComponent(UUID().uuidString + ".png")
        let pixel = Data(base64Encoded: "iVBORw0KGgoAAAANSUhEUgAAAAEAAAABCAQAAAC1HAwCAAAAC0lEQVR42mNk+A8AAQUBAScY42YAAAAASUVORK5CYII=")!
        try pixel.write(to: url)
        defer { try? FileManager.default.removeItem(at: url) }
        let provider = NSItemProvider()
        provider.suggestedName = "pixel.png"
        provider.registerFileRepresentation(forTypeIdentifier: "public.png", fileOptions: [], visibility: .all) { reply in
            reply(url, false, nil)
            return nil
        }
        let picked = try await PhotoService.load(provider, kind: 1, identifier: "", limit: pixel.count)
        precondition(picked.data == pixel && picked.type == "public.png" && picked.filename == "pixel.png")
        try await expect(.unsupported) {
            _ = try await PhotoService.load(provider, kind: 2, identifier: "", limit: 900)
        }
        try await expect(.overflow) {
            _ = try await PhotoService.load(provider, kind: 3, identifier: "", limit: 12)
        }

        let transfer = PhotoTransfer(limit: 4)
        let delivered = try await transfer.run {
            transfer.append(Data([0, 1]))
            transfer.append(Data([2, 3]))
            transfer.finish()
            transfer.finish(.failed)
            return { fatalError("Finished transfer cancelled") }
        }
        precondition(delivered == Data([0, 1, 2, 3]) && !transfer.append(Data([4])))
        let aborted = PhotoTransfer(limit: 4)
        let started = AsyncStream<Void>.makeStream()
        let stopped = AsyncStream<Void>.makeStream()
        let job = Task {
            try await aborted.run {
                started.continuation.finish()
                return { stopped.continuation.finish() }
            }
        }
        for await _ in started.stream { }
        job.cancel()
        try await expect(.cancelled) { _ = try await job.value }
        for await _ in stopped.stream { }
        aborted.finish()
        precondition(!aborted.append(Data([0])))
        photos.invalidate()
    }

    @MainActor static func checkVault() async throws {
        let api = MemoryKeychain()
        let unprovisioned = Vault(api: api, group: nil)
        let vault = Vault(api: api, group: "TEST.org.fixture")
        let name = text("session")
        try await expect(.denied) { _ = try await unprovisioned.apply(1, data: name) }
        try await expect(.invalid) { _ = try await vault.apply(2, data: text("")) }
        try await expect(.invalid) { _ = try await vault.apply(2, data: name + Data(count: 65537)) }
        try await expect(.invalid) { _ = try await vault.apply(3, data: name + Data([1])) }
        try await expect(.notFound) { _ = try await vault.apply(1, data: name) }
        _ = try await vault.apply(2, data: name)
        let empty = try await vault.apply(1, data: name)
        precondition(empty.isEmpty)
        let secret = Data([0, 254, 0, 42])
        _ = try await vault.apply(2, data: name + secret)
        let returned = try await vault.apply(1, data: name)
        precondition(returned == secret)
        _ = try await vault.apply(3, data: name)
        _ = try await vault.apply(3, data: name)
        try await expect(.notFound) { _ = try await vault.apply(1, data: name) }
    }

    @MainActor
    static func main() async throws {
        try await checkVault()
        _ = NSApplication.shared
        let w = NSWindow(contentRect: .zero, styleMask: [], backing: .buffered, defer: true)
        #if HIRSEL_ALL_TESTS
        try await checkDevices(w)
        #endif
        try await checkPhotos(w)
        let store = FakeStore()
        let service = StoreService(backend: store)
        var topics: [UInt32] = []
        service.start { topic, _ in topics.append(topic) }
        let product = text("app.pro")
        let purchase = product + text(UUID().uuidString)
        let products = try await service.perform(2, data: u32(1) + product, window: w)
        precondition(String(decoding: products, as: UTF8.self).contains("€ 1,29"))
        try await expect(.invalid) { _ = try await service.perform(2, data: u32(2) + product, window: w) }
        try await expect(.invalid) { _ = try await service.perform(3, data: product + text("bad"), window: w) }
        store.canPay = false
        try await expect(.notAllowed) { _ = try await service.perform(3, data: purchase, window: w) }
        precondition(store.purchases == 0)
        store.canPay = true
        let pending = try await service.perform(3, data: purchase, window: w)
        precondition(pending.isEmpty && store.finished.isEmpty)
        store.pending = false
        store.verificationFailure = true
        try await expect(.unverified) { _ = try await service.perform(3, data: purchase, window: w) }
        store.verificationFailure = false
        let purchased = try await service.perform(3, data: purchase, window: w)
        let decoded = try JSONSerialization.jsonObject(with: purchased) as? [String: Any]
        precondition(decoded?["id"] as? String == "123" && store.finished.isEmpty)
        for method: UInt32 in [4, 5, 6] {
            let result = try await service.perform(method, data: Data(), window: w)
            let snapshot = try JSONSerialization.jsonObject(with: result) as? [String: Any]
            precondition((snapshot?["verified"] as? [Any])?.count == 1)
            precondition(snapshot?["unverified"] as? Int == 1 && store.restored == (method == 6))
        }
        try await expect(.invalid) { _ = try await service.perform(7, data: text("0123"), window: w) }
        _ = try await service.perform(7, data: text("123"), window: w)
        precondition(store.finished == [123])
        var replies = 0
        service.invoke(1, ticket: 2, window: w, data: NSData()) { _, _ in replies += 1 }
        service.cancel(2)
        for _ in 0..<20 { await Task.yield() }
        precondition(replies == 0 && topics == [2, 1])
        service.invalidate()
        print("Photos, StoreKit and Keychain host tests passed.")
    }
}
