#if HIRSEL_ICLOUD
import AppKit
import CloudKit

@MainActor
@objc(happle_ICloudV1)
final class ICloudService: Service {
    private static let prefix = "hirsel.ui.v1."
    private static let recordType = "HirselItem"
    private static let payloadLimit = 512 << 10
    private var observer: NSObjectProtocol?

    static func hasKVS() -> Bool {
        guard let id = AppAccess.entitlement("com.apple.developer.ubiquity-kvstore-identifier") as? String else {
            return false
        }
        return !id.isEmpty && !id.contains("$(") && !id.contains("*")
    }

    static func allows(_ id: String) -> Bool {
        guard id.hasPrefix("iCloud."), !id.contains("*"),
              let services = AppAccess.entitlement("com.apple.developer.icloud-services") as? [String],
              services.contains("CloudKit"),
              let containers = AppAccess.entitlement("com.apple.developer.icloud-container-identifiers") as? [String]
        else { return false }
        return containers.contains(id)
    }

    private func unwatch() {
        if let observer { NotificationCenter.default.removeObserver(observer) }
        observer = nil
    }

    override func stopListening() { unwatch() }

    // Only keys in the Hirsel namespace. A successful set writes locally;
    // iCloud delivers the change to other devices asynchronously.
    private func defaults(_ method: UInt32, _ data: Data) throws -> Data {
        var input = Input(data)
        if method == 1 {
            try input.end()
            return Data([Self.hasKVS() ? 1 : 0])
        }
        guard Self.hasKVS() else { throw Failure.notAllowed }
        let kv = NSUbiquitousKeyValueStore.default
        if method == 5 {
            let on = try input.flag()
            try input.end()
            unwatch()
            if on {
                observer = NotificationCenter.default.addObserver(
                    forName: NSUbiquitousKeyValueStore.didChangeExternallyNotification, object: kv, queue: .main
                ) { [weak self] _ in
                    MainActor.assumeIsolated { self?.emit(1) }
                }
                _ = kv.synchronize()
            }
            return Data()
        }
        let key = try Self.prefix + input.string(limit: 48)
        switch method {
        case 2:
            try input.end()
            guard let value = kv.data(forKey: key) else { throw Failure.notFound }
            guard value.count <= 65536 else { throw Failure.overflow }
            return value
        case 3:
            let value = try input.bytes(limit: 65536)
            kv.set(value, forKey: key)
        case 4:
            try input.end()
            kv.removeObject(forKey: key)
        default: throw Failure.unsupported
        }
        return Data()
    }

    static func pack(_ record: CKRecord) throws -> Data {
        guard record.recordType == recordType, record.recordID.recordName.hasPrefix(prefix),
              let tag = record.recordChangeTag, !tag.isEmpty, tag.utf8.count <= 1024,
              let value = record["payload"] as? Data else { throw Failure.failed }
        guard value.count <= payloadLimit else { throw Failure.overflow }
        return withUnsafeBytes(of: UInt32(tag.utf8.count).littleEndian) { Data($0) } + Data(tag.utf8) + value
    }

    private func cloud(_ method: UInt32, _ data: Data) async throws -> Data {
        var input = Input(data)
        let id = try input.string(limit: 255)
        // CKContainer can terminate a misconfigured process. Never construct
        // it with a name outside the signed app's CloudKit entitlements.
        guard Self.allows(id) else { throw Failure.notAllowed }
        let container = CKContainer(identifier: id)
        if method == 10 {
            try input.end()
            switch try await container.accountStatus() {
            case .available: return Data([1])
            case .noAccount: return Data([2])
            case .restricted: return Data([3])
            case .temporarilyUnavailable: return Data([4])
            default: return Data([0])
            }
        }
        let name = try Self.prefix + input.string(limit: 220)
        let key = CKRecord.ID(recordName: name)
        let database = container.privateCloudDatabase
        switch method {
        case 11:
            try input.end()
            return try Self.pack(await database.record(for: key))
        case 12:
            let tag = try input.string(limit: 1024, empty: true)
            let value = try input.bytes(limit: Self.payloadLimit)
            let record: CKRecord
            if tag.isEmpty {
                record = CKRecord(recordType: Self.recordType, recordID: key)
            } else {
                record = try await database.record(for: key)
                guard record.recordType == Self.recordType, record.recordChangeTag == tag else { throw Failure.conflict }
            }
            record["payload"] = value
            try Task.checkCancellation()
            // save uses ifServerRecordUnchanged. An intervening write after
            // the fetch above also reports a conflict.
            return try Self.pack(await database.save(record))
        case 13:
            try input.end()
            let record = try await database.record(for: key)
            guard record.recordType == Self.recordType else { throw Failure.notAllowed }
            try Task.checkCancellation()
            _ = try await database.deleteRecord(withID: key)
            return Data()
        default: throw Failure.unsupported
        }
    }

    override func perform(_ method: UInt32, data: Data, window: NSWindow) async throws -> Data {
        if (1...5).contains(method) { return try defaults(method, data) }
        guard (10...13).contains(method) else { throw Failure.unsupported }
        do { return try await cloud(method, data) }
        catch let error as CKError {
            switch error.code {
            case .unknownItem: throw Failure.notFound
            case .serverRecordChanged: throw Failure.conflict
            case .notAuthenticated, .permissionFailure: throw Failure.denied
            case .networkFailure, .networkUnavailable, .serviceUnavailable: throw Failure.unavailable
            case .quotaExceeded, .limitExceeded: throw Failure.overflow
            case .operationCancelled: throw Failure.cancelled
            default: throw Failure.failed
            }
        }
    }
}
#endif
