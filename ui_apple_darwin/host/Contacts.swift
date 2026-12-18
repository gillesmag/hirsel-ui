#if HIRSEL_CONTACTS
import AppKit
import Contacts

struct ContactMatch: Codable, Sendable {
    let identifier: String
    let given_name: String
    let family_name: String
    let organization: String
    let email: [String]
    let phone: [String]
}

// CNContactStore can do synchronous work. Keep enumeration off the main
// actor and fetch only fields used by the typed result.
private actor ContactReader {
    func search(name: String, limit: Int) throws -> [ContactMatch] {
        try Task.checkCancellation()
        try ContactsService.status().require(allowLimited: true)
        let fields = [CNContactIdentifierKey, CNContactGivenNameKey, CNContactFamilyNameKey,
                      CNContactOrganizationNameKey, CNContactEmailAddressesKey, CNContactPhoneNumbersKey]
        let request = CNContactFetchRequest(keysToFetch: fields as [CNKeyDescriptor])
        request.predicate = CNContact.predicateForContacts(matchingName: name)
        var matches: [ContactMatch] = []
        try CNContactStore().enumerateContacts(with: request) { contact, stop in
            if Task.isCancelled { stop.pointee = true; return }
            matches.append(ContactMatch(identifier: contact.identifier, given_name: contact.givenName,
                family_name: contact.familyName, organization: contact.organizationName,
                email: contact.emailAddresses.prefix(8).map { $0.value as String },
                phone: contact.phoneNumbers.prefix(8).map { $0.value.stringValue }))
            if matches.count == limit { stop.pointee = true }
        }
        try Task.checkCancellation()
        try ContactsService.status().require(allowLimited: true)
        return matches
    }
}

@MainActor
@objc(happle_ContactsV1)
final class ContactsService: Service {
    private let reader = ContactReader()

    nonisolated static func status() -> DeviceAccess {
        let key = "com.apple.security.personal-information.addressbook"
        if let missing = AppAccess.missing("NSContactsUsageDescription", sandbox: key, runtime: key) { return missing }
        switch CNContactStore.authorizationStatus(for: .contacts) {
        case .notDetermined: return .notDetermined
        case .restricted: return .restricted
        case .authorized: return .authorized
        case .limited: return .limited
        default: return .denied
        }
    }

    override func perform(_ method: UInt32, data: Data, window: NSWindow) async throws -> Data {
        var input = Input(data)
        switch method {
        case 1, 2:
            try input.end()
            if method == 2 && Self.status() == .notDetermined {
                _ = try await CNContactStore().requestAccess(for: .contacts)
            }
            return Self.status().data
        case 3:
            let name = try input.string(limit: 255).trimmingCharacters(in: .whitespacesAndNewlines)
            let limit = try input.count()
            try input.end()
            guard !name.isEmpty, (1...50).contains(limit) else { throw Failure.invalid }
            return try encoded(await reader.search(name: name, limit: limit))
        default: throw Failure.unsupported
        }
    }
}
#endif
