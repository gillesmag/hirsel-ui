// Store opaque values only in this signed application's access group.
// No listing, arbitrary service or group, iCloud sync, or credential UI.
import AppKit
import LocalAuthentication
import Security

typealias Attributes = [String: Any]

protocol KeychainAPI: Sendable {
    func copy(_ query: Attributes) -> (OSStatus, Data?)
    func add(_ query: Attributes) -> OSStatus
    func update(_ query: Attributes, _ changes: Attributes) -> OSStatus
    func delete(_ query: Attributes) -> OSStatus
}

private struct SystemKeychain: KeychainAPI {
    func copy(_ query: Attributes) -> (OSStatus, Data?) {
        var item: CFTypeRef?
        let status = SecItemCopyMatching(query as CFDictionary, &item)
        return (status, item as? Data)
    }
    func add(_ query: Attributes) -> OSStatus { SecItemAdd(query as CFDictionary, nil) }
    func update(_ query: Attributes, _ changes: Attributes) -> OSStatus {
        SecItemUpdate(query as CFDictionary, changes as CFDictionary)
    }
    func delete(_ query: Attributes) -> OSStatus { SecItemDelete(query as CFDictionary) }
}

// Never run a synchronous SecItem operation on AppKit's main thread.
actor Vault {
    static let shared = Vault(api: SystemKeychain(), group: accessGroup())
    private let api: KeychainAPI
    private let group: String?

    static func accessGroup() -> String? {
        guard let id = Bundle.main.bundleIdentifier, !id.isEmpty,
              let task = SecTaskCreateFromSelf(nil),
              let group = SecTaskCopyValueForEntitlement(
                  task, "com.apple.application-identifier" as CFString, nil) as? String,
              group.hasSuffix("." + id), group.count > id.count + 1 else { return nil }
        return group
    }

    init(api: KeychainAPI, group: String?) {
        self.api = api
        self.group = group
    }

    private func check(_ status: OSStatus) throws {
        switch status {
        case errSecSuccess: break
        case errSecMissingEntitlement, errSecAuthFailed: throw Failure.denied
        case errSecInteractionNotAllowed: throw Failure.locked
        case errSecNotAvailable: throw Failure.unavailable
        case errSecItemNotFound: throw Failure.notFound
        default: throw Failure.failed
        }
    }

    func apply(_ method: UInt32, data: Data) throws -> Data {
        try Task.checkCancellation()
        var input = Input(data)
        let account = try input.string(limit: 255)
        if method != 2 { try input.end() }
        let value = try input.bytes(limit: 65536)
        guard let group else { throw Failure.denied }
        let auth = LAContext()
        auth.interactionNotAllowed = true
        var query: Attributes = [
            kSecClass as String: kSecClassGenericPassword,
            kSecAttrAccessGroup as String: group,
            kSecAttrService as String: group + ".hirsel.v1",
            kSecAttrAccount as String: account,
            kSecAttrSynchronizable as String: false,
            kSecUseDataProtectionKeychain as String: true,
            kSecUseAuthenticationContext as String: auth,
        ]
        switch method {
        case 1:
            query[kSecReturnData as String] = true
            query[kSecMatchLimit as String] = kSecMatchLimitOne
            let (status, item) = api.copy(query)
            try check(status)
            guard let item, item.count <= 65536 else { throw Failure.overflow }
            return item
        case 2:
            let changes: Attributes = [
                kSecValueData as String: value,
                kSecAttrAccessible as String: kSecAttrAccessibleWhenUnlockedThisDeviceOnly,
            ]
            let status = api.add(query.merging(changes) { _, change in change })
            if status == errSecDuplicateItem { try check(api.update(query, changes)) }
            else { try check(status) }
        case 3:
            let status = api.delete(query)
            if status != errSecItemNotFound { try check(status) }
        default: throw Failure.unsupported
        }
        return Data()
    }
}

@MainActor
@objc(happle_KeychainV1)
final class KeychainService: Service {
    override func perform(_ method: UInt32, data: Data, window: NSWindow) async throws -> Data {
        try await Vault.shared.apply(method, data: data)
    }
}
