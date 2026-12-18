#pragma once
#include "SessionPolicy.h"
#include <atomic>
#include <functional>
#include <string>
namespace tv {
// Messages the host thread posts to the interactive tray window (class "TailRemoteHost", see Main.cpp) when
// it runs in the same process tree as the tray. WM_APP + 3/+4 stay clear of the tray's own WM_APP + 1/+ 2.
constexpr unsigned kTrayMsgApprovalPending = 0x8003; // WM_APP + 3: a connection is waiting for local consent
constexpr unsigned kTrayMsgLockWorkstation = 0x8004; // WM_APP + 4: remote control ended, lock the session

// Explicit fixture options are honored only by serve(test=true).
struct HostTestOptions {
    int port = 0;
    std::wstring webDirOverride;
    std::wstring transferDirectory;
    std::function<void(int)> listening;
    // Remote-session security fixture state (production loads these from settings.json instead).
    host_detail::SecuritySettings security;
    int approvalTimeoutMs = host_detail::ApprovalQueue::kDefaultTimeoutMs;
};
bool serve(bool test, std::atomic_bool& quitting, void* fixtureWindow = nullptr, const char* testOutput = nullptr,
           const HostTestOptions* options = nullptr, std::string* errOut = nullptr);
}
