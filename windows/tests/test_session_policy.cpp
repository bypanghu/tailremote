#include "SessionPolicy.h"

#include <atomic>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <thread>
#include <vector>

using namespace tv::host_detail;
using tv::SessionMode;
using Clock = std::chrono::steady_clock;

static int g_checks = 0;

#define CHECK(cond)                                                                      \
    do {                                                                                 \
        ++g_checks;                                                                      \
        if (!(cond)) {                                                                   \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);         \
            std::exit(1);                                                                \
        }                                                                                \
    } while (0)

static void testModesAndCredentials() {
    SessionMode mode = SessionMode::Control;
    CHECK(parseSessionMode("view", mode) && mode == SessionMode::View);
    CHECK(parseSessionMode("control", mode) && mode == SessionMode::Control);
    for (const char* bad : {"", "View", "CONTROL", "control ", "read", "owner"}) {
        mode = SessionMode::View;
        CHECK(!parseSessionMode(bad, mode));
        CHECK(mode == SessionMode::View); // untouched on failure
    }
    CHECK(std::string(sessionModeName(SessionMode::View)) == "view");
    CHECK(std::string(sessionModeName(SessionMode::Control)) == "control");

    SecuritySettings off;
    for (CredentialKind k : {CredentialKind::Local, CredentialKind::DirectFixedKey,
                             CredentialKind::DirectRotatingCode, CredentialKind::TailnetIdentity})
        CHECK(!approvalRequired(off, k));

    SecuritySettings on;
    on.confirmConnections = true;
    CHECK(!approvalRequired(on, CredentialKind::Local));
    CHECK(!approvalRequired(on, CredentialKind::DirectFixedKey)); // fixed keys are exempt
    CHECK(approvalRequired(on, CredentialKind::DirectRotatingCode));
    CHECK(approvalRequired(on, CredentialKind::TailnetIdentity));

    on.lockOnControlEnd = true; // unrelated flag must not change the approval decision
    CHECK(approvalRequired(on, CredentialKind::TailnetIdentity));

    CHECK(legacyMutationVerdict({0, 0}, false) == MutationVerdict::Allow);
    CHECK(legacyMutationVerdict({2, 0}, false) == MutationVerdict::Allow);
    CHECK(legacyMutationVerdict({1, 1}, false) == MutationVerdict::ViewOnly); // any view session denies
    CHECK(legacyMutationVerdict({0, 1}, false) == MutationVerdict::ViewOnly);
    CHECK(legacyMutationVerdict({3, 0}, true) == MutationVerdict::ApprovalRequired);
    CHECK(legacyMutationVerdict({0, 0}, true) == MutationVerdict::ApprovalRequired); // no session at all
    CHECK(std::string(mutationCode(MutationVerdict::ViewOnly)) == "view_only");
    CHECK(std::string(mutationCode(MutationVerdict::ApprovalRequired)) == "approval_required");
    CHECK(std::string(mutationCode(MutationVerdict::Allow)).empty());
}

static void testApprovalQueueDecisions() {
    std::vector<bool> transitions;
    ApprovalQueue q;
    q.setPendingChangedCallback([&](bool pending) { transitions.push_back(pending); });

    std::string id;
    CHECK(q.enqueue("100.64.0.9", "laptop", false, id));
    CHECK(!id.empty());
    CHECK(q.pendingCount() == 1);
    auto cur = q.current();
    CHECK(cur && cur->id == id && cur->peer == "100.64.0.9" && cur->peerName == "laptop" && !cur->direct);
    CHECK(cur->expiresAtMs > cur->requestedAtMs);
    CHECK(cur->expiresAtMs - cur->requestedAtMs == ApprovalQueue::kDefaultTimeoutMs);
    CHECK(transitions == std::vector<bool>{true});

    // Decisions from a second thread wake the parked waiter.
    std::atomic_int allowedResults = 0;
    std::thread waiter([&] { allowedResults = q.wait(id, {}) == ApprovalDecision::Allowed ? 1 : 0; });
    while (q.pendingCount() == 1 && !q.current()) {}
    CHECK(q.decide(id, true));
    waiter.join();
    CHECK(allowedResults == 1);
    CHECK(q.pendingCount() == 0);
    CHECK(!q.current());
    CHECK(!q.decide(id, true)); // already resolved
    CHECK(!q.decide("nope", false));
    CHECK(transitions == (std::vector<bool>{true, false}));

    // Deny path.
    CHECK(q.enqueue("203.0.113.4", "", true, id));
    cur = q.current();
    CHECK(cur && cur->direct);
    std::atomic_int deniedResults = 0;
    std::thread waiter2([&] { deniedResults = q.wait(id, {}) == ApprovalDecision::Denied ? 1 : 0; });
    CHECK(q.decide(id, false));
    waiter2.join();
    CHECK(deniedResults == 1);
    CHECK(transitions == (std::vector<bool>{true, false, true, false}));

    // Waiting for an unknown ticket fails closed.
    CHECK(q.wait("missing", {}) == ApprovalDecision::Expired);
}

static void testApprovalQueueTimeoutAndLimits() {
    std::vector<bool> transitions;
    ApprovalQueue q(80);
    q.setPendingChangedCallback([&](bool pending) { transitions.push_back(pending); });
    std::string a, b, c;
    CHECK(q.enqueue("1", "", false, a));
    CHECK(q.enqueue("2", "", true, b));
    CHECK(!q.enqueue("3", "", false, c)); // at most two prompts wait at once
    CHECK(q.pendingCount() == 2);
    CHECK(q.current() && q.current()->id == a); // oldest first

    const auto started = Clock::now();
    CHECK(q.wait(a, {}) == ApprovalDecision::Expired);
    CHECK(Clock::now() - started >= std::chrono::milliseconds(70));
    CHECK(Clock::now() - started < std::chrono::seconds(3));
    CHECK(q.current() && q.current()->id == b);
    CHECK(transitions == std::vector<bool>{true}); // one prompt still pending

    // Shutdown abort resolves immediately and fails closed.
    CHECK(q.wait(b, [] { return true; }) == ApprovalDecision::Expired);
    CHECK(q.pendingCount() == 0);
    CHECK(transitions == (std::vector<bool>{true, false}));

    // cancelAll releases every waiter as Expired and reports the end of the pending state once.
    CHECK(q.enqueue("1", "", false, a));
    CHECK(q.enqueue("2", "", false, b));
    std::atomic_int expired = 0;
    std::thread w1([&] { expired += q.wait(a, {}) == ApprovalDecision::Expired ? 1 : 0; });
    std::thread w2([&] { expired += q.wait(b, {}) == ApprovalDecision::Expired ? 1 : 0; });
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
    q.cancelAll();
    w1.join();
    w2.join();
    CHECK(expired == 2);
    CHECK(q.pendingCount() == 0);
    CHECK(transitions == (std::vector<bool>{true, false, true, false}));

    // Installing the callback while a request is already pending reports the pending state.
    ApprovalQueue late;
    std::string id;
    CHECK(late.enqueue("9", "", false, id));
    std::vector<bool> lateTransitions;
    late.setPendingChangedCallback([&](bool pending) { lateTransitions.push_back(pending); });
    CHECK(lateTransitions == std::vector<bool>{true});
    CHECK(late.decide(id, false));
    CHECK(lateTransitions == (std::vector<bool>{true, false}));
}

static void testLockOnEndTracker() {
    LockOnEndTracker t;
    t.setGrace(std::chrono::milliseconds(100));
    auto now = Clock::now();
    // Disabled: never locks, even after control.
    for (int i = 0; i < 6; ++i)
        CHECK(!t.tick(false, i < 2, i < 3, now + std::chrono::milliseconds(i * 60)));
    CHECK(!t.armed());

    // Establishing never locks; ending control arms the lock after the grace period, exactly once.
    LockOnEndTracker on;
    on.setGrace(std::chrono::milliseconds(100));
    CHECK(!on.tick(true, true, true, now));                       // controller connects
    CHECK(!on.tick(true, true, true, now + std::chrono::milliseconds(10)));
    CHECK(!on.tick(true, false, false, now + std::chrono::milliseconds(20))); // controller ends: armed
    CHECK(on.armed());
    CHECK(!on.tick(true, false, false, now + std::chrono::milliseconds(90)));
    CHECK(on.tick(true, false, false, now + std::chrono::milliseconds(130)));
    CHECK(!on.armed());
    CHECK(!on.tick(true, false, false, now + std::chrono::milliseconds(400)));
    CHECK(!on.tick(true, false, false, now + std::chrono::milliseconds(500))); // no re-fire while idle

    // A simultaneous viewer is not disrupted: the lock waits until every connected session has ended.
    LockOnEndTracker viewer;
    viewer.setGrace(std::chrono::milliseconds(50));
    CHECK(!viewer.tick(true, true, true, now));    // controller + viewer connected
    CHECK(!viewer.tick(true, false, true, now + std::chrono::milliseconds(10))); // controller ends
    CHECK(!viewer.armed());
    CHECK(!viewer.tick(true, false, true, now + std::chrono::milliseconds(500)));
    CHECK(!viewer.armed());
    CHECK(!viewer.tick(true, false, false, now + std::chrono::milliseconds(600))); // viewer ends: armed
    CHECK(viewer.armed());
    CHECK(viewer.tick(true, false, false, now + std::chrono::milliseconds(700)));

    // View-only sessions never arm the lock.
    LockOnEndTracker readOnly;
    readOnly.setGrace(std::chrono::milliseconds(50));
    CHECK(!readOnly.tick(true, false, true, now));
    CHECK(!readOnly.tick(true, false, false, now + std::chrono::milliseconds(10)));
    CHECK(!readOnly.armed());
    CHECK(!readOnly.tick(true, false, false, now + std::chrono::milliseconds(500)));

    // A reconnect during the grace period cancels the lock; the later end re-arms it.
    LockOnEndTracker reconnect;
    reconnect.setGrace(std::chrono::milliseconds(100));
    CHECK(!reconnect.tick(true, true, true, now));
    CHECK(!reconnect.tick(true, false, false, now + std::chrono::milliseconds(10)));
    CHECK(reconnect.armed());
    CHECK(!reconnect.tick(true, true, true, now + std::chrono::milliseconds(50))); // reconnect cancels
    CHECK(!reconnect.armed());
    CHECK(!reconnect.tick(true, false, false, now + std::chrono::milliseconds(200)));
    CHECK(reconnect.armed());
    CHECK(reconnect.tick(true, false, false, now + std::chrono::milliseconds(400)));
}

static void testActivityFeed() {
    ActivityFeed feed;
    const auto v = feed.version();
    CHECK(feed.wait(v, std::chrono::milliseconds(20)) == v); // nothing changed: waits out the timeout
    feed.bump();
    const auto bumped = feed.version();
    CHECK(bumped != v);
    CHECK(feed.wait(v, std::chrono::seconds(5)) == bumped); // wakes immediately
    std::thread later([&] {
        std::this_thread::sleep_for(std::chrono::milliseconds(30));
        feed.bump();
    });
    const auto woken = feed.wait(bumped, std::chrono::seconds(5));
    later.join();
    CHECK(woken == bumped + 1);
}

int main() {
    testModesAndCredentials();
    testApprovalQueueDecisions();
    testApprovalQueueTimeoutAndLimits();
    testLockOnEndTracker();
    testActivityFeed();
    std::printf("test_session_policy: %d checks passed\n", g_checks);
    return 0;
}
