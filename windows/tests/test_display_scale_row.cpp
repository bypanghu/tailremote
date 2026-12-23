// Exercises the display row JSON that status and POST /mode responses carry. The scale fields are
// optional: absent when Windows reports no scale range for the source, and coherent with the
// scale table whenever they are present.
#include "DisplayModes.h"
#include "DisplayScalePolicy.h"

#include <cstdio>
#include <cstdlib>
#include <string>

using namespace tv;

static int g_checks = 0;

#define CHECK(cond)                                                              \
    do {                                                                         \
        ++g_checks;                                                              \
        if (!(cond)) {                                                           \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond); \
            std::exit(1);                                                        \
        }                                                                        \
    } while (0)

// A display name no adapter uses, so the source lookup misses cleanly and nothing is mutated.
static Display synthetic(UINT dpi, long w, long h) {
    Display d;
    d.id = "DISPLAY9";
    d.name = L"\\\\.\\DISPLAY9";
    d.bounds = RECT{0, 0, w, h};
    d.dpi = dpi;
    return d;
}

static JsonDoc rowOf(const Display& d) {
    auto doc = MutJsonDoc::object();
    modes::writeRow(doc.root(), d);
    return JsonDoc::parse(doc.dump());
}

static void testUnknownSourceOmitsScaleFields() {
    const auto doc = rowOf(synthetic(144, 1920, 1080));
    const auto row = doc.root();
    CHECK(row.i32("pixelWidth") == 1920 && row.i32("pixelHeight") == 1080);
    CHECK(row.i32("width") == 1280 && row.i32("height") == 720);
    CHECK(!row.boolean("canRestore", true));
    // No trustworthy range: the fields are left out rather than claiming a default.
    CHECK(!row.contains("scalePercent"));
    CHECK(!row.contains("scales"));
}

static void testRealDisplaysReportCoherentScale() {
    int reported = 0;
    for (const auto& d : tv::displays()) {
        const auto doc = rowOf(d);
        const auto row = doc.root();
        if (!row.contains("scalePercent")) {
            // Unsupported here is fine, but then the list must be gone too.
            CHECK(!row.contains("scales"));
            continue;
        }
        ++reported;
        const int percent = row.i32("scalePercent");
        CHECK(modes::scale::isScale(percent));
        const auto scales = row.get("scales");
        CHECK(scales.isArray() && scales.size() >= 1);
        int previous = 0, first = 0;
        bool hasCurrent = false;
        scales.forEachArray([&](JsonVal v) {
            const int p = v.i32();
            CHECK(modes::scale::isScale(p));
            CHECK(p > previous);  // strictly ascending, no duplicates
            if (!first) first = p;
            previous = p;
            hasCurrent = hasCurrent || p == percent;
        });
        CHECK(first == 100);    // the smallest offered value is always 100%
        CHECK(hasCurrent);      // the active scale is one of the offered ones
        // Logical size follows the reported DPI the same way the scale does.
        const int w = d.bounds.right - d.bounds.left;
        CHECK(row.i32("width") == MulDiv(w, 96, d.dpi ? d.dpi : 96));
    }
    std::printf("test_display_scale_row: %d display(s) reported a scale range\n", reported);
}

int main() {
    testUnknownSourceOmitsScaleFields();
    testRealDisplaysReportCoherentScale();
    std::printf("test_display_scale_row: %d checks passed\n", g_checks);
    return 0;
}
