import CoreVideo
import XCTest
@testable import TailRemote

final class SessionSecurityTests: XCTestCase {
    private func request(_ path: String = "/api/offer", method: String = "POST", direct: Bool = false,
                         token: String? = nil, local: Bool = false, sessionID: String? = nil,
                         body: String = "{}") -> HostRequest {
        HostRequest(method: method, path: path, body: Data(body.utf8), local: local,
                    direct: direct, directToken: token, clientIP: "203.0.113.8", hostHeader: nil,
                    sessionID: sessionID)
    }

    func testSecurityPreferencesDefaultOffAndRoundTrip() throws {
        let name = "TailRemote.SessionSecurityTests.\(UUID())"
        let defaults = try XCTUnwrap(UserDefaults(suiteName: name))
        defer { defaults.removePersistentDomain(forName: name) }
        XCTAssertFalse(SessionSecuritySettings.load(from: defaults).requireApproval)
        XCTAssertFalse(SessionSecuritySettings.load(from: defaults).lockOnDisconnect)
        SessionSecuritySettings(requireApproval: true, lockOnDisconnect: true).save(to: defaults)
        XCTAssertTrue(SessionSecuritySettings.load(from: defaults).requireApproval)
        XCTAssertTrue(SessionSecuritySettings.load(from: defaults).lockOnDisconnect)
    }

    @MainActor
    func testOnlyLocalAndCurrentFixedKeyAreExempt() {
        let host = HostController()
        let saved = host.sessionSecurity
        defer { host.sessionSecurity = saved }
        host.sessionSecurity.requireApproval = true
        host.directConfig = DirectNetworkConfig(enabled: true, token: "Abcd12", fixedKey: true)
        XCTAssertTrue(host.requiresSessionApproval(request()))
        XCTAssertFalse(host.requiresSessionApproval(request(local: true)))
        XCTAssertFalse(host.requiresSessionApproval(request(direct: true, token: host.directConfig.cookieCredential)))
        XCTAssertTrue(host.requiresSessionApproval(request(direct: true, token: "expired")))
        host.directConfig.fixedKey = false
        XCTAssertTrue(host.requiresSessionApproval(request(direct: true, token: host.directConfig.cookieCredential)))
    }

    @MainActor
    func testApprovalDeniesTimesOutAndResumesExactlyOnce() async throws {
        let host = HostController()
        let saved = host.sessionSecurity
        defer { host.sessionSecurity = saved }
        host.sessionSecurity.requireApproval = true
        var ended: [UUID] = []
        host.onSessionApprovalEnded = { ended.append($0) }
        host.onSessionApproval = { request, decide in
            XCTAssertEqual(request.address, "203.0.113.8")
            decide(false)
            decide(true)
        }
        do {
            try await host.waitForSessionApproval(request())
            XCTFail("A rejected connection must not be admitted")
        } catch SessionApprovalError.denied {}
        XCTAssertEqual(ended.count, 1)
        host.onSessionApproval = { _, _ in }
        do {
            try await host.waitForSessionApproval(request(), timeout: .milliseconds(10))
            XCTFail("An expired connection must not be admitted")
        } catch SessionApprovalError.expired {}
        host.onSessionApproval = { _, decide in decide(true) }
        try await host.waitForSessionApproval(request())
        XCTAssertEqual(Set(ended).count, 3)
    }

    @MainActor
    func testSessionModeIsOwnedAndBlocksControlRoutes() async throws {
        let backend = TestBackend()
        let host = HostController()
        host.media = MediaEngine(backend: backend)
        let result = try await host.media.answer(sdp: "test", displayID: 0, fps: 30, codec: nil,
                                                audio: false, hostIPs: [], viewer: nil, switchDirection: false,
                                                address: "203.0.113.8", mode: .view)
        let id = result.sessionID
        defer { host.media.close(sessionID: id) }
        let forbidden = await host.handle(request("/api/clipboard", method: "GET"))
        XCTAssertEqual(forbidden.status, 403)
        XCTAssertFalse(host.authorizeTransfer(request("/api/files/upload", sessionID: id)))
        let body = "{\"sessionID\":\"\(id)\",\"mode\":\"control\"}"
        let other = await host.handle(request("/api/session-mode", direct: true, body: body))
        XCTAssertEqual(other.status, 404)
        let ok = await host.handle(request("/api/session-mode", body: body))
        XCTAssertEqual(ok.status, 200)
        XCTAssertTrue(host.authorizeTransfer(request("/api/files/upload", sessionID: id)))
        XCTAssertFalse(host.authorizeTransfer(request("/api/files/upload", direct: true, sessionID: id)))
        XCTAssertTrue(host.media.connectedViewers().isEmpty)
        backend.session.onConnected?()
        XCTAssertEqual(host.media.connectedViewers().map(\.address), ["203.0.113.8"])
        XCTAssertEqual(host.media.connectedViewers().map(\.mode), [.control])
        XCTAssertTrue(host.media.setMode(.view, sessionID: id))
        XCTAssertFalse(host.authorizeTransfer(request("/api/files/upload", sessionID: id)))
        var privacyLocks = 0
        host.media.onRemoteControlEnded = { privacyLocks += 1 }
        host.media.close(sessionID: id)
        XCTAssertTrue(host.media.connectedViewers().isEmpty)
        XCTAssertEqual(privacyLocks, 1)
    }
}

private final class TestBackend: MediaTransportBackend {
    let kind = MediaTransportBackendKind.tailrtc
    let supportedCodecs = ["H264"]
    let session = TestTransport()
    func makeSession() throws -> any MediaTransportSession { session }
}

private final class TestTransport: MediaTransportSession {
    let hasAudio = false
    var onConnected: (() -> Void)?
    var onDisconnected: (() -> Void)?
    var onDataChannelOpen: ((String) -> Void)?
    var onDataChannelMessage: ((Data) -> Void)?
    var onFrameDropped: (() -> Void)?
    var onKeyframeRequest: (() -> Void)?

    func negotiateOffer(_ options: MediaTransportOfferOptions,
                        onNegotiated: ((CaptureLimits) async throws -> Void)?) async throws -> MediaTransportAnswerResult {
        MediaTransportAnswerResult(sdp: "answer", captureLimits: .init(blockSize: 16, maxBlocksPerFrame: 8160, maxBlocksPerSecond: 244800))
    }
    func renegotiateAudio(offerSDP: String) async throws -> String? { nil }
    func updateStream(maxBitrateMbps: Int?, updateBitrate: Bool, fps: Int?) -> Bool { false }
    func sendDataChannelText(_ text: String) -> Bool { false }
    func snapshot() async -> MediaTransportSessionSnapshot {
        .init(connectionState: "connected", iceState: "connected", encoder: nil, width: nil, height: nil, framesEncoded: nil, fps: nil)
    }
    func stats(includeExtended: Bool) async -> [String: Any] { [:] }
    func close() {}
    func pushVideoFrame(_ pixelBuffer: CVPixelBuffer, timestampNs: Int64, forceKeyFrame: Bool) {}
    func pushAudioPCM(_ interleavedInt16: UnsafeBufferPointer<Int16>, hostTime: UInt64) {}
}
