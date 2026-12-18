// Optional application-side Swift host. No +load hooks or constructors.
// Pyra embeds the signed library only for apps opting into Swift services.
// The first entry is a factory invoked by a grant-backed AppKit call.
import AppKit

enum Failure: UInt32, Error {
    case invalid = 1, unavailable, busy, failed, unverified, notFound, notAllowed, denied, locked, conflict
    case cancelled = 0xfffffffe, unsupported = 0xffffffff, overflow = 0xfffffffd
}

// Inbound strings use ui_host_darwin.wire's u32 lengths. Don't expose a
// generic object graph, method name or class lookup to application data.
struct Input {
    private var data: Data
    init(_ data: Data) { self.data = data }

    mutating func count() throws -> Int {
        guard data.count >= 4 else { throw Failure.invalid }
        let value = data.withUnsafeBytes { $0.loadUnaligned(as: UInt32.self) }
        data = data.dropFirst(4)
        return Int(UInt32(littleEndian: value))
    }

    mutating func number() throws -> UInt64 {
        let low = try count()
        let high = try count()
        return UInt64(high) << 32 | UInt64(low)
    }

    mutating func flag() throws -> Bool {
        let value = try count()
        guard value <= 1 else { throw Failure.invalid }
        return value != 0
    }

    mutating func string(limit: Int, empty: Bool = false) throws -> String {
        let n = try count()
        guard n <= limit, n <= data.count, empty || n > 0 else { throw Failure.invalid }
        let bytes = data.prefix(n)
        guard !bytes.contains(0), let text = String(data: bytes, encoding: .utf8) else { throw Failure.invalid }
        data = data.dropFirst(n)
        return text
    }

    mutating func strings(count limit: Int, length: Int) throws -> [String] {
        let n = try count()
        guard n <= limit else { throw Failure.invalid }
        var values: [String] = []
        for _ in 0..<n { values.append(try string(limit: length)) }
        try end()
        return values
    }

    func bytes(limit: Int) throws -> Data {
        guard data.count <= limit else { throw Failure.invalid }
        return data
    }

    func end() throws {
        if !data.isEmpty { throw Failure.invalid }
    }
}

func encoded(_ value: some Encodable) throws -> Data {
    let data = try JSONEncoder().encode(value)
    guard data.count <= 1 << 20 else { throw Failure.overflow }
    return data
}

typealias Sink = (UInt32, NSData) -> Void

// The ObjC entry points are called only on the main thread. Both closure
// types capture integer tokens owned by the C plugin, never Swift objects
// in a foreign loan. Terminal delivery is gated on a live, unique ticket.
@MainActor
@objc(happle_ServiceV1)
class Service: NSObject {
    private var events: Sink?
    private var calls: [UInt64: Task<Void, Never>] = [:]

    @objc(startWithEvents:)
    func start(_ events: @escaping Sink) {
        self.events = events
        startListening()
    }

    func startListening() {}
    func stopListening() {}

    func emit(_ topic: UInt32, _ data: Data = Data()) {
        events?(topic, data as NSData)
    }

    func perform(_ method: UInt32, data: Data, window: NSWindow) async throws -> Data {
        throw Failure.unsupported
    }

    @objc(invoke:ticket:window:data:reply:)
    func invoke(_ method: UInt32, ticket: UInt64, window: NSWindow, data: NSData, reply: @escaping Sink) {
        guard events != nil, calls[ticket] == nil else {
            reply(Failure.unavailable.rawValue, NSData())
            return
        }
        let input = data as Data
        calls[ticket] = Task { [weak self, weak window] in
            guard let self, !Task.isCancelled else { return }
            var status: UInt32 = 0
            var output = Data()
            do {
                guard let window else { throw Failure.unavailable }
                output = try await perform(method, data: input, window: window)
            } catch let error as Failure {
                status = error.rawValue
            } catch is CancellationError {
                status = Failure.cancelled.rawValue
            } catch {
                status = Failure.failed.rawValue
            }
            if calls.removeValue(forKey: ticket) != nil && !Task.isCancelled {
                reply(status, output as NSData)
            }
        }
    }

    @objc(cancel:)
    func cancel(_ ticket: UInt64) {
        calls.removeValue(forKey: ticket)?.cancel()
    }

    @objc(invalidate)
    func invalidate() {
        events = nil
        for task in calls.values { task.cancel() }
        calls.removeAll()
        stopListening()
    }
}
