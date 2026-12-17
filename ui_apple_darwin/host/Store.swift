// StoreKit 2 only. The app decides when to grant or revoke access and
// acknowledges delivery with a separate finish call, including after a
// restart. A failed verification can never produce a transaction record.
import AppKit
import StoreKit

struct StoreProduct: Encodable {
    let product_id, kind, name, description, display_price, price, currency: String
}

struct StoreTransaction: Encodable {
    // Decimal strings preserve UInt64 identifiers across JSON consumers.
    let id, original_id, product_id, kind, account_token, environment, jws: String
    let purchased_ms, expires_ms, revoked_ms: UInt64
    let upgraded: Bool
}

struct StoreSnapshot: Encodable {
    var verified: [StoreTransaction] = []
    var unverified: UInt32 = 0
}

@MainActor
protocol StoreBackend {
    var canPay: Bool { get }
    func products(_ ids: [String]) async throws -> [StoreProduct]
    func purchase(_ id: String, _ token: UUID?, _ window: NSWindow) async throws -> StoreTransaction?
    func snapshot(unfinished: Bool) async throws -> StoreSnapshot
    func finish(_ id: UInt64) async throws
    func restore() async throws
    func listen(_ update: @escaping (StoreTransaction?) -> Void) async
}

@MainActor
private final class AppleStore: StoreBackend {
    private var catalog: [String: Product] = [:]
    var canPay: Bool { AppStore.canMakePayments }

    func products(_ ids: [String]) async throws -> [StoreProduct] {
        let products = try await Product.products(for: ids)
        try Task.checkCancellation()
        catalog = [:]
        return products.map { product in
            catalog[product.id] = product
            return StoreProduct(
                product_id: product.id, kind: product.type.rawValue,
                name: product.displayName, description: product.description,
                display_price: product.displayPrice, price: NSDecimalNumber(decimal: product.price).stringValue,
                currency: product.priceFormatStyle.currencyCode)
        }
    }

    private func milliseconds(_ date: Date?) -> UInt64 {
        guard let date else { return 0 }
        return UInt64(max(0, (date.timeIntervalSince1970 * 1000).rounded()))
    }

    private func verified(_ result: VerificationResult<Transaction>) -> StoreTransaction? {
        guard case let .verified(t) = result else { return nil }
        return StoreTransaction(
            id: String(t.id), original_id: String(t.originalID), product_id: t.productID,
            kind: t.productType.rawValue, account_token: t.appAccountToken?.uuidString ?? "",
            environment: t.environment.rawValue, jws: result.jwsRepresentation,
            purchased_ms: milliseconds(t.purchaseDate), expires_ms: milliseconds(t.expirationDate),
            revoked_ms: milliseconds(t.revocationDate), upgraded: t.isUpgraded)
    }

    func purchase(_ id: String, _ token: UUID?, _ window: NSWindow) async throws -> StoreTransaction? {
        guard let product = catalog[id] else { throw Failure.notFound }
        guard window.isVisible, !window.isMiniaturized, window.attachedSheet == nil else { throw Failure.unavailable }
        var options: Set<Product.PurchaseOption> = []
        if let token { options.insert(.appAccountToken(token)) }
        switch try await product.purchase(confirmIn: window, options: options) {
        case .success(let result):
            guard let transaction = verified(result) else { throw Failure.unverified }
            return transaction
        case .pending: return nil
        case .userCancelled: throw Failure.cancelled
        @unknown default: throw Failure.failed
        }
    }

    func snapshot(unfinished: Bool) async throws -> StoreSnapshot {
        var items = StoreSnapshot()
        var signedBytes = 0
        let sequence = unfinished ? Transaction.unfinished : Transaction.currentEntitlements
        for await result in sequence {
            try Task.checkCancellation()
            if let t = verified(result) {
                signedBytes += t.jws.utf8.count
                if signedBytes > 1 << 20 || items.verified.count >= 2048 { throw Failure.overflow }
                items.verified.append(t)
            } else {
                items.unverified += 1
            }
        }
        return items
    }

    func finish(_ id: UInt64) async throws {
        for await result in Transaction.unfinished {
            try Task.checkCancellation()
            guard case .verified(let transaction) = result, transaction.id == id else { continue }
            await transaction.finish()
            return
        }
        throw Failure.notFound
    }

    func restore() async throws {
        // Only a dedicated, user-initiated restore command reaches sync.
        try await AppStore.sync()
    }

    func listen(_ update: @escaping (StoreTransaction?) -> Void) async {
        for await result in Transaction.updates {
            if Task.isCancelled { break }
            update(verified(result))
        }
    }
}

@MainActor
@objc(happle_StoreV1)
final class StoreService: Service {
    private let store: StoreBackend
    private var listener: Task<Void, Never>?
    private static var presenting = false
    private var querying = false

    override init() { store = AppleStore() }
    init(backend: StoreBackend) { store = backend }

    override func startListening() {
        listener = Task { [weak self, store] in
            await store.listen { [weak self] item in
                guard !Task.isCancelled else { return }
                if let item {
                    if let data = try? encoded(item) { self?.emit(1, data) }
                    else { self?.emit(3) }
                } else {
                    self?.emit(2)
                }
            }
        }
    }

    override func stopListening() {
        listener?.cancel()
        listener = nil
    }

    override func perform(_ method: UInt32, data: Data, window: NSWindow) async throws -> Data {
        var input = Input(data)
        switch method {
        case 1:
            try input.end()
            return Data([store.canPay ? 1 : 0])
        case 2:
            let ids = try input.strings(count: 100, length: 255)
            guard !ids.isEmpty && Set(ids).count == ids.count else { throw Failure.invalid }
            guard !querying else { throw Failure.busy }
            querying = true
            defer { querying = false }
            return try encoded(await store.products(ids))
        case 3:
            let id = try input.string(limit: 255)
            let token = try input.string(limit: 36, empty: true)
            try input.end()
            let uuid = UUID(uuidString: token)
            guard token.isEmpty || uuid != nil else { throw Failure.invalid }
            guard !Self.presenting && !querying else { throw Failure.busy }
            guard store.canPay else { throw Failure.notAllowed }
            Self.presenting = true
            defer { Self.presenting = false }
            if let transaction = try await store.purchase(id, uuid, window) {
                return try encoded(transaction)
            }
            return Data() // pending, no entitlement
        case 4, 5, 6:
            try input.end()
            if method == 6 {
                guard !Self.presenting else { throw Failure.busy }
                Self.presenting = true
                defer { Self.presenting = false }
                try await store.restore()
            }
            try Task.checkCancellation()
            return try encoded(await store.snapshot(unfinished: method == 5))
        case 7:
            let value = try input.string(limit: 20)
            try input.end()
            guard let id = UInt64(value), id > 0, String(id) == value else { throw Failure.invalid }
            try await store.finish(id)
            return Data()
        default: throw Failure.unsupported
        }
    }
}
