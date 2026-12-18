#include "SessionPolicy.h"

namespace tv::host_detail {

bool parseSessionMode(std::string_view text, SessionMode& out) {
    if (text == "view") { out = SessionMode::View; return true; }
    if (text == "control") { out = SessionMode::Control; return true; }
    return false;
}

namespace {
int64_t unixNowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
               std::chrono::system_clock::now().time_since_epoch())
        .count();
}
} // namespace

bool ApprovalQueue::enqueue(const std::string& peer, const std::string& peerName, bool direct, std::string& idOut) {
    std::function<void(bool)> cb;
    bool notify = false;
    {
        std::lock_guard lock(mutex_);
        size_t pending = 0;
        for (const auto& t : tickets_)
            if (!t.decided) ++pending;
        if (pending >= kMaxPending) return false;
        Ticket t;
        t.info.id = "ap" + std::to_string(nextId_++);
        t.info.peer = peer;
        t.info.peerName = peerName;
        t.info.direct = direct;
        t.info.requestedAtMs = unixNowMs();
        t.info.expiresAtMs = t.info.requestedAtMs + static_cast<int64_t>(timeoutMs_);
        t.expiresAt = std::chrono::steady_clock::now() + std::chrono::milliseconds(timeoutMs_);
        tickets_.push_back(std::move(t));
        idOut = tickets_.back().info.id;
        if (pending == 0) {
            notify = true;
            cb = onPendingChanged_;
        }
    }
    if (notify && cb) cb(true);
    return true;
}

ApprovalDecision ApprovalQueue::wait(const std::string& id, const std::function<bool()>& aborted) {
    std::function<void(bool)> cb;
    ApprovalDecision decision = ApprovalDecision::Expired;
    {
        std::unique_lock lock(mutex_);
        const auto findTicket = [&]() -> Ticket* {
            for (auto& t : tickets_)
                if (t.info.id == id) return &t;
            return nullptr;
        };
        Ticket* t = findTicket();
        if (!t) return ApprovalDecision::Expired;
        const auto deadline = t->expiresAt;
        bool resolvedHere = false; // timeout / shutdown: this thread ended the pending state itself
        for (;;) {
            t = findTicket();
            if (!t) return ApprovalDecision::Expired;
            if (t->decided) break;
            if (aborted && aborted()) {
                t->decided = true;
                t->decision = ApprovalDecision::Expired;
                resolvedHere = true;
                break;
            }
            const auto now = std::chrono::steady_clock::now();
            if (now >= deadline) {
                t->decided = true;
                t->decision = ApprovalDecision::Expired;
                resolvedHere = true;
                break;
            }
            cv_.wait_until(lock, std::min(deadline, now + std::chrono::milliseconds(250)));
        }
        decision = t->decision;
        if (resolvedHere) {
            size_t pending = 0;
            for (const auto& other : tickets_)
                if (!other.decided) ++pending;
            if (pending == 0) cb = onPendingChanged_;
        }
        tickets_.erase(tickets_.begin() + (t - tickets_.data()));
    }
    if (cb) cb(false);
    return decision;
}

bool ApprovalQueue::decide(const std::string& id, bool allow) {
    std::function<void(bool)> cb;
    {
        std::lock_guard lock(mutex_);
        Ticket* target = nullptr;
        for (auto& t : tickets_) {
            if (t.info.id == id && !t.decided) {
                target = &t;
                break;
            }
        }
        if (!target) return false;
        target->decided = true;
        target->decision = allow ? ApprovalDecision::Allowed : ApprovalDecision::Denied;
        cv_.notify_all();
        size_t pending = 0;
        for (const auto& other : tickets_)
            if (!other.decided) ++pending;
        if (pending == 0) cb = onPendingChanged_;
    }
    if (cb) cb(false);
    return true;
}

std::optional<ApprovalQueue::Info> ApprovalQueue::current() const {
    std::lock_guard lock(mutex_);
    for (const auto& t : tickets_) {
        if (!t.decided) return t.info;
    }
    return std::nullopt;
}

size_t ApprovalQueue::pendingCount() const {
    std::lock_guard lock(mutex_);
    size_t pending = 0;
    for (const auto& t : tickets_)
        if (!t.decided) ++pending;
    return pending;
}

void ApprovalQueue::cancelAll() {
    std::function<void(bool)> cb;
    bool any = false;
    {
        std::lock_guard lock(mutex_);
        for (auto& t : tickets_) {
            if (!t.decided) {
                t.decided = true;
                t.decision = ApprovalDecision::Expired;
                any = true;
            }
        }
        cv_.notify_all();
        if (any) cb = onPendingChanged_;
    }
    if (any && cb) cb(false);
}

void ApprovalQueue::setPendingChangedCallback(std::function<void(bool)> cb) {
    std::function<void(bool)> fire;
    bool pendingNow = false;
    {
        std::lock_guard lock(mutex_);
        onPendingChanged_ = std::move(cb);
        for (const auto& t : tickets_)
            if (!t.decided) pendingNow = true;
        if (pendingNow) fire = onPendingChanged_;
    }
    if (pendingNow && fire) fire(true);
}

bool LockOnEndTracker::tick(bool enabled, bool anyConnectedControl, bool anyConnected,
                            std::chrono::steady_clock::time_point now) {
    if (anyConnectedControl) controlSinceIdle_ = true;
    if (armedSince_ && anyConnected) armedSince_.reset(); // a reconnect during the grace period cancels the lock
    if (!anyConnected) {
        if (enabled && controlSinceIdle_ && !armedSince_) armedSince_ = now;
        controlSinceIdle_ = false;
    }
    if (armedSince_ && now - *armedSince_ >= grace_) {
        armedSince_.reset();
        return true;
    }
    return false;
}

} // namespace tv::host_detail
