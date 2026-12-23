#include "DisplayScalePolicy.h"

#include <cstdio>
#include <cstdlib>

using namespace tv::modes::scale;

static int g_checks = 0;

#define CHECK(cond)                                                              \
    do {                                                                         \
        ++g_checks;                                                              \
        if (!(cond)) {                                                           \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            std::exit(1);                                                        \
        }                                                                        \
    } while (0)

static void testTable() {
    CHECK(kScaleCount == 12);
    CHECK(kScaleTable[0] == 100 && kScaleTable[11] == 500);
    CHECK(isScale(100) && isScale(175) && isScale(500));
    CHECK(!isScale(99) && !isScale(110) && !isScale(550) && !isScale(0));
}

static void testRecommendedAnchorsIndices() {
    // 1080p: 100% is recommended (minRel 0), offered through 175%.
    CHECK(percentAt(0, 0) == 100);
    CHECK(percentAt(3, 0) == 175);
    CHECK(percentAt(4, 0) == 200);  // the table goes on; the range check is what stops here
    CHECK(relFor(150, 0) == 2);
    CHECK(inRange(relFor(150, 0), 0, 3));
    CHECK(!inRange(relFor(200, 0), 0, 3));

    // 4K: 150% is recommended (table index 2) so minRel is -2; offered through 300%.
    CHECK(percentAt(-2, -2) == 100);
    CHECK(percentAt(0, -2) == 150);
    CHECK(percentAt(5, -2) == 300);
    CHECK(percentAt(6, -2) == 350);
    CHECK(relFor(100, -2) == -2);
    CHECK(relFor(175, -2) == 1);
    CHECK(relFor(300, -2) == 5);
    CHECK(inRange(relFor(250, -2), -2, 5));
    CHECK(!inRange(relFor(350, -2), -2, 5));
    CHECK(!inRange(relFor(100, -2), 0, 5));  // 100% dropped from this monitor's list
}

static void testUnselectablePercentages() {
    // Only table entries can be addressed at all, and the sentinel never lands inside a range.
    CHECK(relFor(110, -2) == kNoScale);
    CHECK(relFor(110, 0) == kNoScale);
    CHECK(!inRange(kNoScale, -2, 5));
    CHECK(!inRange(kNoScale, 0, 11));
    CHECK(percentAt(-1, 0) == 0);      // below the smallest offered
    CHECK(percentAt(12, 0) == 0);      // past the table
    CHECK(tableIndex(-3, -3) == 0);    // the minimum always maps to the table start
}

int main() {
    testTable();
    testRecommendedAnchorsIndices();
    testUnselectablePercentages();
    std::printf("test_display_scale: %d checks passed\n", g_checks);
    return 0;
}
