#if HIRSEL_LOCATION
import AppKit
import CoreLocation

struct LocationFix: Codable, Sendable {
    let latitude: Double
    let longitude: Double
    let accuracy_m: Double
    let timestamp_ms: UInt64

    init(_ point: CLLocation) throws {
        let timestamp = point.timestamp.timeIntervalSince1970
        guard CLLocationCoordinate2DIsValid(point.coordinate), point.horizontalAccuracy.isFinite,
              point.horizontalAccuracy >= 0, timestamp.isFinite, (0..<1e11).contains(timestamp) else {
            throw Failure.unavailable
        }
        latitude = point.coordinate.latitude
        longitude = point.coordinate.longitude
        accuracy_m = point.horizontalAccuracy
        timestamp_ms = UInt64(timestamp * 1000)
    }
}

// Core Location dispatches to the run loop on which the manager was
// constructed. Each request owns its own delegate and tears it down
// before another request can use the channel. No background tracking.
@MainActor
private final class LocationRequest: NSObject, @preconcurrency CLLocationManagerDelegate {
    private let manager = CLLocationManager()
    private let permission = Response<DeviceAccess>()
    private let fix = Response<LocationFix>()

    var status: DeviceAccess {
        switch manager.authorizationStatus {
        case .authorizedAlways, .authorizedWhenInUse: return .authorized
        case .restricted: return .restricted
        case .notDetermined: return .notDetermined
        default: return .denied
        }
    }

    func request() async throws -> DeviceAccess {
        if status != .notDetermined { return status }
        manager.delegate = self
        defer { manager.delegate = nil }
        return try await permission.wait(seconds: 120) { manager.requestWhenInUseAuthorization() }
    }

    func locate() async throws -> LocationFix {
        try status.require()
        manager.delegate = self
        manager.desiredAccuracy = kCLLocationAccuracyHundredMeters
        defer {
            manager.stopUpdatingLocation()
            manager.delegate = nil
        }
        return try await fix.wait(seconds: 30) { manager.requestLocation() }
    }

    func cancel() {
        permission.fail(.cancelled)
        fix.fail(.cancelled)
    }

    func locationManagerDidChangeAuthorization(_ manager: CLLocationManager) {
        if status != .notDetermined { permission.resolve(status) }
        if status == .denied || status == .restricted { fix.fail(.denied) }
    }

    func locationManager(_ manager: CLLocationManager, didUpdateLocations locations: [CLLocation]) {
        guard status == .authorized else { fix.fail(.denied); return }
        guard let point = locations.last, let value = try? LocationFix(point) else { fix.fail(.unavailable); return }
        fix.resolve(value)
    }

    func locationManager(_ manager: CLLocationManager, didFailWithError error: Error) {
        fix.fail((error as? CLError)?.code == .denied ? .denied : .unavailable)
    }
}

@MainActor
@objc(happle_LocationV1)
final class LocationService: Service {
    private var active: LocationRequest?

    override func stopListening() { active?.cancel() }

    override func perform(_ method: UInt32, data: Data, window: NSWindow) async throws -> Data {
        guard (1...3).contains(method) else { throw Failure.unsupported }
        try Input(data).end()
        let key = "com.apple.security.personal-information.location"
        if let missing = AppAccess.missing("NSLocationUsageDescription", sandbox: key, runtime: key) {
            if method == 3 { throw Failure.notAllowed }
            return missing.data
        }
        let query = LocationRequest()
        if method == 1 { return query.status.data }
        guard active == nil else { throw Failure.busy }
        active = query
        defer { active = nil }
        if method == 2 { return try await query.request().data }
        return try encoded(await query.locate())
    }
}
#endif
