#pragma once
#include "Json.h"
#include <optional>
#include <string>
#include <vector>

namespace tv::cli {
int fail(const std::string& msg);
std::optional<JsonDoc> fetchStatus();
int emitStatus(const JsonDoc& statusDoc, bool includePeers);
int runStatus();
int runStart();
int runStop();

// Direct Network as reported by the local host (/api/status is a local call, so share links are included).
// `urls` carry the generated code, or are credential-free base URLs when a fixed key is active; the key
// itself is never part of the status payload and must never be printed.
struct DirectSummary {
    bool enabled = false;
    bool ready = false;
    bool fixedKey = false;
    int port = 7444;
    std::string error;
    std::vector<std::string> urls;
};
DirectSummary readDirectSummary(const JsonDoc& statusDoc);

// Share profile the user picked in the desktop panel (registry value written by the Win32 panel), if any.
enum class ShareProfile { None, Tailscale, Direct };
ShareProfile selectedShareProfile();
} // namespace tv::cli
