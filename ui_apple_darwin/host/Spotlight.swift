#if HIRSEL_SPOTLIGHT
import AppKit
import CoreSpotlight
import UniformTypeIdentifiers

@MainActor
@objc(happle_SpotlightV1)
final class SpotlightService: Service {
    // Deletion by domain never touches items belonging to another app feature.
    static let domain = "hirsel.ui.v1"
    static let prefix = domain + "."

    static func item(_ data: Data) throws -> CSSearchableItem {
        var input = Input(data)
        let id = try input.string(limit: 255)
        let title = try input.string(limit: 512)
        let summary = try input.string(limit: 4096, empty: true)
        let days = try input.count()
        let keywords = try input.strings(count: 16, length: 128)
        guard (1...365).contains(days) else { throw Failure.invalid }
        let fields = CSSearchableItemAttributeSet(contentType: .text)
        fields.title = title
        fields.contentDescription = summary
        fields.keywords = keywords
        let result = CSSearchableItem(uniqueIdentifier: prefix + id, domainIdentifier: domain, attributeSet: fields)
        result.expirationDate = Date(timeIntervalSinceNow: Double(days) * 86400)
        return result
    }

    override func perform(_ method: UInt32, data: Data, window: NSWindow) async throws -> Data {
        var input = Input(data)
        switch method {
        case 1:
            try input.end()
            return Data([CSSearchableIndex.isIndexingAvailable() ? 1 : 0])
        case 2:
            let item = try Self.item(data)
            try Task.checkCancellation()
            try await CSSearchableIndex.default().indexSearchableItems([item])
        case 3:
            let id = try input.string(limit: 255)
            try input.end()
            try Task.checkCancellation()
            try await CSSearchableIndex.default().deleteSearchableItems(withIdentifiers: [Self.prefix + id])
        case 4:
            try input.end()
            try Task.checkCancellation()
            try await CSSearchableIndex.default().deleteSearchableItems(withDomainIdentifiers: [Self.domain])
        default: throw Failure.unsupported
        }
        return Data()
    }
}
#endif
