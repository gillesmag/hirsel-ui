#if HIRSEL_CAMERA || HIRSEL_MICROPHONE || HIRSEL_SCREEN
import Foundation

// Keep a single result per service and serve checked slices. A process-wide
// revision prevents stale requests from reading a new recording or channel.
@MainActor
final class CapturedData {
    struct Info: Codable {
        let revision: UInt32
        let type_identifier: String
        let byte_count: Int
        let duration_ms: Int
    }
    static let maximum = 64 << 20
    private static var next: UInt32 = 0
    private var current: (UInt32, Data)?

    func keep(_ data: Data, type: String, duration: Int = 0) throws -> Data {
        try Task.checkCancellation()
        guard !data.isEmpty, duration >= 0 else { throw Failure.failed }
        guard data.count <= Self.maximum, Self.next < .max else { throw Failure.overflow }
        Self.next += 1
        let info = try encoded(Info(revision: Self.next, type_identifier: type, byte_count: data.count, duration_ms: duration))
        current = (Self.next, data)
        return info
    }

    func perform(_ method: UInt32, _ data: Data) throws -> Data {
        guard method == 1001 || method == 1002 else { throw Failure.unsupported }
        var input = Input(data)
        let revision = try input.count()
        guard let (id, value) = current, revision == id else { throw Failure.notFound }
        if method == 1002 {
            try input.end()
            clear()
            return Data()
        }
        let offset = try input.count()
        let count = try input.count()
        try input.end()
        guard (1...(1 << 20)).contains(count), offset <= value.count, count <= value.count - offset else {
            throw Failure.invalid
        }
        let start = value.startIndex + offset
        return value.subdata(in: start..<(start + count))
    }

    func clear() { current = nil }
}

#if HIRSEL_MICROPHONE || HIRSEL_SCREEN
// Only the generated directory is removed. No filename comes from a caller.
// The file is never returned across the bridge, even on an error path.
final class RecordingFile: Sendable {
    private let directory: URL
    let url: URL

    init(extension ext: String) throws {
        let parent = FileManager.default.temporaryDirectory.appendingPathComponent("hirsel-" + UUID().uuidString)
        try FileManager.default.createDirectory(at: parent, withIntermediateDirectories: false,
                                                attributes: [.posixPermissions: 0o700])
        directory = parent
        url = parent.appendingPathComponent("capture").appendingPathExtension(ext)
    }

    deinit { try? FileManager.default.removeItem(at: directory) }

    func read() async throws -> Data {
        let limit = await CapturedData.maximum
        return try await Task.detached { [self] in
            let file = try FileHandle(forReadingFrom: url)
            defer { try? file.close() }
            let length = try file.seekToEnd()
            guard length <= limit else { throw Failure.overflow }
            try file.seek(toOffset: 0)
            guard let data = try file.read(upToCount: Int(length)), !data.isEmpty, data.count == length else {
                throw Failure.failed
            }
            return data
        }.value
    }
}
#endif
#endif

#if HIRSEL_CAMERA || HIRSEL_MICROPHONE
import AVFoundation

enum MediaAccess {
    static func status(_ type: AVMediaType) -> DeviceAccess {
        let missing: DeviceAccess?
        if type == .audio {
            missing = AppAccess.missing("NSMicrophoneUsageDescription", sandbox: "com.apple.security.device.microphone",
                                        runtime: "com.apple.security.device.audio-input")
        } else {
            missing = AppAccess.missing("NSCameraUsageDescription", sandbox: "com.apple.security.device.camera",
                                        runtime: "com.apple.security.device.camera")
        }
        if let missing { return missing }
        switch AVCaptureDevice.authorizationStatus(for: type) {
        case .authorized: return .authorized
        case .notDetermined: return .notDetermined
        case .restricted: return .restricted
        default: return .denied
        }
    }

    static func request(_ type: AVMediaType) async -> DeviceAccess {
        let current = status(type)
        guard current == .notDetermined else { return current }
        _ = await AVCaptureDevice.requestAccess(for: type)
        return status(type)
    }
}
#endif
