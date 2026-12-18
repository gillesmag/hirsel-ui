#if HIRSEL_EXTRA_SERVICES
import Foundation
import Security

// Installation does not construct an OS permission manager. Each status
// check validates the purpose string and the running app's signed claims
// before consulting an API that can terminate a misconfigured process.
enum DeviceAccess: UInt8 {
    case notLinked, missingDescription, notDetermined, restricted, denied, limited, authorized
    case missingEntitlement, unavailable

    var data: Data { Data([rawValue]) }

    func require(allowLimited: Bool = false) throws {
        switch self {
        case .authorized: return
        case .limited where allowLimited: return
        case .notLinked, .unavailable: throw Failure.unavailable
        case .missingDescription, .missingEntitlement: throw Failure.notAllowed
        default: throw Failure.denied
        }
    }
}

enum AppAccess {
    static func entitlement(_ key: String) -> Any? {
        guard let task = SecTaskCreateFromSelf(nil) else { return nil }
        return SecTaskCopyValueForEntitlement(task, key as CFString, nil)
    }

    static var sandboxed: Bool { entitlement("com.apple.security.app-sandbox") as? Bool == true }

    static var hardened: Bool {
        var running: SecCode?
        var code: SecStaticCode?
        var info: CFDictionary?
        guard SecCodeCopySelf([], &running) == errSecSuccess, let running,
              SecCodeCopyStaticCode(running, [], &code) == errSecSuccess, let code,
              SecCodeCopySigningInformation(code, [], &info) == errSecSuccess,
              let flags = (info as? [String: Any])?[kSecCodeInfoFlags as String] as? NSNumber else { return false }
        return flags.uint32Value & 0x10000 != 0 // kSecCodeSignatureRuntime
    }

    static func description(_ key: String) -> Bool {
        guard let s = Bundle.main.object(forInfoDictionaryKey: key) as? String else { return false }
        return !s.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty
    }

    static func missing(_ description: String, sandbox: String, runtime: String? = nil) -> DeviceAccess? {
        if !self.description(description) { return .missingDescription }
        if sandboxed && entitlement(sandbox) as? Bool != true { return .missingEntitlement }
        if let runtime, hardened && entitlement(runtime) as? Bool != true { return .missingEntitlement }
        return nil
    }
}
#endif
#if HIRSEL_LOCATION || HIRSEL_BLUETOOTH
import Foundation

// A fresh object per request prevents a stale timeout or cancellation
// from finishing the next operation on the same channel.
@MainActor
final class Response<Value: Sendable> {
    private var pending: CheckedContinuation<Value, Error>?
    private var timer: Task<Void, Never>?

    func wait(seconds: Int, start: () -> Void) async throws -> Value {
        try await withTaskCancellationHandler {
            try Task.checkCancellation()
            return try await withCheckedThrowingContinuation { continuation in
                pending = continuation
                timer = Task { [weak self] in
                    do { try await Task.sleep(for: .seconds(seconds)) }
                    catch { return }
                    self?.fail(.unavailable)
                }
                start()
            }
        } onCancel: { Task { @MainActor [weak self] in self?.fail(.cancelled) } }
    }

    private func finish(_ result: Result<Value, Error>) {
        guard let continuation = pending else { return }
        pending = nil
        timer?.cancel()
        timer = nil
        continuation.resume(with: result)
    }

    func resolve(_ value: Value) { finish(.success(value)) }
    func fail(_ error: Failure) { finish(.failure(error)) }
}
#endif
