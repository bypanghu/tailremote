#include <winsock2.h>
#include "Host.h"
#include "HostInternal.h"
#include "DisplayModes.h"
#include "Firewall.h"
#include "Service.h"
#include "VirtualDisplay.h"
#include "WinFs.h"
#include <algorithm>
#include <charconv>
#include <objbase.h>
#include <roapi.h>
#include <thread>
#include <vector>

namespace tv {
namespace host_detail {
void reply(Res& res, const MutJsonDoc& body, int status) {
    res.status = status;
    res.set_content(body.dump(), "application/json");
}
void replyError(Res& res, std::string_view msg, int status) {
    auto doc = MutJsonDoc::object();
    doc.root().set("error", msg);
    reply(res, doc, status);
}
JsonDoc parseBody(const std::string& text) {
    return JsonDoc::parse(text);
}
void replyErrorWithCode(Res& res, std::string_view msg, std::string_view code, int status) {
    auto doc = MutJsonDoc::object();
    doc.root().set("error", msg).set("code", code);
    reply(res, doc, status);
}
CredentialKind credentialKindFor(bool hostLocal, bool isDirect, const DirectConfig& directCfg) {
    if (hostLocal) return CredentialKind::Local;
    if (isDirect) return directCfg.hasKey() ? CredentialKind::DirectFixedKey : CredentialKind::DirectRotatingCode;
    return CredentialKind::TailnetIdentity;
}
std::string peerNameFor(const Tailnet& net, const std::string& owner) {
    if (owner.empty()) return {};
    for (const auto& peer : net.peers)
        if (std::find(peer.ips.begin(), peer.ips.end(), owner) != peer.ips.end()) return peer.name;
    return {};
}
bool authorizeRemoteMutation(const Req& r, Res& res, bool isDirect, const std::function<bool(const Req&)>& local,
                             std::mutex& mutex, SessionMap& sessions, DirectConfig& directCfg,
                             HostSecurity& security) {
    // Trusted loopback UI (panel, web UI opened on this PC) keeps full access; Direct Network listeners never
    // see loopback-shaped requests so `local` can only ever be true on the main server.
    if (!isDirect && local(r)) return true;
    const auto owner = isDirect ? directPeerIP(r) : peerIP(r);
    SecuritySettings settings;
    CallerSessionCounts counts;
    bool pending = false;
    CredentialKind kind = CredentialKind::TailnetIdentity;
    {
        std::lock_guard lock(mutex);
        settings = security.settings;
        pending = security.approvals.pendingCount() > 0;
        kind = credentialKindFor(false, isDirect, directCfg);
        const bool hasSessionHeader = r.has_header("X-TailRemote-Session");
        const auto downloadSession = r.path == "/api/files/download" ? r.get_param_value("sessionID") : std::string{};
        if (hasSessionHeader || !downloadSession.empty()) {
            const auto id = hasSessionHeader ? r.get_header_value("X-TailRemote-Session") : downloadSession;
            auto it = sessions.find(id);
            if (it == sessions.end() || it->second.owner != owner || it->second.direct != isDirect) {
                replyErrorWithCode(res, "Session closed", "session_closed", 403);
                return false;
            }
            if (it->second.session->mode() != SessionMode::Control) {
                replyErrorWithCode(res, "View-only sessions cannot change this PC", "view_only", 403);
                return false;
            }
            if (pending || it->second.session->inputPaused()) {
                replyErrorWithCode(res, "A connection request is waiting for approval on this PC", "approval_pending", 403);
                return false;
            }
            return true;
        }
        for (const auto& [key, active] : sessions) {
            if (active.owner != owner) continue;
            if (active.session->mode() == SessionMode::Control) ++counts.control;
            else ++counts.view;
        }
    }
    // Consent prompts pause every other remote capability, so a remote controller can never answer them
    // (directly, or through clipboard/file/display side effects) while the person at the PC decides.
    if (pending) {
        replyErrorWithCode(res, "A connection request is waiting for approval on this PC", "approval_pending", 403);
        return false;
    }
    switch (legacyMutationVerdict(counts, approvalRequired(settings, kind))) {
    case MutationVerdict::Allow:
        return true;
    case MutationVerdict::ViewOnly:
        replyErrorWithCode(res, "View-only sessions cannot change this PC", "view_only", 403);
        return false;
    case MutationVerdict::ApprovalRequired:
        replyErrorWithCode(res, "This connection requires approval on this PC before it can make changes",
                           "approval_required", 403);
        return false;
    }
    return false;
}
int awaitConnectionApproval(Res& res, HostSecurity& security, const std::string& peer, const std::string& peerName,
                            bool direct) {
    std::string id;
    if (!security.approvals.enqueue(peer, peerName, direct, id)) {
        replyErrorWithCode(res, "Too many connection requests are waiting for approval", "approval_busy", 429);
        return 429;
    }
    const auto decision = security.approvals.wait(id, [&] { return security.shuttingDown && security.shuttingDown(); });
    switch (decision) {
    case ApprovalDecision::Allowed:
        return 0;
    case ApprovalDecision::Denied:
        replyErrorWithCode(res, "The connection request was denied on this PC", "approval_denied", 403);
        return 403;
    case ApprovalDecision::Expired:
    case ApprovalDecision::Pending:
    default:
        replyErrorWithCode(res, "The connection request was not approved in time on this PC", "approval_timeout", 408);
        return 408;
    }
}
MutJsonDoc buildActivityDoc(std::mutex& mutex, SessionMap& sessions, Tailnet& net, HostSecurity& security) {
    auto doc = MutJsonDoc::object();
    auto root = doc.root();
    auto arr = root.addArr("sessions");
    std::lock_guard lock(mutex);
    for (const auto& [key, active] : sessions) {
        const auto d = active.session->diagnostics();
        auto row = arr.pushObj();
        row.set("id", key)
            .set("direct", active.direct)
            .set("connectionState", d.connectionState)
            .set("mode", sessionModeName(d.mode))
            .set("inputPaused", d.inputPaused)
            .set("establishedAtMs", d.connectedAtUnixMs);
        if (d.connectedAtUnixMs > 0) row.set("connected", true);
        // Peer addresses are for the trusted local UI only; remote callers never see them.
        row.set("peerIP", active.owner);
        row.set("peerName", peerNameFor(net, active.owner));
    }
    auto sec = root.addObj("security");
    sec.set("confirmConnections", security.settings.confirmConnections).set("lockOnControlEnd", security.settings.lockOnControlEnd);
    root.set("pendingCount", static_cast<uint64_t>(security.approvals.pendingCount()));
    if (auto cur = security.approvals.current()) {
        auto pa = root.addObj("pendingApproval");
        pa.set("id", cur->id)
            .set("peer", cur->peer)
            .set("peerName", cur->peerName)
            .set("direct", cur->direct)
            .set("requestedAtMs", cur->requestedAtMs)
            .set("expiresAtMs", cur->expiresAtMs);
    }
    return doc;
}
} // namespace host_detail
using namespace host_detail;

bool serve(bool test, std::atomic_bool& quitting, void* fixtureWindow, const char* testOutput,
           const HostTestOptions* options, std::string* errOut) {
    if (!test) options = nullptr;
    const bool physicalModes = !test || testOutput;
    int port = options ? options->port : (test ? 17582 : 17581);
    std::string localHost = "127.0.0.1:" + std::to_string(port);
    auto web = options && !options->webDirOverride.empty() ? options->webDirOverride : fs::join(executableDirectory(), L"Web");
    if (!fs::exists(fs::join(web, L"index.html"))) {
        if (errOut) *errOut = "Missing Web assets";
        return false;
    }
    http::Server server;
    if (!server.wsaOk()) {
        if (errOut) *errOut = "Winsock initialization failed";
        return false;
    }
    std::mutex mutex;
    std::mutex directServerMutex;
    Tailnet net;
    DirectConfig directCfg = test ? DirectConfig{} : loadDirectConfig();
    if (!test && directCfg.enabled && directCfg.token.empty()) {
        directCfg.token = generateDirectToken();
        if (!directCfg.token.empty()) saveDirectConfig(directCfg);
    }
    std::string directError;
    std::string lastSessionError;
    uint64_t lastSessionErrorAtMs = 0;
    uint16_t boundDirectPort = 0;
    std::atomic_bool directBindPending{false};
    std::unique_ptr<http::Server> directServer;
    std::thread directThread;
    AuthFailures authFailures;
    Rtc rtc;
    Transfer transfer(options ? options->transferDirectory : std::wstring{});
    SessionMap sessions;
    // Remote-session control: persisted opt-in security settings in production, explicit fixture values in
    // test mode (never the developer's real settings.json, so tests stay deterministic).
    HostSecurity security(options ? options->approvalTimeoutMs : ApprovalQueue::kDefaultTimeoutMs);
    security.settings = options ? options->security : loadSecuritySettings();
    security.shuttingDown = [&] { return quitting.load(); };
    LockOnEndTracker lockTracker;
    std::string lastActivitySig;
    // The interactive tray window lives in the user's session (class "TailRemoteHost", Main.cpp); it is the
    // only thing that can show consent UI or lock the workstation when this host runs outside the desktop.
    auto notifyTray = [test](unsigned msg) {
        if (test) return;
        if (HWND tray = FindWindowW(L"TailRemoteHost", nullptr)) PostMessageW(tray, msg, 0, 0);
    };
    security.approvals.setPendingChangedCallback([&](bool pending) {
        // While a consent prompt is on screen every existing remote session is frozen, so a controller cannot
        // approve their own or anyone else's request through remote input.
        {
            std::lock_guard lock(mutex);
            for (auto& [key, active] : sessions) active.session->setInputPaused(pending);
        }
        security.activity.bump();
        if (pending) notifyTray(kTrayMsgApprovalPending);
    });
    auto refresh = [&] {
        bool wasConnected = false;
        {
            std::lock_guard lock(mutex);
            wasConnected = !net.authority.empty();
        }
        auto attempt = [&]() -> TailnetResult {
            TailnetResult r;
            if (test) {
                r.net.ip = "127.0.0.1";
                return r;
            }
            r = readTailnet();
            if (!r.ok()) return r;
            if (!configureServe(r.net, r.error, &r.errKind)) {
                if (r.errKind == TailnetErrKind::None) r.errKind = TailnetErrKind::Fatal;
            }
            return r;
        };
        TailnetResult res = attempt();
        if (!res.ok() && res.errKind == TailnetErrKind::Transient && wasConnected) {
            for (int i = 0; i < 10 && !quitting; ++i) Sleep(200);
            if (quitting) return;
            res = attempt();
        }
        Tailnet current = std::move(res.net);
        if (!res.ok()) {
            current.authority.clear();
            current.error = res.error;
        }
        std::lock_guard lock(mutex);
        net = std::move(current);
    };
    const std::function<std::vector<Display>()> available = [&] {
        auto outputs = displays();
        if (test && testOutput)
            std::erase_if(outputs,[&](const auto& d){return d.primary || d.id!=testOutput;});
        if (test && fixtureWindow) {
            auto window = static_cast<HWND>(fixtureWindow);
            auto monitor = MonitorFromWindow(window,MONITOR_DEFAULTTONEAREST);
            std::erase_if(outputs,[&](auto& d) {
                HMONITOR m = d.monitor;
                if (!m && d.output) { DXGI_OUTPUT_DESC info{}; d.output->GetDesc(&info); m = info.Monitor; }
                return m != monitor;
            });
            if (!outputs.empty()) {
                auto& d=outputs.front();
                d.id="fixture"; d.primary=true; d.window=window;
                GetClientRect(window,&d.bounds);
            }
        }
        return outputs;
    };
    auto restoreModes = [&] {
        bool complete=true;
        for (auto& d : available()) if (!modes::restore(d)) complete=false;
        return complete;
    };
    using Clock = std::chrono::steady_clock;
    std::optional<Clock::time_point> idleSince;
    bool restorePending=physicalModes;
    const std::function<bool(const Req&)> local = [&](const Req& r){ return r.get_header_value("Host") == localHost && !r.has_header("X-Forwarded-For"); };
    registerTailnetAuth(server, test, port, local, mutex, net);
    updater::RemoteManager updaterMgr;
    updaterMgr.setOnStateChanged([&](const updater::RemoteSnapshot& snap) {
        if (quitting) return;
        auto msgDoc = MutJsonDoc::object();
        msgDoc.root().set("type", "host-update-state");
        host_detail::writeUpdateStatus(msgDoc.root().addObj("update"), snap);
        const std::string msg = msgDoc.dump();
        std::vector<std::shared_ptr<Session>> targets;
        {
            std::lock_guard lock(mutex);
            targets.reserve(sessions.size());
            for (const auto& [k, active] : sessions) targets.push_back(active.session);
        }
        for (const auto& s : targets) s->sendMessage(msg);
    });
    auto registerCommonRoutes = [&](http::Server& srv, bool isDirect) {
        host_detail::registerCommonRoutes(srv, isDirect, test, physicalModes, web, local, available,
                                          mutex, net, rtc, transfer, updaterMgr, sessions, directCfg, security,
                                          directError, lastSessionError, lastSessionErrorAtMs,
                                          restorePending, idleSince);
    };

    auto stopDirectServer = [&] {
        std::lock_guard dlock(directServerMutex);
        if (directServer) {
            directServer->stop();
        }
        if (directThread.joinable()) directThread.join();
        directServer.reset();
        boundDirectPort = 0;
    };

    auto applyDirectConfigLocked = [&](const DirectConfig& next, bool persist, std::string* applyErr = nullptr) -> bool {
        if (!next.enabled) {
            if (persist && !saveDirectConfig(next, applyErr)) return false;
            if (directServer) directServer->stop();
            if (directThread.joinable()) directThread.join();
            directServer.reset();
            boundDirectPort = 0;
            directBindPending.store(false, std::memory_order_release);
            std::lock_guard lock(mutex);
            directCfg = next;
            directError.clear();
            authFailures.clear();
            return true;
        }
        if (directServer && boundDirectPort == next.port) {
            if (persist && !saveDirectConfig(next, applyErr)) return false;
            directBindPending.store(false, std::memory_order_release);
            std::lock_guard lock(mutex);
            directCfg = next;
            directError.clear();
            authFailures.clear();
            return true;
        }

        auto srv = std::make_unique<http::Server>();
        if (!srv->wsaOk()) {
            std::string err = "Winsock initialization failed";
            if (applyErr) *applyErr = err;
            std::lock_guard lock(mutex);
            directError = err;
            return false;
        }
        registerDirectAuth(*srv, mutex, directCfg, authFailures);
        registerCommonRoutes(*srv, true);

        if (!test && !options) ensureFirewallRules();
        if (!srv->bind_to_port(options ? "127.0.0.1" : "0.0.0.0", next.port)) {
            std::string err = "Could not bind Direct Network port " + std::to_string(next.port);
            if (applyErr) *applyErr = err;
            std::lock_guard lock(mutex);
            directError = err;
            return false;
        }
        // Persist configuration before stopping the previous listener.
        if (persist && !saveDirectConfig(next, applyErr)) {
            srv->stop();
            return false;
        }
        if (directServer) directServer->stop();
        if (directThread.joinable()) directThread.join();
        directServer.reset();
        boundDirectPort = 0;
        http::Server* raw = srv.get();
        std::thread nextThread([raw] { raw->listen_after_bind(); });
        {
            std::lock_guard lock(mutex);
            directCfg = next;
            directError.clear();
            authFailures.clear();
        }
        directServer = std::move(srv);
        boundDirectPort = next.port;
        directBindPending.store(false, std::memory_order_release);
        directThread = std::move(nextThread);
        return true;
    };

    struct ProgressiveDiscovery {
        std::mutex mu;
        std::condition_variable cv;
        bool running = false;
        bool finished = false;
        std::vector<TailnetPeer> partial;
        std::thread worker;
    } progDisc;
    auto joinProgDisc = [&] {
        std::thread toJoin;
        {
            std::lock_guard lock(progDisc.mu);
            progDisc.cv.notify_all();
            if (progDisc.worker.joinable()) toJoin = std::move(progDisc.worker);
        }
        if (toJoin.joinable()) toJoin.join();
    };

    registerCommonRoutes(server, false);
    server.Get("/api/peers", [&](const Req& r, Res& res){
        if (!local(r)) return replyError(res, "Local settings required", 403);
        if (!test) updaterMgr.checkIfStale(resolvedLanguage(), skippedUpdateVersion());
        std::vector<TailnetPeer> peers;
        bool online = false;
        {std::lock_guard lock(mutex); online = !net.authority.empty(); peers = net.peers;}
        auto writePeers = [&](const std::vector<TailnetPeer>& list, bool complete) {
            auto outDoc = MutJsonDoc::array();
            for (const auto& p : list) {
                auto row = outDoc.root().pushObj();
                row.set("id", p.id)
                   .set("name", p.name)
                   .set("dns", p.dns)
                   .set("os", p.os)
                   .set("url", p.url.empty() ? (p.dns.empty() ? std::string() : ("https://" + p.dns + ":7443")) : p.url)
                   .set("deviceType", p.deviceType.empty() ? "laptop" : p.deviceType)
                   .set("available", p.available)
                   .set("canWake", !p.lan.empty())
                   .set("viewing", p.viewing);
                if (!p.lan.empty()) {
                    row.set("mac", p.lan.front().mac)
                       .set("broadcast", p.lan.front().broadcast)
                       .set("subnet", p.lan.front().subnet);
                }
                if (p.latencyMs) row.set("latencyMs", *p.latencyMs);
                if (!p.networkPath.empty()) row.set("networkPath", p.networkPath);
                if (!p.lastSeen.empty()) row.set("lastSeen", p.lastSeen);
            }
            res.set_header("X-Discovery-Complete", complete ? "1" : "0");
            reply(res, outDoc);
        };
        if (!online) return writePeers({}, true);

        const bool progressive = r.has_param("progressive") && r.get_param_value("progressive") == "1";
        if (!progressive) {
            auto found = availableDesktops(peers);
            return writePeers(found, true);
        }

        size_t seen = 0;
        if (r.has_param("seen")) {
            auto val = r.get_param_value("seen");
            uint64_t parsed = 0;
            auto [end, ec] = std::from_chars(val.data(), val.data() + val.size(), parsed);
            if (ec == std::errc{} && end == val.data() + val.size()) seen = static_cast<size_t>(parsed);
        }
        std::thread prevWorker;
        std::vector<TailnetPeer> snapshot;
        bool complete = true;
        {
            std::unique_lock lock(progDisc.mu);
            if (!progDisc.running && (!progDisc.finished || seen == 0)) {
                if (progDisc.worker.joinable()) prevWorker = std::move(progDisc.worker);
                progDisc.running = true;
                progDisc.finished = false;
                progDisc.partial.clear();
                progDisc.worker = std::thread([&progDisc, peers = std::move(peers)]() {
                    auto finalList = availableDesktops(peers, [&](const std::vector<TailnetPeer>& partial) {
                        std::lock_guard lk(progDisc.mu);
                        progDisc.partial = partial;
                        progDisc.cv.notify_all();
                    });
                    std::lock_guard lk(progDisc.mu);
                    progDisc.partial = std::move(finalList);
                    progDisc.running = false;
                    progDisc.finished = true;
                    progDisc.cv.notify_all();
                });
            }
            if (prevWorker.joinable()) {
                lock.unlock();
                prevWorker.join();
                lock.lock();
            }
            progDisc.cv.wait_for(lock, std::chrono::seconds(15), [&] {
                return quitting.load() || !progDisc.running || progDisc.partial.size() > seen;
            });
            snapshot = progDisc.partial;
            complete = !progDisc.running || quitting.load();
        }
        writePeers(snapshot, complete);
    });
    server.Post("/api/settings", [&](const Req& r,Res& res){
        if (!local(r) || test) return replyError(res, "Local settings required", 403);
        auto bodyDoc = parseBody(r.body);
        if (!bodyDoc) return replyError(res, "Invalid JSON body", 400);
        auto body = bodyDoc.root();
        std::string saveErr;
        if (!saveSettings(body, &saveErr)) {
            return replyError(res, saveErr.empty() ? "Could not save settings" : saveErr, 400);
        }
        // Remote-session security keys follow the persisted file in memory under the host mutex.
        {
            const bool hasConfirm = body["confirmConnections"].isBool();
            const bool hasLock = body["lockOnControlEnd"].isBool();
            if (hasConfirm || hasLock) {
                std::lock_guard lock(mutex);
                if (hasConfirm) security.settings.confirmConnections = body.boolean("confirmConnections");
                if (hasLock) security.settings.lockOnControlEnd = body.boolean("lockOnControlEnd");
            }
        }
        security.activity.bump();
        auto outDoc = MutJsonDoc::object();
        outDoc.root().set("ok", true);
        reply(res, outDoc);
    });
    // Local-only consent answer for a parked connection request. The person at the PC clicks Allow/Deny in the
    // panel; the waiting /api/offer worker (never holding `mutex`) then proceeds or fails closed.
    server.Post("/api/session-approval", [&](const Req& r, Res& res){
        if (!local(r)) return replyError(res, "Local settings required", 403);
        auto bodyDoc = parseBody(r.body);
        if (!bodyDoc || !bodyDoc.root().isObject()) return replyError(res, "Invalid JSON body", 400);
        const auto body = bodyDoc.root();
        const std::string id = body.str("id");
        const std::string decision = body.str("decision");
        if (id.empty()) return replyError(res, "Missing id", 400);
        if (decision != "allow" && decision != "deny") return replyError(res, "decision must be allow or deny", 400);
        if (!security.approvals.decide(id, decision == "allow"))
            return replyError(res, "Connection request is no longer pending", 404);
        auto outDoc = MutJsonDoc::object();
        outDoc.root().set("ok", true);
        reply(res, outDoc);
    });
    // Local-only lightweight snapshot for the tray/panel overlay: sessions with peer addresses, the pending
    // consent prompt and the security flags. Optional long poll (`since`/`wait`) parks the worker on the
    // activity feed instead of having the UI poll /api/status continuously.
    server.Get("/api/activity", [&](const Req& r, Res& res){
        if (!local(r)) return replyError(res, "Local settings required", 403);
        uint64_t since = 0;
        if (r.has_param("since")) {
            auto v = r.get_param_value("since");
            std::from_chars(v.data(), v.data() + v.size(), since);
        }
        int waitMs = 0;
        if (r.has_param("wait")) {
            auto v = r.get_param_value("wait");
            int parsed = 0;
            if (std::from_chars(v.data(), v.data() + v.size(), parsed).ec == std::errc{})
                waitMs = std::clamp(parsed, 0, 25000);
        }
        auto doc = buildActivityDoc(mutex, sessions, net, security);
        if (waitMs > 0 && security.activity.version() == since) {
            security.activity.wait(since, std::chrono::milliseconds(waitMs));
            doc = buildActivityDoc(mutex, sessions, net, security);
        }
        doc.root().set("version", static_cast<uint64_t>(security.activity.version()));
        reply(res, doc);
    });
    server.Post("/api/direct", [&](const Req& r, Res& res){
        if (!local(r) || (test && !options)) return replyError(res, "Local access required.", 403);
        auto bodyDoc = parseBody(r.body);
        if (!bodyDoc) return replyError(res, "Invalid JSON body", 400);
        auto body = bodyDoc.root();
        if (!body.isObject()) return replyError(res, "Expected a JSON object", 400);
        std::vector<std::shared_ptr<Session>> revoked;
        {
            std::lock_guard dlock(directServerMutex);
            DirectConfig prev;
            {
                std::lock_guard lock(mutex);
                prev = directCfg;
            }
            DirectConfig next = prev;
            if (body["enabled"].isBool())
                next.enabled = body.boolean("enabled");
            if (auto pv = body["port"]; !pv.isNull()) {
                if (!pv.isInt())
                    return replyError(res, "Direct port must be between 1024 and 65535 (excluding 7443 and 17581).", 400);
                int p = pv.i32();
                if (!isValidDirectPort(p))
                    return replyError(res, "Direct port must be between 1024 and 65535 (excluding 7443 and 17581).", 400);
                next.port = static_cast<uint16_t>(p);
            }
            // Fixed key (local-only setter behind the same local/Origin checks as the rest of this route).
            // Any non-empty value must satisfy the shared key spec. Clearing it (or rotateToken) leaves fixed-key
            // mode by issuing a *fresh* generated code, so the dormant pre-key code is never resurrected.
            // The key itself is never echoed back: writeDirectStatus omits it and links stay credential-free.
            bool rotate = body.boolean("rotateToken", false);
            if (auto kv = body["key"]; kv.isString()) {
                const std::string key = kv.str();
                if (!key.empty() && !isValidDirectKey(key))
                    return replyError(res, "Direct Network key must be 6-32 printable ASCII characters without spaces.", 400);
                if (key.empty() && prev.hasKey()) rotate = true;
                next.key = key;
            } else if (!kv.isNull()) {
                return replyError(res, "Direct Network key must be a string.", 400);
            }
            if (rotate) next.key.clear(); // Reset to a freshly generated code also drops any fixed key.
            if (rotate || (next.enabled && next.token.empty())) {
                std::string tokErr;
                next.token = generateDirectToken(&tokErr);
                if (next.token.empty()) return replyError(res, tokErr.empty() ? "Failed to generate random token" : tokErr, 500);
            }
            // Changing either credential (or disabling) revokes Direct sessions and invalidates cookies via the
            // existing rotation behaviour, since cookies and sessions are re-checked against the new credential.
            const bool revokeDirect =
                (!next.enabled && prev.enabled) || (next.token != prev.token) || (next.key != prev.key);
            std::string applyErr;
            if (!applyDirectConfigLocked(next, !test, &applyErr)) {
                return replyError(res, applyErr.empty() ? "Could not apply Direct Network settings" : applyErr, 500);
            }
            if (revokeDirect) {
                std::lock_guard lock(mutex);
                for (auto it = sessions.begin(); it != sessions.end(); ) {
                    if (it->second.direct) {
                        revoked.push_back(std::move(it->second.session));
                        it = sessions.erase(it);
                    } else {
                        ++it;
                    }
                }
            }
            std::lock_guard lock(mutex);
            reply(res, directStatusDoc(directCfg, directError, true));
        }
        // Release revoked Direct sessions after both locks.
    });
    if (port == 0) port = server.bind_to_any_port("127.0.0.1");
    else if (!server.bind_to_port("127.0.0.1", port)) port = -1;
    if (port <= 0) {
        if (errOut) *errOut = "TailRemote port is already in use";
        return false;
    }
    localHost = "127.0.0.1:" + std::to_string(port);
    if (!test && directCfg.enabled) {
        std::lock_guard dlock(directServerMutex);
        if (!applyDirectConfigLocked(directCfg, false)) {
            directBindPending.store(true, std::memory_order_release);
        }
    }
    rtc.startHevcProbe();
    if (test) refresh();
    std::jthread maintenance([&](std::stop_token stop){
        if (!test && !stop.stop_requested() && !quitting) refresh();
        unsigned ticks = 0;
        bool powerActive = false;
        while (!stop.stop_requested() && !quitting) {
            Sleep(200);
            bool hasSessions = false;
            if (++ticks % 5 == 0) {
                std::vector<std::shared_ptr<Session>> expired;
                {
                    std::lock_guard lock(mutex);
                    for (const auto& [k, active] : sessions) {
                        auto d = active.session->diagnostics();
                        if (!d.error.empty()) {
                            lastSessionError = d.error;
                            lastSessionErrorAtMs = GetTickCount64();
                        } else if (d.connectedAtMs > lastSessionErrorAtMs) {
                            lastSessionError.clear();
                        }
                    }
                    for (auto it = sessions.begin(); it != sessions.end(); ) {
                        if (it->second.session->expired()) {
                            expired.push_back(std::move(it->second.session));
                            it = sessions.erase(it);
                        } else {
                            ++it;
                        }
                    }
                    hasSessions = !sessions.empty();
                    if (restorePending && sessions.empty()) {
                        auto now=Clock::now();
                        if (!idleSince) idleSince=now;
                        if (now-*idleSince >= std::chrono::seconds(3)) {
                            restorePending=!restoreModes();
                            idleSince=now;
                        }
                    }
                }
                // Release expired sessions outside `mutex`.
            } else {
                std::lock_guard lock(mutex);
                hasSessions = !sessions.empty();
            }
            // Remote-session bookkeeping: wake the local overlay on any session change, and drive the opt-in
            // lock that fires only after the last remote control session has ended (never on establish).
            bool lockNow = false;
            {
                std::lock_guard lock(mutex);
                std::string sig;
                bool anyConnected = false, anyConnectedControl = false;
                for (const auto& [k, active] : sessions) {
                    const Session* s = active.session.get();
                    sig += k;
                    sig += char(s->mode() == SessionMode::Control ? 'C' : 'V');
                    sig += char(s->isConnected() ? '1' : '0');
                    sig += char(s->inputPaused() ? 'P' : '-');
                    if (s->isConnected()) {
                        anyConnected = true;
                        if (s->mode() == SessionMode::Control) anyConnectedControl = true;
                    }
                }
                if (sig != lastActivitySig) {
                    lastActivitySig = sig;
                    security.activity.bump();
                }
                lockNow = lockTracker.tick(security.settings.lockOnControlEnd, anyConnectedControl, anyConnected,
                                           Clock::now());
            }
            if (lockNow && !test) {
                // Lock only from the interactive desktop. A host running outside the user's session cannot
                // lock anything itself, so it hands the request to the tray window that lives there.
                if (HDESK desk = OpenInputDesktop(0, FALSE, DESKTOP_READOBJECTS)) {
                    CloseDesktop(desk);
                    LockWorkStation();
                } else {
                    notifyTray(kTrayMsgLockWorkstation);
                }
            }
            if (hasSessions != powerActive) {
                powerActive = hasSessions;
                if (powerActive) {
                    transfer.syncSequence();
                    if (!test) updaterMgr.checkIfStale(resolvedLanguage(), skippedUpdateVersion());
                }
                SetThreadExecutionState(powerActive
                    ? (ES_CONTINUOUS | ES_DISPLAY_REQUIRED | ES_SYSTEM_REQUIRED)
                    : ES_CONTINUOUS);
            }
            if (!test && directBindPending.load(std::memory_order_acquire) && ticks % 10 == 0) {
                std::lock_guard dlock(directServerMutex);
                DirectConfig retryCfg;
                {
                    std::lock_guard lock(mutex);
                    retryCfg = directCfg;
                }
                if (!retryCfg.enabled) {
                    directBindPending.store(false, std::memory_order_release);
                } else if (!directServer || boundDirectPort != retryCfg.port) {
                    applyDirectConfigLocked(retryCfg, false);
                } else {
                    directBindPending.store(false, std::memory_order_release);
                }
            }
            if (!test && ticks == 75 && !rtc.hevcSupported()) {
                HRESULT hrCom = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
                rtc.ensureHevcSupported();
                if (SUCCEEDED(hrCom)) CoUninitialize();
            }
            if (!test && (ticks == 50 || ticks % 108000 == 0)) {
                updaterMgr.checkAsync(resolvedLanguage(), skippedUpdateVersion());
            }
            if (hasSessions && ticks % 2 == 0) {
                if (auto event = transfer.pollClipboard()) {
                    std::vector<std::shared_ptr<Session>> targets;
                    {
                        std::lock_guard lock(mutex);
                        targets.reserve(sessions.size());
                        // Clipboard content only travels to sessions that may control this PC; view-only
                        // viewers and sessions paused by a consent prompt are left out.
                        for (const auto& [k, active] : sessions)
                            if (active.session->acceptsRemoteInput()) targets.push_back(active.session);
                    }
                    for (const auto& s : targets) s->sendMessage(*event);
                }
            }
            if (ticks % 100 == 0) expireAuthFailures(mutex, authFailures);
            bool online = false;
            {
                std::lock_guard lock(mutex);
                online = !net.authority.empty();
            }
            if ((online && ticks % 100 == 0) || (!online && ticks % 40 == 0)) refresh();
        }
        if (powerActive) SetThreadExecutionState(ES_CONTINUOUS);
        server.stop();
    });
    if (options && options->listening) options->listening(port);
    server.listen_after_bind();
    // Both listeners have joined their workers: nothing can still be parked on a consent prompt.
    security.approvals.cancelAll();
    stopDirectServer();
    maintenance.request_stop();
    maintenance.join();
    joinProgDisc();
    sessions.clear();
    if (physicalModes) restoreModes();
    return true;
}
}
