#pragma once
// Portable (no Windows headers) remote-session control policy shared by the HTTP routes, the maintenance
// loop and the unit tests: view/control mode handling, connection-approval decisions, the approval ticket
// queue that parked /api/offer requests wait on, and the lock-on-end tracker.
#include "rtc/SessionMode.h"
#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace tv::host_detail {

// Parses the wire spelling ("view" / "control", exact). Anything else is rejected.
bool parseSessionMode(std::string_view text, SessionMode& out);

// Machine-wide security preferences persisted in settings.json through the local-only /api/settings route.
// Both are opt-in (default off) so existing installs keep their current behaviour.
struct SecuritySettings {
    bool confirmConnections = false; // ask the person at the host before non-fixed-credential viewers connect
    bool lockOnControlEnd = false;   // lock the interactive session after the last remote control ends
};

// How a caller proved who they are. A fixed key is a Direct Network key the owner chose and handed out on
// purpose, so it is vetted by construction. A generated code rotates and may have been shared more widely, and
// a tailnet identity is only as trusted as the tailnet's membership, so those are the credentials that the
// opt-in confirmation applies to. Local callers (trusted loopback UI) never need approval.
enum class CredentialKind { Local, DirectFixedKey, DirectRotatingCode, TailnetIdentity };

// True when a connection presenting this credential needs local approval before it is established.
inline bool approvalRequired(const SecuritySettings& s, CredentialKind k) {
    if (!s.confirmConnections) return false;
    return k == CredentialKind::DirectRotatingCode || k == CredentialKind::TailnetIdentity;
}

// Sessions a caller currently holds, by mode; input to the legacy (no X-TailRemote-Session header) decision.
struct CallerSessionCounts {
    int control = 0;
    int view = 0;
};
enum class MutationVerdict { Allow, ViewOnly, ApprovalRequired };
// Side-effect request from a remote caller that did not name its session: a viewer (any view-only session)
// is denied even when the same caller also holds a control session, and callers whose connections need
// approval must name an approved control session instead of relying on the legacy path.
inline MutationVerdict legacyMutationVerdict(const CallerSessionCounts& counts, bool approvalRequiredForCaller) {
    if (approvalRequiredForCaller) return MutationVerdict::ApprovalRequired;
    if (counts.view > 0) return MutationVerdict::ViewOnly;
    return MutationVerdict::Allow;
}
inline const char* mutationCode(MutationVerdict v) {
    switch (v) {
    case MutationVerdict::ViewOnly: return "view_only";
    case MutationVerdict::ApprovalRequired: return "approval_required";
    case MutationVerdict::Allow: return "";
    }
    return "";
}

// ---- Connection approval tickets ----

enum class ApprovalDecision { Pending, Allowed, Denied, Expired };

// Serialises local consent for connection requests that need it. The remote /api/offer worker parks in wait()
// (never holding the host mutex) while the host UI shows current() and the person at the PC answers through
// the local-only /api/session-approval route. Everything fails closed: a timeout, host shutdown or a vanished
// ticket resolves as Expired, never Allowed.
class ApprovalQueue {
public:
    struct Info {
        std::string id;
        std::string peer;     // caller address; shown to the local user only, never to remote callers
        std::string peerName; // best-effort device name ("" when unknown)
        bool direct = false;
        int64_t requestedAtMs = 0; // unix epoch ms
        int64_t expiresAtMs = 0;   // unix epoch ms
    };
    static constexpr size_t kMaxPending = 2;
    static constexpr int kDefaultTimeoutMs = 45000;

    explicit ApprovalQueue(int timeoutMs = kDefaultTimeoutMs) : timeoutMs_(timeoutMs > 0 ? timeoutMs : kDefaultTimeoutMs) {}

    // Registers a request. Returns false when too many requests are already waiting (caller replies 429).
    bool enqueue(const std::string& peer, const std::string& peerName, bool direct, std::string& idOut);
    // Blocks the calling worker until the ticket is decided, times out, or `aborted` returns true (host
    // shutdown). The ticket is removed once its waiter has collected the decision.
    ApprovalDecision wait(const std::string& id, const std::function<bool()>& aborted);
    // Records the local user's decision. Returns false when the ticket is unknown or already resolved.
    bool decide(const std::string& id, bool allow);
    // Oldest undecided request (the one the host UI shows).
    std::optional<Info> current() const;
    size_t pendingCount() const;
    // Resolves every waiting request as Expired (host shutdown).
    void cancelAll();
    // Invoked with the internal lock not held whenever the set of pending requests becomes non-empty or
    // empty, so the host can pause/resume remote input while a consent prompt is on screen.
    void setPendingChangedCallback(std::function<void(bool pending)> cb);

private:
    struct Ticket {
        Info info;
        ApprovalDecision decision = ApprovalDecision::Pending;
        bool decided = false;
        std::chrono::steady_clock::time_point expiresAt{};
    };
    void notifyPendingChanged(bool pending);

    mutable std::mutex mutex_;
    std::condition_variable cv_;
    std::vector<Ticket> tickets_; // pending, plus resolved tickets until their waiter collects them
    std::function<void(bool)> onPendingChanged_;
    int timeoutMs_;
    uint64_t nextId_ = 1;
};

// ---- Lock-on-end tracker ----

// Decides when the opt-in workstation lock fires: only after a session that was actually connected in
// control mode has ended, only once every connected session has ended (so a simultaneous viewer is not
// disrupted), after a grace period that a reconnect cancels, and never when a session is established.
class LockOnEndTracker {
public:
    static constexpr auto kGrace = std::chrono::seconds(5);
    // Feed once per maintenance tick. Returns true exactly once, when the lock should be performed now.
    bool tick(bool enabled, bool anyConnectedControl, bool anyConnected, std::chrono::steady_clock::time_point now);
    // Re-arm delay for tests.
    void setGrace(std::chrono::milliseconds grace) { grace_ = grace; }
    bool armed() const { return armedSince_.has_value(); }

private:
    bool controlSinceIdle_ = false; // a session was connected in control mode since the last fully-idle moment
    std::optional<std::chrono::steady_clock::time_point> armedSince_;
    std::chrono::milliseconds grace_ = kGrace;
};

// ---- Local activity feed ----

// Monotonic version bumped whenever something the host UI displays may have changed (sessions, prompts). The
// local-only /api/activity route long-polls on it instead of the tray polling /api/status continuously.
class ActivityFeed {
public:
    uint64_t version() const {
        std::lock_guard lock(mutex_);
        return version_;
    }
    void bump() {
        std::lock_guard lock(mutex_);
        ++version_;
        cv_.notify_all();
    }
    // Waits until version() != since or `timeout` elapses. Returns the version observed after waking.
    uint64_t wait(uint64_t since, std::chrono::milliseconds timeout) {
        std::unique_lock lock(mutex_);
        cv_.wait_for(lock, timeout, [&] { return version_ != since; });
        return version_;
    }

private:
    mutable std::mutex mutex_;
    std::condition_variable cv_;
    uint64_t version_ = 1;
};

} // namespace tv::host_detail
