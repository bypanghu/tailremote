#pragma once

// Geometry of the floating remote-sessions overlay (PanelSessions.cpp) in dip, before px() scaling.
// Pure helpers so the collapse / expand sizing and hit-testing can be unit tested without a window.

#include <algorithm>

namespace panel_ui::overlay {

constexpr int kWidth = 320;       // expanded card width
constexpr int kHeaderH = 40;      // title strip (drag handle) height
constexpr int kRowH = 46;
constexpr int kPad = 12;
constexpr int kMaxRows = 8;       // matches the host session limit
constexpr int kMargin = 16;       // distance from the work-area corner
constexpr int kCollapsedH = 36;   // collapsed pill: brand icon + session count
constexpr int kCollapsedIcon = 18;
constexpr int kCollapsedPadX = 10;
constexpr int kCollapsedGap = 6;
constexpr int kDigitW = 8;        // conservative width of one count digit
constexpr int kChevron = 22;      // collapse chevron button in the header
constexpr int kChevronInset = 10;

struct Rect { int x = 0, y = 0, w = 0, h = 0; };
struct Size { int w = 0, h = 0; };
inline bool operator==(const Rect &a, const Rect &b) { return a.x == b.x && a.y == b.y && a.w == b.w && a.h == b.h; }
inline bool operator==(const Size &a, const Size &b) { return a.w == b.w && a.h == b.h; }

/// Height of the session rows, including the "+N more" row once the list overflows.
inline int rowsHeight(int sessionCount) {
    const int shown = std::clamp(sessionCount, 0, kMaxRows);
    return shown * kRowH + (sessionCount > kMaxRows ? kRowH : 0);
}

/// Width of the collapsed pill for a session count (one to three digits).
inline int collapsedWidth(int sessionCount) {
    int digits = 1;
    for (int n = std::max(sessionCount, 1); n >= 10 && digits < 3; n /= 10) ++digits;
    return 2 * kCollapsedPadX + kCollapsedIcon + kCollapsedGap + digits * kDigitW;
}

inline Size sizeFor(bool collapsed, int sessionCount) {
    if (collapsed) return {collapsedWidth(sessionCount), kCollapsedH};
    return {kWidth, kHeaderH + rowsHeight(sessionCount) + kPad};
}

/// Collapse chevron in client coordinates; empty while collapsed.
inline Rect chevronRect(bool collapsed, int clientW) {
    if (collapsed || clientW < kChevronInset + kChevron) return {};
    return {clientW - kChevronInset - kChevron, (kHeaderH - kChevron) / 2, kChevron, kChevron};
}

enum class Hit { None, Chevron, Pill };

/// What a client point hits: the whole pill while collapsed, only the chevron while expanded.
inline Hit hitTest(bool collapsed, int x, int y, int clientW, int clientH) {
    if (x < 0 || y < 0 || x >= clientW || y >= clientH) return Hit::None;
    if (collapsed) return Hit::Pill;
    const Rect c = chevronRect(false, clientW);
    if (x >= c.x && x < c.x + c.w && y >= c.y && y < c.y + c.h) return Hit::Chevron;
    return Hit::None;
}

/// Right edge of the overlay stays put when the user collapses / expands or the row count changes,
/// so the pill keeps the corner the card was dragged to.
inline int leftForRightEdge(int rightEdge, int width, int workLeft, int workRight) {
    return std::clamp(rightEdge - width, workLeft, std::max(workLeft, workRight - width));
}

} // namespace panel_ui::overlay
