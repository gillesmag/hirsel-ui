#if HIRSEL_CALENDAR
import AppKit
import EventKit

struct Appointment: Codable, Sendable {
    let identifier: String
    let title: String
    let start_ms: Int64
    let end_ms: Int64
    let all_day: Bool
}

struct EventRange: Sendable {
    let start: Date
    let end: Date
    init(_ input: inout Input) throws {
        let a = try input.number()
        let b = try input.number()
        guard a < b, b < 253402300800000, b - a <= 366 * 86400000 else { throw Failure.invalid }
        start = Date(timeIntervalSince1970: Double(a) / 1000)
        end = Date(timeIntervalSince1970: Double(b) / 1000)
    }
}

private actor CalendarWorker {
    func events(in range: EventRange, limit: Int) throws -> [Appointment] {
        try Task.checkCancellation()
        try CalendarService.status(writeOnly: false).require()
        let store = EKEventStore()
        let predicate = store.predicateForEvents(withStart: range.start, end: range.end, calendars: nil)
        var items: [Appointment] = []
        store.enumerateEvents(matching: predicate) { event, stop in
            if Task.isCancelled { stop.pointee = true; return }
            guard let start = event.startDate, let end = event.endDate,
                  let id = event.eventIdentifier,
                  let a = Int64(exactly: (start.timeIntervalSince1970 * 1000).rounded()),
                  let b = Int64(exactly: (end.timeIntervalSince1970 * 1000).rounded()), b >= a else { return }
            items.append(Appointment(identifier: id, title: event.title ?? "", start_ms: a, end_ms: b,
                                     all_day: event.isAllDay))
            if items.count == limit { stop.pointee = true }
        }
        try Task.checkCancellation()
        try CalendarService.status(writeOnly: false).require()
        return items.sorted { $0.start_ms < $1.start_ms }
    }

    func create(_ range: EventRange, title: String) throws {
        try Task.checkCancellation()
        try CalendarService.status(writeOnly: true).require(allowLimited: true)
        let store = EKEventStore()
        guard let calendar = store.defaultCalendarForNewEvents else { throw Failure.unavailable }
        let event = EKEvent(eventStore: store)
        event.calendar = calendar
        event.title = title
        event.startDate = range.start
        event.endDate = range.end
        try Task.checkCancellation()
        try store.save(event, span: .thisEvent)
    }
}

@MainActor
@objc(happle_CalendarV1)
final class CalendarService: Service {
    private let worker = CalendarWorker()

    // A write-only grant never implies permission to query. An app with a
    // full-access purpose string can create without a second purpose string.
    nonisolated static func status(writeOnly: Bool) -> DeviceAccess {
        let entitlement = "com.apple.security.personal-information.calendars"
        let full = "NSCalendarsFullAccessUsageDescription"
        let write = "NSCalendarsWriteOnlyAccessUsageDescription"
        let description = writeOnly && AppAccess.description(write) ? write : full
        if let missing = AppAccess.missing(description, sandbox: entitlement, runtime: entitlement) { return missing }
        switch EKEventStore.authorizationStatus(for: .event) {
        case .fullAccess: return .authorized
        case .writeOnly: return .limited
        case .notDetermined: return .notDetermined
        case .restricted: return .restricted
        default: return .denied
        }
    }

    override func perform(_ method: UInt32, data: Data, window: NSWindow) async throws -> Data {
        var input = Input(data)
        switch method {
        case 1, 2, 5, 6:
            try input.end()
            let writeOnly = method >= 5
            let status = Self.status(writeOnly: writeOnly)
            if method == 2 && (status == .notDetermined || status == .limited) {
                _ = try await EKEventStore().requestFullAccessToEvents()
            } else if method == 6 && status == .notDetermined {
                guard AppAccess.description("NSCalendarsWriteOnlyAccessUsageDescription") else {
                    return DeviceAccess.missingDescription.data
                }
                _ = try await EKEventStore().requestWriteOnlyAccessToEvents()
            }
            return Self.status(writeOnly: writeOnly).data
        case 3:
            let range = try EventRange(&input)
            let limit = try input.count()
            try input.end()
            guard (1...200).contains(limit) else { throw Failure.invalid }
            return try encoded(await worker.events(in: range, limit: limit))
        case 4:
            let range = try EventRange(&input)
            let title = try input.string(limit: 512).trimmingCharacters(in: .whitespacesAndNewlines)
            try input.end()
            guard !title.isEmpty else { throw Failure.invalid }
            try await worker.create(range, title: title)
            return Data()
        default: throw Failure.unsupported
        }
    }
}
#endif
