#include "../panel/SessionsOverlayLayout.h"

#include <cstdio>
#include <cstdlib>

using namespace panel_ui::overlay;

static int g_checks = 0;

#define CHECK(cond)                                                                      \
    do {                                                                                 \
        ++g_checks;                                                                      \
        if (!(cond)) {                                                                   \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);         \
            std::exit(1);                                                                \
        }                                                                                \
    } while (0)

static void testExpandedSizeMatchesTheCard() {
    CHECK(rowsHeight(0) == 0);
    CHECK(rowsHeight(1) == kRowH);
    CHECK(rowsHeight(kMaxRows) == kMaxRows * kRowH);
    CHECK(rowsHeight(kMaxRows + 1) == kMaxRows * kRowH + kRowH); // "+N more" row
    CHECK(rowsHeight(50) == kMaxRows * kRowH + kRowH);
    CHECK((sizeFor(false, 1) == Size{kWidth, kHeaderH + kRowH + kPad}));
    CHECK((sizeFor(false, kMaxRows + 2) == Size{kWidth, kHeaderH + (kMaxRows + 1) * kRowH + kPad}));
}

static void testCollapsedPillIsTinyAndCountsDigits() {
    const Size one = sizeFor(true, 1);
    CHECK(one.h == kCollapsedH);
    CHECK(one.w == 2 * kCollapsedPadX + kCollapsedIcon + kCollapsedGap + kDigitW);
    CHECK(one.w < kWidth / 3);
    CHECK(one.h < kHeaderH);
    CHECK(sizeFor(true, 0).w == one.w); // never narrower than a single digit
    CHECK(sizeFor(true, 9).w == one.w);
    CHECK(sizeFor(true, 10).w == one.w + kDigitW);
    CHECK(sizeFor(true, 99).w == one.w + kDigitW);
    CHECK(sizeFor(true, 100).w == one.w + 2 * kDigitW);
    CHECK(sizeFor(true, 1000).w == one.w + 2 * kDigitW); // capped at three digits
    CHECK(sizeFor(true, 5).h == kCollapsedH);
}

static void testChevronHitBox() {
    const Rect c = chevronRect(false, kWidth);
    CHECK((c == Rect{kWidth - kChevronInset - kChevron, (kHeaderH - kChevron) / 2, kChevron, kChevron}));
    CHECK(c.y >= 0 && c.y + c.h <= kHeaderH);
    CHECK((chevronRect(true, kWidth) == Rect{}));
    CHECK((chevronRect(false, 10) == Rect{})); // too narrow: no button rather than a clipped one

    CHECK(hitTest(false, c.x, c.y, kWidth, 100) == Hit::Chevron);
    CHECK(hitTest(false, c.x + c.w - 1, c.y + c.h - 1, kWidth, 100) == Hit::Chevron);
    // The chevron's right edge and the strip left of it are not the button.
    CHECK(hitTest(false, c.x + c.w, c.y + 2, kWidth, 100) == Hit::None);
    CHECK(hitTest(false, c.x - 1, c.y + 2, kWidth, 100) == Hit::None);
    CHECK(hitTest(false, c.x + 2, c.y - 1, kWidth, 100) == Hit::None);
    CHECK(hitTest(false, 16, 12, kWidth, 100) == Hit::None); // title strip drags, not a button
    CHECK(hitTest(false, 100, kHeaderH + 10, kWidth, 100) == Hit::None); // session rows
    CHECK(hitTest(false, -1, 5, kWidth, 100) == Hit::None);
    CHECK(hitTest(false, kWidth, 5, kWidth, 100) == Hit::None);
}

static void testCollapsedPillIsOneButton() {
    const Size s = sizeFor(true, 3);
    CHECK(hitTest(true, 0, 0, s.w, s.h) == Hit::Pill);
    CHECK(hitTest(true, s.w - 1, s.h - 1, s.w, s.h) == Hit::Pill);
    CHECK(hitTest(true, s.w / 2, s.h / 2, s.w, s.h) == Hit::Pill);
    CHECK(hitTest(true, s.w, 2, s.w, s.h) == Hit::None);
    CHECK(hitTest(true, 2, -1, s.w, s.h) == Hit::None);
    CHECK(hitTest(true, 2, s.h, s.w, s.h) == Hit::None);
}

static void testRightEdgeStaysPutAcrossToggle() {
    // Card dragged to right edge 900 inside a 1280-wide work area: collapsing keeps the right edge, so the
    // pill sits in the corner the card was in; expanding restores the card's position.
    const int rightEdge = 900;
    const int expandedLeft = leftForRightEdge(rightEdge, sizeFor(false, 2).w, 0, 1280);
    const int pillLeft = leftForRightEdge(rightEdge, sizeFor(true, 2).w, 0, 1280);
    CHECK(expandedLeft + sizeFor(false, 2).w == rightEdge);
    CHECK(pillLeft + sizeFor(true, 2).w == rightEdge);
    CHECK(pillLeft > expandedLeft);
    // Clamped into the work area when the card was dragged past the edge or the screen shrank.
    CHECK(leftForRightEdge(rightEdge, sizeFor(false, 2).w, 0, 600) == 600 - sizeFor(false, 2).w);
    CHECK(leftForRightEdge(10, sizeFor(true, 1).w, 0, 1280) == 0);
}

int main() {
    testExpandedSizeMatchesTheCard();
    testCollapsedPillIsTinyAndCountsDigits();
    testChevronHitBox();
    testCollapsedPillIsOneButton();
    testRightEdgeStaysPutAcrossToggle();
    std::printf("test_sessions_overlay_layout: %d checks passed\n", g_checks);
    return 0;
}
