// Optional direct PhotoKit access. The ordinary picker build has no
// permission request or library query. The authorized operation only
// reads a named asset and never enumerates, edits or deletes the library.
#if HIRSEL_PHOTO_LIBRARY
import Foundation
import Photos
import UniformTypeIdentifiers

@MainActor
final class ApplePhotoLibrary: PhotoLibraryBackend {
    private func mapped(_ status: PHAuthorizationStatus) -> PhotoAuthorization {
        switch status {
        case .authorized: .authorized
        case .limited: .limited
        case .notDetermined: .notDetermined
        case .denied: .denied
        case .restricted: .restricted
        @unknown default: .denied
        }
    }

    func status() -> PhotoAuthorization {
        guard let message = Bundle.main.object(forInfoDictionaryKey: "NSPhotoLibraryUsageDescription") as? String,
              !message.trimmingCharacters(in: .whitespacesAndNewlines).isEmpty else { return .missingDescription }
        return mapped(PHPhotoLibrary.authorizationStatus(for: .readWrite))
    }

    func request() async -> PhotoAuthorization {
        let current = status()
        guard current == .notDetermined else { return current }
        return mapped(await PHPhotoLibrary.requestAuthorization(for: .readWrite))
    }

    func load(_ identifier: String, network: Bool, limit: Int) async throws -> PhotoBytes {
        guard [.authorized, .limited].contains(status()) else { throw Failure.denied }
        let item = try await Self.original(identifier, network: network, limit: limit)
        try Task.checkCancellation()
        guard [.authorized, .limited].contains(status()) else { throw Failure.denied }
        return item
    }

    // Keep the synchronous fetch and resource enumeration off the
    // AppKit thread. Only the resulting immutable bytes cross back.
    @concurrent
    private static func original(_ identifier: String, network: Bool, limit: Int) async throws -> PhotoBytes {
        try Task.checkCancellation()
        let result = PHAsset.fetchAssets(withLocalIdentifiers: [identifier], options: nil)
        guard let asset = result.firstObject, asset.localIdentifier == identifier else { throw Failure.notFound }
        let type: PHAssetResourceType
        switch asset.mediaType {
        case .image: type = .photo
        case .video: type = .video
        default: throw Failure.unsupported
        }
        guard let resource = PHAssetResource.assetResources(for: asset).first(where: { $0.type == type }) else {
            throw Failure.notFound
        }
        let options = PHAssetResourceRequestOptions()
        options.isNetworkAccessAllowed = network
        let transfer = PhotoTransfer(limit: limit)
        let bytes = try await transfer.run {
            let request = PHAssetResourceManager.default().requestData(for: resource, options: options) { chunk in
                transfer.append(chunk)
            } completionHandler: { error in
                transfer.finish(error == nil ? nil : .failed)
            }
            return { PHAssetResourceManager.default().cancelDataRequest(request) }
        }
        let filename: String
        #if compiler(>=6.4)
        if #available(macOS 27, *) { filename = resource.filename ?? "" }
        else { filename = resource.originalFilename }
        #else
        filename = resource.originalFilename
        #endif
        return PhotoBytes(identifier: identifier, filename: filename,
                          type: resource.contentType.identifier, data: bytes)
    }
}
#endif
