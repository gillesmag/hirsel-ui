#if HIRSEL_AUDIO
import AppKit
import AVFAudio

// Only bytes already held by the app. No microphone, URL or file grants.
// Larger clips can be uploaded incrementally without exceeding the ABI limit.
@MainActor
@objc(happle_AudioV1)
final class AudioService: Service, @MainActor AVAudioPlayerDelegate {
    struct State: Codable {
        let playing: Bool
        let position_ms: UInt64
        let duration_ms: UInt64
    }

    private var player: AVAudioPlayer?
    private var buffer = Data()
    private var expected = 0

    private func clearUpload() {
        buffer = Data()
        expected = 0
    }

    override func stopListening() {
        player?.delegate = nil
        player?.stop()
        player = nil
        clearUpload()
    }

    func audioPlayerDidFinishPlaying(_ player: AVAudioPlayer, successfully flag: Bool) {
        if player === self.player { emit(flag ? 1 : 2) }
    }

    func audioPlayerDecodeErrorDidOccur(_ player: AVAudioPlayer, error: Error?) {
        if player === self.player { emit(2) }
    }

    private func play(_ data: Data) throws {
        guard !data.isEmpty else { throw Failure.invalid }
        let next = try AVAudioPlayer(data: data)
        guard next.duration.isFinite, next.duration > 0, next.duration < 1e10, next.prepareToPlay() else {
            throw Failure.failed
        }
        next.delegate = self
        guard next.play() else { throw Failure.unavailable }
        player?.delegate = nil
        player?.stop()
        player = next
        clearUpload()
    }

    override func perform(_ method: UInt32, data: Data, window: NSWindow) async throws -> Data {
        var input = Input(data)
        switch method {
        case 1:
            try play(input.bytes(limit: 1 << 20))
        case 2, 3, 5:
            try input.end()
            guard let player else { throw Failure.notFound }
            if method == 2 { player.pause() }
            if method == 3 && !player.play() { throw Failure.unavailable }
            if method == 5 {
                let position = max(0, min(player.currentTime, player.duration))
                return try encoded(State(playing: player.isPlaying, position_ms: UInt64(position * 1000),
                                         duration_ms: UInt64(player.duration * 1000)))
            }
        case 4:
            try input.end()
            stopListening()
        case 6:
            let seconds = Double(try input.number()) / 1000
            try input.end()
            guard let player else { throw Failure.notFound }
            guard seconds <= player.duration else { throw Failure.invalid }
            player.currentTime = seconds
        case 7:
            let total = try input.count()
            try input.end()
            guard (1...(64 << 20)).contains(total) else { throw Failure.invalid }
            clearUpload()
            expected = total
        case 8:
            let offset = try input.count()
            let part = try input.bytes(limit: (1 << 20) - 4)
            guard !part.isEmpty, offset == buffer.count, part.count <= expected - offset else { throw Failure.invalid }
            buffer.append(part)
        case 9:
            try input.end()
            guard expected > 0, buffer.count == expected else { throw Failure.invalid }
            try play(buffer)
        default: throw Failure.unsupported
        }
        return Data()
    }
}
#endif
