// Linked only in the explicitly selected Google Sign-In application host.
// The app supplies its iOS/macOS OAuth client and callback scheme in Info.plist.
import AppKit
@preconcurrency import GoogleSignIn

private struct Account: Encodable {
    let user_id, email, display_name, picture, id_token, server_auth_code: String
    let scopes: [String]
}

private struct Tokens: Encodable {
    let user_id, access_token, id_token: String
    let expires_ms: UInt64
}

@MainActor
@objc(happle_GoogleV1)
final class GoogleService: Service {
    private static var busy = false
    private var interactive = false

    // Validate the SDK prerequisites before an interactive command.
    // The SDK raises Objective-C exceptions on a missing callback scheme.
    @objc var callbackScheme: String? {
        let bundle = Bundle.main
        guard let client = bundle.object(forInfoDictionaryKey: "GIDClientID") as? String,
              client.hasSuffix(".apps.googleusercontent.com"),
              client.utf8.count <= 255,
              let urls = bundle.object(forInfoDictionaryKey: "CFBundleURLTypes") as? [[String: Any]]
        else { return nil }
        let components = client.split(separator: ".", omittingEmptySubsequences: false)
        guard components.count == 4, !components[0].isEmpty,
              components[0].utf8.allSatisfy({ (48...57).contains($0) || (97...122).contains($0) || $0 == 45 })
        else { return nil }
        let scheme = components.reversed().joined(separator: ".")
        let registered = urls.contains { item in
            (item["CFBundleURLSchemes"] as? [String])?.contains(where: { $0.lowercased() == scheme }) == true
        }
        return registered ? scheme : nil
    }

    @objc(handleURL:)
    func handle(_ url: URL) -> Bool {
        guard interactive, let scheme = callbackScheme, url.scheme?.lowercased() == scheme else { return false }
        return GIDSignIn.sharedInstance.handle(url)
    }

    private func account(_ user: GIDGoogleUser, _ serverCode: String? = nil) throws -> Data {
        guard let id = user.userID, !id.isEmpty else { throw Failure.failed }
        let profile = user.profile
        return try encoded(Account(
            user_id: id, email: profile?.email ?? "", display_name: profile?.name ?? "",
            picture: profile?.hasImage == true ? profile?.imageURL(withDimension: 128)?.absoluteString ?? "" : "",
            id_token: user.idToken?.tokenString ?? "", server_auth_code: serverCode ?? "",
            scopes: user.grantedScopes ?? []))
    }

    private func scopes(_ input: inout Input) throws -> [String] {
        let values = try input.strings(count: 64, length: 256)
        guard values.allSatisfy({ scope in
            scope.utf8.allSatisfy({ $0 >= 33 && $0 <= 126 && $0 != 34 && $0 != 92 })
        }) else { throw Failure.invalid }
        return values
    }

    private func checkWindow(_ window: NSWindow) throws {
        if !window.isVisible || window.isMiniaturized || window.attachedSheet != nil { throw Failure.unavailable }
    }

    override func perform(_ method: UInt32, data: Data, window: NSWindow) async throws -> Data {
        guard callbackScheme != nil else { throw Failure.unavailable }
        guard Vault.accessGroup() != nil else { throw Failure.denied }
        guard !Self.busy else { throw Failure.busy }
        Self.busy = true
        defer { Self.busy = false; interactive = false }
        let sdk = GIDSignIn.sharedInstance
        guard sdk.configuration?.clientID == Bundle.main.object(forInfoDictionaryKey: "GIDClientID") as? String
        else { throw Failure.unavailable }
        var input = Input(data)
        do {
            if method == 1 {
                try input.end()
                guard sdk.hasPreviousSignIn() else { throw Failure.notFound }
                return try account(await sdk.restorePreviousSignIn())
            }
            if method == 2 {
                let nonce = try input.string(limit: 512, empty: true)
                let requested = try scopes(&input)
                try checkWindow(window)
                interactive = true
                let result = try await sdk.signIn(withPresenting: window, hint: nil,
                    additionalScopes: requested, nonce: nonce.isEmpty ? nil : nonce)
                return try account(result.user, result.serverAuthCode)
            }
            guard (3...6).contains(method) else { throw Failure.unsupported }
            let expected = try input.string(limit: 255)
            guard let user = sdk.currentUser, user.userID == expected else { throw Failure.notFound }
            if method == 3 {
                let requested = try scopes(&input)
                guard !requested.isEmpty else { throw Failure.invalid }
                if Set(requested).isSubset(of: Set(user.grantedScopes ?? [])) { return try account(user) }
                try checkWindow(window)
                interactive = true
                let result = try await user.addScopes(requested, presenting: window)
                return try account(result.user, result.serverAuthCode)
            }
            try input.end()
            if method == 4 {
                let current = try await user.refreshTokensIfNeeded()
                guard current.userID == expected else { throw Failure.notFound }
                let expiration = current.accessToken.expirationDate?.timeIntervalSince1970 ?? 0
                return try encoded(Tokens(
                    user_id: expected, access_token: current.accessToken.tokenString,
                    id_token: current.idToken?.tokenString ?? "", expires_ms: UInt64(max(0, expiration * 1000))))
            }
            if method == 5 { sdk.signOut() }
            else { try await sdk.disconnect() }
            return Data()
        } catch let error as GIDSignInError {
            switch error.code {
            case .canceled: throw Failure.cancelled
            case .keychain: throw Failure.denied
            case .hasNoAuthInKeychain: throw Failure.notFound
            default: throw Failure.failed
            }
        }
    }
}
