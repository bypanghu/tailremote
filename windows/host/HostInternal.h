#pragma once
#include "DirectNetwork.h"
#include "rtc/Session.h"
#include "Tailnet.h"
#include "transfer/Transfer.h"
#include "updater/Updater.h"
#include "TailHTTP.h"
#include "SessionPolicy.h"
#include "SmallContainers.h"
#include <functional>

namespace tv::host_detail {
using Req = http::Request;
using Res = http::Response;
struct Active {
    std::string owner, displayID, hostIP;
    bool direct = false;
    std::shared_ptr<Session> session;
    // How the owner authenticated; decides whether its connections need local approval. Fixed once created.
    CredentialKind credential = CredentialKind::TailnetIdentity;
};
using SessionMap = tv::FlatMap<std::string, Active>;
struct AuthFailures {
    tv::FlatMap<std::string, std::vector<std::chrono::steady_clock::time_point>> byPeer;
    std::vector<std::chrono::steady_clock::time_point> global;
    void clear() {
        byPeer.clear();
        global.clear();
    }
};
// Remote-session control state shared by every HTTP listener (loopback + Direct Network) and the
// maintenance loop. `settings` is read and written under the host `mutex`; the queue and feed carry their
// own locks and never call back into the host with those held.
struct HostSecurity {
    HostSecurity() = default;
    explicit HostSecurity(int approvalTimeoutMs) : approvals(approvalTimeoutMs) {}
    SecuritySettings settings;
    ApprovalQueue approvals{ApprovalQueue::kDefaultTimeoutMs};
    ActivityFeed activity;
    std::function<bool()> shuttingDown; // true once the host is stopping; parked approvals resolve as Expired
};
void reply(Res& res, const MutJsonDoc& body, int status = 200);
void replyEmpty(Res& res, int status = 200);
void replyError(Res& res, std::string_view msg, int status = 400);
// {"error": msg, "code": code} with an HTTP status, e.g. code "approval_denied" (403) / "approval_timeout" (408).
void replyErrorWithCode(Res& res, std::string_view msg, std::string_view code, int status);
void writeUpdateStatus(MutJsonVal out, const updater::RemoteSnapshot& s);
JsonDoc parseBody(const std::string& text);
std::string peerIP(const Req& req);
std::string directPeerIP(const Req& req);
bool isDirectCookieValid(const Req& req, const DirectConfig& cfg);
void registerTailnetAuth(http::Server& server, const bool& test, const int& port,
                         const std::function<bool(const Req&)>& local, std::mutex& mutex, const Tailnet& net);
void registerDirectAuth(http::Server& srv, std::mutex& mutex, const DirectConfig& directCfg,
                        AuthFailures& authFailures);
void expireAuthFailures(std::mutex& mutex, AuthFailures& authFailures);

// Credential classification for a request: trusted loopback, or the Direct Network credential mode that is
// active (fixed key vs generated code), or tailnet identity.
CredentialKind credentialKindFor(bool hostLocal, bool isDirect, const DirectConfig& directCfg);
// Best-effort tailnet device name for a peer address ("" when unknown / Direct Network).
std::string peerNameFor(const Tailnet& net, const std::string& owner);
// Authorizes a side-effecting request (clipboard, file transfer, display changes) from a remote caller.
// Trusted loopback callers always pass. Remote callers must name a control session of their own through the
// X-TailRemote-Session header; the legacy header-less path is only accepted for callers holding no view-only
// session whose connections do not need approval. While a consent prompt is pending every remote mutation is
// refused. Replies with 403 and returns false when denied.
bool authorizeRemoteMutation(const Req& r, Res& res, bool isDirect, const std::function<bool(const Req&)>& local,
                             std::mutex& mutex, SessionMap& sessions, DirectConfig& directCfg,
                             HostSecurity& security);
// Waits for local approval of a connection. Returns 0 when allowed, otherwise the HTTP status to reply with
// (message/code filled in). The caller must not hold `mutex` while waiting.
int awaitConnectionApproval(Res& res, HostSecurity& security, const std::string& peer, const std::string& peerName,
                            bool direct);
// Local-only /api/activity snapshot: sessions with peer addresses, the pending prompt and the security flags.
MutJsonDoc buildActivityDoc(std::mutex& mutex, SessionMap& sessions, Tailnet& net, HostSecurity& security);

void registerSessionRoutes(http::Server& srv, bool isDirect, const bool& test,
                           const std::function<bool(const Req&)>& local,
                           const std::function<std::vector<Display>()>& available,
                           std::mutex& mutex, Tailnet& net, Rtc& rtc, Transfer& transfer,
                           SessionMap& sessions, DirectConfig& directCfg, HostSecurity& security,
                           std::string& lastSessionError, uint64_t& lastSessionErrorAtMs,
                           std::optional<std::chrono::steady_clock::time_point>& idleSince);
void registerCommonRoutes(http::Server& srv, bool isDirect, const bool& test,
                          const bool& physicalModes, const std::wstring& web,
                          const std::function<bool(const Req&)>& local,
                          const std::function<std::vector<Display>()>& available,
                          std::mutex& mutex, Tailnet& net, Rtc& rtc, Transfer& transfer,
                          updater::RemoteManager& updaterMgr,
                          SessionMap& sessions, DirectConfig& directCfg, HostSecurity& security,
                          std::string& directError, std::string& lastSessionError,
                          uint64_t& lastSessionErrorAtMs, bool& restorePending,
                          std::optional<std::chrono::steady_clock::time_point>& idleSince);
} // namespace tv::host_detail
