#if HIRSEL_MICROPHONE
import AppKit
import AVFoundation

@MainActor
@objc(happle_MicrophoneV1)
final class MicrophoneService: Service {
    private let captured = CapturedData()
    private var recorder: AVAudioRecorder?

    override func stopListening() {
        recorder?.stop()
        captured.clear()
    }

    private func record(seconds: Int) async throws -> Data {
        guard recorder == nil else { throw Failure.busy }
        try MediaAccess.status(.audio).require()
        let file = try RecordingFile(extension: "m4a")
        let settings: [String: Any] = [
            AVFormatIDKey: kAudioFormatMPEG4AAC, AVSampleRateKey: 44100.0,
            AVNumberOfChannelsKey: 1, AVEncoderBitRateKey: 96000,
        ]
        let active = try AVAudioRecorder(url: file.url, settings: settings)
        guard active.prepareToRecord() else { throw Failure.unavailable }
        recorder = active
        defer {
            if active.isRecording { active.stop() }
            recorder = nil
        }
        try Task.checkCancellation()
        guard active.record(forDuration: Double(seconds)) else { throw Failure.failed }
        emit(1) // recording started
        let deadline = ContinuousClock.now.advanced(by: .seconds(seconds + 1))
        while active.isRecording && ContinuousClock.now < deadline {
            try await Task.sleep(for: .milliseconds(50))
        }
        if active.isRecording { active.stop() }
        try Task.checkCancellation()
        // Inspect the finalized stream rather than using wall-clock time.
        let recorded = try AVAudioFile(forReading: file.url)
        let rate = recorded.fileFormat.sampleRate
        guard rate.isFinite, rate > 0, recorded.length > 0 else { throw Failure.failed }
        let duration = Int((Double(recorded.length) * 1000 / rate).rounded())
        return try captured.keep(await file.read(), type: "com.apple.m4a-audio", duration: duration)
    }

    override func perform(_ method: UInt32, data: Data, window: NSWindow) async throws -> Data {
        if method >= 1000 { return try captured.perform(method, data) }
        var input = Input(data)
        switch method {
        case 1:
            try input.end()
            return MediaAccess.status(.audio).data
        case 2:
            try input.end()
            return await MediaAccess.request(.audio).data
        case 3:
            let seconds = try input.count()
            try input.end()
            guard (1...600).contains(seconds) else { throw Failure.invalid }
            return try await record(seconds: seconds)
        case 4:
            try input.end()
            guard let recorder, recorder.isRecording else { throw Failure.notFound }
            recorder.stop()
            return Data()
        default: throw Failure.unsupported
        }
    }
}
#endif
