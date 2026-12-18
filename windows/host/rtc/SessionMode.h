#pragma once
// Remote session capability, chosen per session at offer time and changeable through POST /api/session-mode.
// Shared by the rtc layer (input gating) and the host routes (policy), so it has no other dependencies.
namespace tv {
enum class SessionMode { View, Control };
inline constexpr const char* sessionModeName(SessionMode m) { return m == SessionMode::Control ? "control" : "view"; }
} // namespace tv
