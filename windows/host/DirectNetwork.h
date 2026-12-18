#pragma once
#include "Json.h"
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace tv {

struct DirectConfig {
    static constexpr uint16_t kDefaultPort = 7444;
    // Struct default (enabled=false) is the isolated test fixture default; loadDirectConfig() applies the
    // fresh-install default (enabled) when no explicit "directNetwork" object has been persisted.
    bool enabled = false;
    uint16_t port = kDefaultPort;
    std::string token; // Generated 6-character Crockford share code (rotated via the existing rotate semantics).
    std::string key;   // Optional user-chosen fixed key (see isValidDirectKey). Empty = generated code in use.

    bool hasKey() const { return !key.empty(); }
    // The single credential viewers must present: the fixed key when one is set, otherwise the generated code.
    const std::string& credential() const { return key.empty() ? token : key; }
};

struct DirectInterface {
    std::string name;
    std::string address;
    std::string label;
};

bool isValidDirectPort(int port);
// Fixed Direct Network key spec: 12-64 ASCII letters, digits, '_' or '-'. Case-sensitive, never URL-encoded.
bool isValidDirectKey(std::string_view key);
// A persisted generated-code token is trusted when it is usable at all: non-empty, bounded, no whitespace or
// control characters. This keeps every credential earlier versions accepted (any non-empty string) while
// failing closed on garbage. Short Crockford codes additionally get link/normalisation support.
bool isValidDirectToken(std::string_view token);
std::string generateDirectToken(std::string* err = nullptr);
bool isShortDirectToken(std::string_view token);
std::string normalizeShortDirectCandidate(std::string_view candidate);
bool directTokenMatches(std::string_view candidate, std::string_view expected);
bool constantTimeEqual(std::string_view a, std::string_view b);

// Parses the persisted "directNetwork" value. When it is missing or not an object, `freshInstall` decides:
// a fresh install (no settings document yet) starts with Direct Network enabled, while an established install
// keeps the previous default (disabled) so nothing changes under existing users. Explicit saved values are
// always retained; malformed persisted credentials fail closed (dropped so a fresh code is generated instead).
DirectConfig parseDirectConfig(JsonVal sub, bool freshInstall);
// loadDirectConfig() applies the fresh-install default only when no settings document exists at all.
DirectConfig loadDirectConfig();
bool saveDirectConfig(const DirectConfig& cfg, std::string* err = nullptr);

bool isExcludedDirectIPv4(std::string_view ip);
int directInterfaceRank(const DirectInterface& item, uint32_t ifType, bool isHardware, bool hasGateway);

std::vector<DirectInterface> listDirectInterfaces();
std::string resolveDirectHostIP(const std::string& hostHeader, const std::string& clientIP);
std::string directBaseURL(const std::string& ip, uint16_t port);
// Share / QR links for the active credential. Generated codes travel in /t/<code> links (legacy long tokens
// keep their ?token= links); a fixed key is never put in a URL, so its link is the plain base URL.
std::string directShareURL(const std::string& ip, uint16_t port, const DirectConfig& cfg);
std::string directQRURL(const std::string& ip, uint16_t port, const DirectConfig& cfg);
// Serialises Direct Network status. Generated codes (and links carrying them) are included only for local
// callers; a fixed key is never emitted, and its share links are credential-free base URLs.
void writeDirectStatus(MutJsonVal out, const DirectConfig& cfg, const std::string& error, bool includeToken);
void writeDirectStatus(MutJsonVal out, const DirectConfig& cfg, const std::string& error, bool includeToken,
                       const std::vector<DirectInterface>& ifaces);
MutJsonDoc directStatusDoc(const DirectConfig& cfg, const std::string& error, bool includeToken);

} // namespace tv
