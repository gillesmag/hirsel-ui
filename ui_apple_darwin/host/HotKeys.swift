#if HIRSEL_HOTKEYS
import AppKit
import Carbon.HIToolbox

// Register named shortcuts with the system. No event tap, keyboard
// monitor, input monitoring permission or Accessibility trust.
@MainActor
protocol ShortcutRegistry: AnyObject {
    func register(scan: UInt32, modifiers: UInt32, pressed: @escaping @MainActor () -> Void) throws -> UInt32
    func unregister(_ token: UInt32)
}

@MainActor
private final class CarbonShortcuts: ShortcutRegistry {
    static let shared = CarbonShortcuts()
    private static let signature: UInt32 = 0x4872736c // Hrsl
    private var handler: EventHandlerRef?
    private var registrations: [UInt32: (EventHotKeyRef, @MainActor () -> Void)] = [:]
    private var next: UInt32 = 0

    private func listen() throws {
        if handler != nil { return }
        var press = EventTypeSpec(eventClass: OSType(kEventClassKeyboard), eventKind: UInt32(kEventHotKeyPressed))
        let status = InstallEventHandler(GetApplicationEventTarget(), { _, event, _ in
            guard Thread.isMainThread, let event else { return OSStatus(eventNotHandledErr) }
            var hotKey = EventHotKeyID()
            let status = GetEventParameter(event, EventParamName(kEventParamDirectObject),
                                           EventParamType(typeEventHotKeyID), nil,
                                           MemoryLayout<EventHotKeyID>.size, nil, &hotKey)
            guard status == noErr else { return OSStatus(eventNotHandledErr) }
            let signature = hotKey.signature, token = hotKey.id
            return MainActor.assumeIsolated {
                guard signature == CarbonShortcuts.signature,
                      let (_, pressed) = CarbonShortcuts.shared.registrations[token] else {
                    return OSStatus(eventNotHandledErr)
                }
                pressed()
                return noErr
            }
        }, 1, &press, nil, &handler)
        guard status == noErr else { throw Failure.unavailable }
    }

    private func removeIfIdle() {
        if registrations.isEmpty, let handler {
            RemoveEventHandler(handler)
            self.handler = nil
        }
    }

    func register(scan: UInt32, modifiers: UInt32, pressed: @escaping @MainActor () -> Void) throws -> UInt32 {
        guard next != .max else { throw Failure.overflow }
        try listen()
        next += 1
        var reference: EventHotKeyRef?
        let id = EventHotKeyID(signature: Self.signature, id: next)
        let result = RegisterEventHotKey(scan, modifiers, id, GetApplicationEventTarget(),
                                         UInt32(kEventHotKeyExclusive), &reference)
        guard result == noErr, let reference else {
            removeIfIdle()
            throw result == eventHotKeyExistsErr ? Failure.conflict : Failure.unavailable
        }
        registrations[next] = (reference, pressed)
        return next
    }

    func unregister(_ token: UInt32) {
        if let (reference, _) = registrations.removeValue(forKey: token) { UnregisterEventHotKey(reference) }
        removeIfIdle()
    }
}

@MainActor
@objc(happle_HotKeysV1)
final class HotKeyService: Service {
    var registry: any ShortcutRegistry = CarbonShortcuts.shared
    private var bindings: [UInt32: UInt32] = [:]

    override func stopListening() {
        for token in bindings.values { registry.unregister(token) }
        bindings.removeAll()
    }

    static func modifiers(_ mods: Int) throws -> UInt32 {
        guard mods < 16, mods & 14 != 0 else { throw Failure.invalid }
        var result: UInt32 = 0
        if mods & 1 != 0 { result |= UInt32(shiftKey) }
        if mods & 2 != 0 { result |= UInt32(controlKey) }
        if mods & 4 != 0 { result |= UInt32(optionKey) }
        if mods & 8 != 0 { result |= UInt32(cmdKey) }
        return result
    }

    override func perform(_ method: UInt32, data: Data, window: NSWindow) async throws -> Data {
        var input = Input(data)
        switch method {
        case 1:
            let action = UInt32(try input.count())
            let scan = UInt32(try input.count())
            let mask = try Self.modifiers(input.count())
            try input.end()
            guard action != 0, scan < 128, !(54...63).contains(scan) else { throw Failure.invalid }
            guard bindings[action] == nil else { throw Failure.conflict }
            guard bindings.count < 64 else { throw Failure.overflow }
            bindings[action] = try registry.register(scan: scan, modifiers: mask) { [weak self] in
                self?.emit(action)
            }
        case 2:
            let action = UInt32(try input.count())
            try input.end()
            guard let token = bindings.removeValue(forKey: action) else { throw Failure.notFound }
            registry.unregister(token)
        case 3:
            try input.end()
            stopListening()
        default: throw Failure.unsupported
        }
        return Data()
    }
}
#endif
