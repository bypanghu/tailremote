import Foundation

enum SessionMode: String {
    case view, control

    static func parse(_ value: String?) throws -> Self {
        guard let value else { return .control }
        guard let mode = Self(rawValue: value) else {
            throw PlatformError("Invalid session mode.", status: 400)
        }
        return mode
    }
}

struct ConnectedViewer {
    let id: String
    let address: String
    let connectedAt: Date
    let mode: SessionMode
}

struct SessionSecuritySettings {
    var requireApproval: Bool
    var lockOnDisconnect: Bool

    static func load(from defaults: UserDefaults = .standard) -> Self {
        Self(requireApproval: defaults.bool(forKey: "SessionRequireApproval"),
             lockOnDisconnect: defaults.bool(forKey: "SessionLockOnDisconnect"))
    }

    func save(to defaults: UserDefaults = .standard) {
        defaults.set(requireApproval, forKey: "SessionRequireApproval")
        defaults.set(lockOnDisconnect, forKey: "SessionLockOnDisconnect")
    }
}

struct SessionApprovalRequest {
    let id: UUID
    let address: String
}

enum SessionApprovalError: Error {
    case denied, expired, busy

    var response: HostResponse {
        switch self {
        case .denied: .error("The host did not approve the connection.", status: 403, code: "approval_denied")
        case .expired: .error("Host approval timed out.", status: 408, code: "approval_timeout")
        case .busy: .error("Another connection request is awaiting approval.", status: 409, code: "approval_busy")
        }
    }
}
