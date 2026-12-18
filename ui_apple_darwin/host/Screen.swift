#if HIRSEL_SCREEN
import AppKit
import AVFoundation
import ScreenCaptureKit

// SCContentFilter is an immutable selection delivered by the OS. Transfer
// the reference once to the main actor. No lists of screens or windows
// cross the app boundary.
private struct ChosenContent: @unchecked Sendable { let filter: SCContentFilter }

@MainActor
private final class ScreenSession: NSObject, SCContentSharingPickerObserver, SCRecordingOutputDelegate, SCStreamDelegate {
    private var selection: SCContentFilter?
    private var stream: SCStream?
    private var failure: Failure?
    private var started = false
    private var finished = false
    private var stopping = false
    private var stopRequested = false
    private var ownsPicker = false

    nonisolated func contentSharingPicker(_ picker: SCContentSharingPicker, didCancelFor stream: SCStream?) {
        guard stream == nil else { return }
        Task { @MainActor [weak self] in if self?.selection == nil { self?.failure = .cancelled } }
    }

    nonisolated func contentSharingPicker(_ picker: SCContentSharingPicker,
                                          didUpdateWith filter: SCContentFilter, for stream: SCStream?) {
        guard stream == nil else { return }
        let choice = ChosenContent(filter: filter)
        Task { @MainActor [weak self] in
            guard let self, ownsPicker, selection == nil, failure == nil else { return }
            selection = choice.filter
        }
    }

    nonisolated func contentSharingPickerStartDidFailWithError(_ error: Error) {
        Task { @MainActor [weak self] in self?.failure = .unavailable }
    }

    nonisolated func stream(_ stream: SCStream, didStopWithError error: Error) {
        let code = (error as NSError).code
        Task { @MainActor [weak self] in
            guard let self else { return }
            if code == SCStreamError.userStopped.rawValue { stopping = true }
            else { failure = code == SCStreamError.userDeclined.rawValue ? .denied : .failed }
        }
    }

    nonisolated func recordingOutputDidStartRecording(_ recordingOutput: SCRecordingOutput) {
        Task { @MainActor [weak self] in self?.started = true }
    }

    nonisolated func recordingOutput(_ recordingOutput: SCRecordingOutput, didFailWithError error: Error) {
        Task { @MainActor [weak self] in self?.failure = .failed }
    }

    nonisolated func recordingOutputDidFinishRecording(_ recordingOutput: SCRecordingOutput) {
        Task { @MainActor [weak self] in self?.finished = true }
    }

    func requestStop() throws {
        guard started, !finished, !stopping, !stopRequested else { throw Failure.notFound }
        stopRequested = true
    }

    func cancel() {
        failure = .cancelled
        stop()
    }

    private func stop() {
        guard let stream, !stopping else { return }
        stopping = true
        stream.stopCapture { [weak self] error in
            if error != nil { Task { @MainActor in if self?.finished != true { self?.failure = .failed } } }
        }
    }

    private func wait(until deadline: ContinuousClock.Instant) async throws {
        try Task.checkCancellation()
        if let failure { throw failure }
        guard ContinuousClock.now < deadline else { throw Failure.unavailable }
        try await Task.sleep(for: .milliseconds(100))
    }

    // One observer owns the shared picker for the duration of a capture.
    // Avoid stealing or replacing another component's active picker.
    func run(seconds: Int, captured: CapturedData, onStart: () -> Void) async throws -> Data {
        let picker = SCContentSharingPicker.shared
        guard !picker.isActive else { throw Failure.busy }
        let previous = picker.defaultConfiguration
        var policy = SCContentSharingPickerConfiguration()
        policy.allowedPickerModes = [.singleDisplay, .singleWindow, .singleApplication]
        policy.allowsChangingSelectedContent = false
        picker.defaultConfiguration = policy
        picker.add(self)
        ownsPicker = true
        picker.isActive = true
        defer {
            stop()
            ownsPicker = false
            picker.remove(self)
            picker.isActive = false
            picker.defaultConfiguration = previous
            self.stream = nil
            selection = nil
        }
        picker.present()
        let choiceDeadline = ContinuousClock.now.advanced(by: .seconds(120))
        while selection == nil { try await wait(until: choiceDeadline) }
        guard let selection else { throw Failure.cancelled }
        try Task.checkCancellation()
        if let failure { throw failure }

        let file = try RecordingFile(extension: "mp4")
        let config = SCStreamConfiguration()
        let size = selection.contentRect.size
        guard size.width.isFinite, size.height.isFinite, size.width > 0, size.height > 0 else {
            throw Failure.unavailable
        }
        let scale = min(CGFloat(selection.pointPixelScale), 1920 / size.width, 1080 / size.height)
        guard scale.isFinite, scale > 0 else { throw Failure.unavailable }
        config.width = max(2, Int(size.width * scale) & ~1)
        config.height = max(2, Int(size.height * scale) & ~1)
        config.minimumFrameInterval = CMTime(value: 1, timescale: 30)
        config.capturesAudio = false
        config.captureMicrophone = false
        let stream = SCStream(filter: selection, configuration: config, delegate: self)
        let recording = SCRecordingOutputConfiguration()
        guard recording.availableOutputFileTypes.contains(.mp4),
              recording.availableVideoCodecTypes.contains(.h264) else { throw Failure.unsupported }
        recording.outputURL = file.url
        recording.videoCodecType = .h264
        recording.outputFileType = .mp4
        let output = SCRecordingOutput(configuration: recording, delegate: self)
        try stream.addRecordingOutput(output)
        do { try await stream.startCapture() }
        catch {
            if (error as NSError).code == SCStreamError.userDeclined.rawValue { throw Failure.denied }
            throw Failure.failed
        }
        self.stream = stream
        try Task.checkCancellation()
        let startDeadline = ContinuousClock.now.advanced(by: .seconds(15))
        while !started && !finished { try await wait(until: startDeadline) }
        if let failure { throw failure }
        if started { onStart() }
        let deadline = ContinuousClock.now.advanced(by: .seconds(seconds))
        while !finished && !stopping && !stopRequested && ContinuousClock.now < deadline {
            if output.recordedFileSize > CapturedData.maximum { throw Failure.overflow }
            try await wait(until: deadline.advanced(by: .seconds(1)))
        }
        stop()
        let finishDeadline = ContinuousClock.now.advanced(by: .seconds(15))
        while !finished { try await wait(until: finishDeadline) }
        if let failure { throw failure }
        try Task.checkCancellation()
        let duration = output.recordedDuration.seconds
        guard duration.isFinite, duration >= 0, duration <= 600 else { throw Failure.failed }
        return try captured.keep(await file.read(), type: "public.mpeg-4", duration: Int((duration * 1000).rounded()))
    }
}

@MainActor
@objc(happle_ScreenCaptureV1)
final class ScreenService: Service {
    private let captured = CapturedData()
    private var current: ScreenSession?

    override func stopListening() {
        current?.cancel()
        captured.clear()
    }

    override func perform(_ method: UInt32, data: Data, window: NSWindow) async throws -> Data {
        if method >= 1000 { return try captured.perform(method, data) }
        var input = Input(data)
        switch method {
        case 3:
            let seconds = try input.count()
            try input.end()
            guard (1...300).contains(seconds) else { throw Failure.invalid }
            guard current == nil else { throw Failure.busy }
            guard window.isVisible && window.isKeyWindow else { throw Failure.notAllowed }
            let session = ScreenSession()
            current = session
            defer { current = nil }
            return try await session.run(seconds: seconds, captured: captured) { self.emit(1) }
        case 4:
            try input.end()
            guard let current else { throw Failure.notFound }
            try current.requestStop()
            return Data()
        default: throw Failure.unsupported
        }
    }
}
#endif
