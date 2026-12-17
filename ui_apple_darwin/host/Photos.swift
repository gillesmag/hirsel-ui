// The system picker shares a single item without requesting access to
// the library. Reading known identifiers is an optional additional build.
import AppKit
import PhotosUI
import UniformTypeIdentifiers

struct PhotoBytes: Sendable {
    let identifier: String
    let filename: String
    let type: String
    let data: Data
}

// Both NSItemProvider and PHAssetResourceManager can finish after their
// callers cancel. Protect the accumulator, cancellation and continuation
// as one state. Never run callbacks or resume tasks under the lock.
final class PhotoTransfer: @unchecked Sendable {
    private let limit: Int
    private let lock = NSLock()
    private var done = false
    private var stopped = false
    private var exceededLimit = false
    private var data = Data()
    private var receiver: CheckedContinuation<Data, any Error>?
    private var abort: (@Sendable () -> Void)?

    init(limit: Int) { self.limit = limit }

    func run(isolation: isolated (any Actor)? = #isolation,
             _ start: () -> (@Sendable () -> Void)) async throws -> Data {
        try Task.checkCancellation()
        return try await withTaskCancellationHandler {
            try await withCheckedThrowingContinuation { receiver in
                let canStart = lock.withLock {
                    guard !done, self.receiver == nil else { return false }
                    self.receiver = receiver
                    return true
                }
                guard canStart else {
                    receiver.resume(throwing: Failure.cancelled)
                    return
                }
                let cancel = start()
                let shouldStop = lock.withLock {
                    if !done { abort = cancel }
                    return stopped
                }
                if shouldStop { cancel() }
            }
        } onCancel: { self.finish(.cancelled) }
    }

    @discardableResult
    func append(_ chunk: Data) -> Bool {
        let overflow = lock.withLock {
            guard !done else { return false }
            guard !exceededLimit, chunk.count <= limit - data.count else {
                exceededLimit = true
                return true
            }
            data.append(chunk)
            return false
        }
        if overflow { finish(.overflow) }
        return lock.withLock { !done }
    }

    func finish(_ failure: Failure? = nil) {
        lock.lock()
        guard !done else { lock.unlock(); return }
        done = true
        let failure = exceededLimit ? Failure.overflow : failure
        let result = data
        let pending = receiver
        let cancel = abort
        stopped = failure != nil
        data = Data()
        receiver = nil
        abort = nil
        lock.unlock()
        if let failure {
            cancel?()
            pending?.resume(throwing: failure)
        } else if result.isEmpty {
            pending?.resume(throwing: Failure.failed)
        } else {
            pending?.resume(returning: result)
        }
    }

    // The provider's temporary URL is valid only during this callback.
    // Read incrementally and never publish a path to the application.
    func copyFile(_ url: URL?) {
        guard let url, url.isFileURL,
              let file = try? FileHandle(forReadingFrom: url) else { finish(.failed); return }
        defer { try? file.close() }
        do {
            while let next = try file.read(upToCount: 256 * 1024), !next.isEmpty {
                if !append(next) { return }
            }
            finish()
        } catch { finish(.failed) }
    }
}

enum PhotoAuthorization: UInt8 {
    case notLinked, missingDescription, notDetermined, restricted, denied, limited, authorized
}

@MainActor
protocol PhotoLibraryBackend {
    func status() -> PhotoAuthorization
    func request() async -> PhotoAuthorization
    func load(_ identifier: String, network: Bool, limit: Int) async throws -> PhotoBytes
}

@MainActor
private final class PhotoPicker: NSObject, PHPickerViewControllerDelegate {
    private var sheet: NSWindow?
    private var selected: PHPickerResult?
    private var receiver: CheckedContinuation<Void, any Error>?

    func select(kind: Int, in window: NSWindow) async throws -> PHPickerResult {
        guard window.isVisible else { throw Failure.unavailable }
        guard window.attachedSheet == nil, receiver == nil else { throw Failure.busy }
        try await withTaskCancellationHandler {
            try Task.checkCancellation()
            try await withCheckedThrowingContinuation { continuation in
                #if HIRSEL_PHOTO_LIBRARY
                var configuration = PHPickerConfiguration(photoLibrary: .shared())
                #else
                var configuration = PHPickerConfiguration()
                #endif
                configuration.selectionLimit = 1
                configuration.filter = kind == 1 ? .images : kind == 2 ? .videos : .any(of: [.images, .videos])
                configuration.preferredAssetRepresentationMode = .current
                let picker = PHPickerViewController(configuration: configuration)
                picker.delegate = self
                let sheet = NSWindow(contentViewController: picker)
                sheet.isReleasedWhenClosed = false
                sheet.setContentSize(NSSize(width: 720, height: 500))
                self.receiver = continuation
                self.sheet = sheet
                window.beginSheet(sheet) { [weak self, weak sheet] _ in
                    guard let self, let sheet, self.sheet === sheet else { return }
                    self.complete(nil)
                }
            }
        } onCancel: {
            Task { @MainActor in self.complete(nil) }
        }
        guard let selected else { throw Failure.cancelled }
        return selected
    }

    func picker(_ picker: PHPickerViewController, didFinishPicking results: [PHPickerResult]) {
        guard sheet?.contentViewController === picker else { return }
        complete(results.first)
    }

    func complete(_ result: PHPickerResult?) {
        guard let receiver else { return }
        let sheet = sheet
        self.sheet = nil
        self.receiver = nil
        self.selected = result
        if let sheet {
            (sheet.contentViewController as? PHPickerViewController)?.delegate = nil
            sheet.sheetParent?.endSheet(sheet)
        }
        if result != nil { receiver.resume() }
        else { receiver.resume(throwing: Failure.cancelled) }
    }
}

@MainActor
@objc(happle_PhotosV1)
final class PhotoService: Service {
    private struct Info: Encodable {
        let revision: UInt32
        let local_identifier: String
        let filename: String
        let type_identifier: String
        let byte_count: Int
    }
    private static var nextRevision: UInt32 = 0
    private var current: (revision: UInt32, data: Data)?
    private var picker: PhotoPicker?
    private var loading = false
    var library: PhotoLibraryBackend?

    override init() {
        #if HIRSEL_PHOTO_LIBRARY
        library = ApplePhotoLibrary()
        #endif
        super.init()
    }

    override func stopListening() {
        picker?.complete(nil)
        current = nil
    }

    static func load(_ provider: NSItemProvider, kind: Int, identifier: String, limit: Int) async throws -> PhotoBytes {
        guard let type = provider.registeredTypeIdentifiers.first(where: { value in
            guard let uti = UTType(value) else { return false }
            return (kind != 2 && uti.conforms(to: .image)) || (kind != 1 && uti.conforms(to: .movie))
        }) else { throw Failure.unsupported }
        let name = provider.suggestedName ?? ""
        let transfer = PhotoTransfer(limit: limit)
        let bytes = try await transfer.run {
            let progress = provider.loadFileRepresentation(forTypeIdentifier: type) { url, _ in
                transfer.copyFile(url)
            }
            return { progress.cancel() }
        }
        return PhotoBytes(identifier: identifier, filename: name, type: type, data: bytes)
    }

    private func keep(_ item: PhotoBytes, limit: Int) throws -> Data {
        try Task.checkCancellation()
        guard !item.data.isEmpty else { throw Failure.failed }
        guard item.data.count <= limit, Self.nextRevision < .max else { throw Failure.overflow }
        Self.nextRevision += 1
        let info = try encoded(Info(revision: Self.nextRevision, local_identifier: item.identifier,
            filename: (item.filename as NSString).lastPathComponent,
            type_identifier: item.type, byte_count: item.data.count))
        current = (Self.nextRevision, item.data)
        return info
    }

    override func perform(_ method: UInt32, data: Data, window: NSWindow) async throws -> Data {
        var input = Input(data)
        switch method {
        case 1, 4:
            guard !loading else { throw Failure.busy }
            loading = true
            defer { loading = false }
            let limit = try input.count()
            guard (1...(64 << 20)).contains(limit) else { throw Failure.invalid }
            if method == 1 {
                let kind = try input.count()
                try input.end()
                guard (1...3).contains(kind) else { throw Failure.invalid }
                let picker = PhotoPicker()
                self.picker = picker
                defer { self.picker = nil }
                let selection = try await picker.select(kind: kind, in: window)
                try Task.checkCancellation()
                let item = try await Self.load(selection.itemProvider, kind: kind,
                    identifier: selection.assetIdentifier ?? "", limit: limit)
                return try keep(item, limit: limit)
            }
            let network = try input.count()
            let identifier = try input.string(limit: 1024)
            try input.end()
            guard network <= 1 else { throw Failure.invalid }
            guard let library else { throw Failure.unavailable }
            guard [.authorized, .limited].contains(library.status()) else { throw Failure.denied }
            let item = try await library.load(identifier, network: network == 1, limit: limit)
            return try keep(item, limit: limit)
        case 2, 3:
            try input.end()
            var status = library?.status() ?? .notLinked
            if method == 3, status == .notDetermined, let library {
                guard window.isVisible else { throw Failure.unavailable }
                guard !loading, window.attachedSheet == nil else { throw Failure.busy }
                loading = true
                defer { loading = false }
                status = await library.request()
            }
            return Data([status.rawValue])
        case 5, 6:
            let revision = try input.count()
            guard let current, revision == current.revision else { throw Failure.notFound }
            if method == 6 {
                try input.end()
                self.current = nil
                return Data()
            }
            let at = try input.count()
            let count = try input.count()
            try input.end()
            guard (1...(1 << 20)).contains(count), at + count <= current.data.count else { throw Failure.invalid }
            let base = current.data.startIndex + at
            return current.data.subdata(in: base..<(base + count))
        default: throw Failure.unsupported
        }
    }
}
