#if HIRSEL_CAMERA
import AppKit
import AVFoundation

// The session can block while starting and stopping. All mutable fields
// belong to the serial camera queue. The delegate copies just the JPEG
// before crossing from AVFoundation's callback thread.
private final class StillCapture: NSObject, AVCapturePhotoCaptureDelegate, @unchecked Sendable {
    private let queue = DispatchQueue(label: "dev.hirsel.camera")
    private var session: AVCaptureSession?
    private var continuation: CheckedContinuation<Data, Error>?
    private var jpeg: Data?
    private var cancelled = false

    func run() async throws -> Data {
        try await withTaskCancellationHandler {
            try await withCheckedThrowingContinuation { pending in
                queue.async { [self] in
                    continuation = pending
                    do { try start() }
                    catch { finish(.failure(error)) }
                }
            }
        } onCancel: { cancel() }
    }

    private func start() throws {
        guard !cancelled else { throw Failure.cancelled }
        try MediaAccess.status(.video).require()
        guard let device = AVCaptureDevice.default(for: .video) else { throw Failure.unavailable }
        let input = try AVCaptureDeviceInput(device: device)
        let output = AVCapturePhotoOutput()
        let capture = AVCaptureSession()
        session = capture
        if capture.canSetSessionPreset(.photo) { capture.sessionPreset = .photo }
        guard capture.canAddInput(input) else { throw Failure.unavailable }
        capture.addInput(input)
        guard capture.canAddOutput(output) else { throw Failure.unavailable }
        capture.addOutput(output)
        capture.startRunning()
        guard capture.isRunning, output.availablePhotoCodecTypes.contains(.jpeg),
              let link = output.connection(with: .video), link.isEnabled, link.isActive else {
            throw Failure.unavailable
        }
        queue.asyncAfter(deadline: .now() + 15) { [weak self] in self?.finish(.failure(Failure.failed)) }
        let settings = AVCapturePhotoSettings(format: [AVVideoCodecKey: AVVideoCodecType.jpeg])
        output.capturePhoto(with: settings, delegate: self)
    }

    func photoOutput(_ output: AVCapturePhotoOutput, didFinishProcessingPhoto photo: AVCapturePhoto, error: Error?) {
        let data = error == nil ? photo.fileDataRepresentation() : nil
        queue.async { [self] in if continuation != nil { jpeg = data } }
    }

    func photoOutput(_ output: AVCapturePhotoOutput, didFinishCaptureFor resolvedSettings: AVCaptureResolvedPhotoSettings,
                     error: Error?) {
        let success = error == nil
        queue.async { [self] in
            if success, let jpeg { finish(.success(jpeg)) }
            else { finish(.failure(Failure.failed)) }
        }
    }

    func cancel() {
        queue.async { [self] in
            cancelled = true
            finish(.failure(Failure.cancelled))
        }
    }

    private func finish(_ result: Result<Data, Error>) {
        guard let pending = continuation else { return }
        continuation = nil
        if let session, session.isRunning { session.stopRunning() }
        session = nil
        jpeg = nil
        pending.resume(with: result)
    }
}

@MainActor
@objc(happle_CameraV1)
final class CameraService: Service {
    private let captured = CapturedData()
    private var active: StillCapture?

    override func stopListening() {
        active?.cancel()
        captured.clear()
    }

    override func perform(_ method: UInt32, data: Data, window: NSWindow) async throws -> Data {
        if method >= 1000 { return try captured.perform(method, data) }
        try Input(data).end()
        switch method {
        case 1: return MediaAccess.status(.video).data
        case 2: return await MediaAccess.request(.video).data
        case 3:
            try MediaAccess.status(.video).require()
            guard active == nil else { throw Failure.busy }
            let capture = StillCapture()
            active = capture
            defer { active = nil }
            let jpeg = try await capture.run()
            return try captured.keep(jpeg, type: "public.jpeg")
        default: throw Failure.unsupported
        }
    }
}
#endif
