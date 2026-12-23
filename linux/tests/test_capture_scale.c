#include "../src/capture/tr_capture_scale.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>

static int g_checks = 0;

#define CHECK(cond)                                                                      \
    do {                                                                                 \
        ++g_checks;                                                                      \
        if (!(cond)) {                                                                   \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);              \
            exit(1);                                                                     \
        }                                                                                \
    } while (0)

/* Mirrors Hyprland Monitor::cleanScale (src/output/MonitorScale.cpp): the requested scale
 * is honoured when pixel / scale is integral, otherwise the 1/120-snapped scale when that
 * yields an integral logical size; anything else is auto-adjusted by the compositor. */
static bool hyprland_honours(int percent, int pixel) {
    const double requested = (double)percent / 100.0;
    double logical = (double)pixel / requested;
    if (logical == round(logical)) return true;
    const double snapped = round(requested * 120.0) / 120.0;
    logical = (double)pixel / snapped;
    return logical == round(logical);
}

static bool list_has(const int *list, int n, int value) {
    for (int i = 0; i < n; ++i) {
        if (list[i] == value) return true;
    }
    return false;
}

int main(void) {
    /* Compositor scale -> percentage (exact for the standard multiples of 0.25). */
    CHECK(tr_capture_scale_to_percent(1.0f) == 100);
    CHECK(tr_capture_scale_to_percent(1.25f) == 125);
    CHECK(tr_capture_scale_to_percent(1.5f) == 150);
    CHECK(tr_capture_scale_to_percent(1.75f) == 175);
    CHECK(tr_capture_scale_to_percent(2.0f) == 200);
    CHECK(tr_capture_scale_to_percent(2.25f) == 225);
    CHECK(tr_capture_scale_to_percent(2.5f) == 250);
    CHECK(tr_capture_scale_to_percent(3.0f) == 300);
    /* Hyprland's auto-adjusted nearest clean divisor reads as an informational percentage. */
    CHECK(tr_capture_scale_to_percent(1.6666667f) == 167);
    /* Unknown / degenerate scales never surface as a percentage below 100 or above 300. */
    CHECK(tr_capture_scale_to_percent(0.0f) == 100);
    CHECK(tr_capture_scale_to_percent(-2.0f) == 100);
    CHECK(tr_capture_scale_to_percent(NAN) == 100);
    CHECK(tr_capture_scale_to_percent(0.5f) == 100);
    CHECK(tr_capture_scale_to_percent(4.0f) == 300);

    /* Only the standard candidates are accepted from clients. */
    CHECK(tr_capture_scale_percent_is_candidate(100));
    CHECK(tr_capture_scale_percent_is_candidate(175));
    CHECK(tr_capture_scale_percent_is_candidate(300));
    CHECK(!tr_capture_scale_percent_is_candidate(99));
    CHECK(!tr_capture_scale_percent_is_candidate(110));
    CHECK(!tr_capture_scale_percent_is_candidate(0));
    CHECK(!tr_capture_scale_percent_is_candidate(301));

    /* 1920x1080: 175% and 225% do not yield an integral logical size. */
    CHECK(tr_capture_scale_percent_fits(100, 1920, 1080));
    CHECK(tr_capture_scale_percent_fits(125, 1920, 1080));
    CHECK(tr_capture_scale_percent_fits(150, 1920, 1080));
    CHECK(!tr_capture_scale_percent_fits(175, 1920, 1080));
    CHECK(tr_capture_scale_percent_fits(200, 1920, 1080));
    CHECK(!tr_capture_scale_percent_fits(225, 1920, 1080));
    CHECK(tr_capture_scale_percent_fits(250, 1920, 1080));
    CHECK(tr_capture_scale_percent_fits(300, 1920, 1080));
    /* 2560x1440: 150% (1706.67 wide) and 300% (853.33) are not integral. */
    CHECK(tr_capture_scale_percent_fits(125, 2560, 1440));
    CHECK(!tr_capture_scale_percent_fits(150, 2560, 1440));
    CHECK(tr_capture_scale_percent_fits(200, 2560, 1440));
    CHECK(tr_capture_scale_percent_fits(250, 2560, 1440));
    CHECK(!tr_capture_scale_percent_fits(300, 2560, 1440));
    /* 3840x2160: every 16:9 step except 175% and 225%. */
    CHECK(tr_capture_scale_percent_fits(150, 3840, 2160));
    CHECK(tr_capture_scale_percent_fits(300, 3840, 2160));
    CHECK(!tr_capture_scale_percent_fits(175, 3840, 2160));
    CHECK(!tr_capture_scale_percent_fits(225, 3840, 2160));
    /* 2560x1600 (16:10): 150% gives 1706.67 wide. */
    CHECK(!tr_capture_scale_percent_fits(150, 2560, 1600));
    CHECK(tr_capture_scale_percent_fits(125, 2560, 1600));
    CHECK(tr_capture_scale_percent_fits(250, 2560, 1600));
    /* 1366x768 (even but not a multiple of 3 or 5): only 100% and 200% (683x384). */
    CHECK(tr_capture_scale_percent_fits(100, 1366, 768));
    CHECK(tr_capture_scale_percent_fits(200, 1366, 768));
    CHECK(!tr_capture_scale_percent_fits(125, 1366, 768));
    CHECK(!tr_capture_scale_percent_fits(150, 1366, 768));
    CHECK(!tr_capture_scale_percent_fits(250, 1366, 768));
    CHECK(!tr_capture_scale_percent_fits(300, 1366, 768));
    /* 3360x1890 (1920x1080 logical @ 175%): every candidate but 225% fits. */
    CHECK(tr_capture_scale_percent_fits(175, 3360, 1890));
    CHECK(tr_capture_scale_percent_fits(150, 3360, 1890));
    CHECK(tr_capture_scale_percent_fits(300, 3360, 1890));
    CHECK(!tr_capture_scale_percent_fits(225, 3360, 1890));
    /* Unknown sizes and out-of-range percentages never fit. */
    CHECK(!tr_capture_scale_percent_fits(100, 0, 0));
    CHECK(!tr_capture_scale_percent_fits(100, 1920, 0));
    CHECK(!tr_capture_scale_percent_fits(50, 1920, 1080));
    CHECK(!tr_capture_scale_percent_fits(400, 1920, 1080));

    /* The integer rule must agree with Hyprland's own cleanScale for every candidate. */
    for (int c = 0; c < TR_SCALE_PERCENT_CANDIDATE_COUNT; ++c) {
        const int p = TR_SCALE_PERCENT_CANDIDATES[c];
        for (int w = 640; w <= 7680; ++w) {
            const bool ours = (((int64_t)w * 100) % p) == 0;
            const bool theirs = hyprland_honours(p, w);
            CHECK(ours == theirs);
            CHECK(tr_capture_scale_percent_fits(p, w, 1080) == (ours && hyprland_honours(p, 1080)));
        }
    }

    /* Advertised lists: ascending standard candidates that fit the current pixel size. */
    int scales[TR_SCALE_PERCENT_CANDIDATE_COUNT];
    int n = tr_capture_supported_scale_percents(1920, 1080, scales, TR_SCALE_PERCENT_CANDIDATE_COUNT);
    CHECK(n == 6);
    CHECK(scales[0] == 100 && scales[1] == 125 && scales[2] == 150);
    CHECK(scales[3] == 200 && scales[4] == 250 && scales[5] == 300);
    CHECK(!list_has(scales, n, 175) && !list_has(scales, n, 225));

    n = tr_capture_supported_scale_percents(1366, 768, scales, TR_SCALE_PERCENT_CANDIDATE_COUNT);
    CHECK(n == 2 && scales[0] == 100 && scales[1] == 200);

    n = tr_capture_supported_scale_percents(3360, 1890, scales, TR_SCALE_PERCENT_CANDIDATE_COUNT);
    CHECK(n == 7 && list_has(scales, n, 175) && !list_has(scales, n, 225));

    /* A bounded output buffer only receives the lowest fitting candidates. */
    n = tr_capture_supported_scale_percents(1920, 1080, scales, 2);
    CHECK(n == 2 && scales[0] == 100 && scales[1] == 125);

    CHECK(tr_capture_supported_scale_percents(0, 1080, scales, TR_SCALE_PERCENT_CANDIDATE_COUNT) == 0);
    CHECK(tr_capture_supported_scale_percents(1920, 1080, scales, 0) == 0);
    CHECK(tr_capture_supported_scale_percents(1920, 1080, NULL, 4) == 0);

    /* Logical sizes that map to whole even pixels at a given scale. */
    CHECK(tr_capture_scale_logical_multiple(100) == 2);
    CHECK(tr_capture_scale_logical_multiple(125) == 8);
    CHECK(tr_capture_scale_logical_multiple(150) == 4);
    CHECK(tr_capture_scale_logical_multiple(175) == 8);
    CHECK(tr_capture_scale_logical_multiple(200) == 1);
    CHECK(tr_capture_scale_logical_multiple(225) == 8);
    CHECK(tr_capture_scale_logical_multiple(250) == 4);
    CHECK(tr_capture_scale_logical_multiple(300) == 2);
    CHECK(tr_capture_scale_logical_multiple(50) == 0);
    CHECK(tr_capture_scale_logical_multiple(400) == 0);

    CHECK(tr_capture_scale_pixel_size(1920, 100) == 1920);
    CHECK(tr_capture_scale_pixel_size(1921, 100) == 0);   /* odd pixel width */
    CHECK(tr_capture_scale_pixel_size(1920, 125) == 2400);
    CHECK(tr_capture_scale_pixel_size(1728, 125) == 2160);
    CHECK(tr_capture_scale_pixel_size(1117, 125) == 0);
    CHECK(tr_capture_scale_pixel_size(1920, 150) == 2880);
    CHECK(tr_capture_scale_pixel_size(1366, 150) == 0);
    CHECK(tr_capture_scale_pixel_size(1368, 150) == 2052);
    CHECK(tr_capture_scale_pixel_size(1920, 175) == 3360);
    CHECK(tr_capture_scale_pixel_size(1080, 175) == 1890);
    CHECK(tr_capture_scale_pixel_size(1365, 200) == 2730);
    CHECK(tr_capture_scale_pixel_size(1920, 225) == 4320);
    CHECK(tr_capture_scale_pixel_size(1080, 225) == 2430);
    CHECK(tr_capture_scale_pixel_size(1920, 250) == 4800);
    CHECK(tr_capture_scale_pixel_size(1920, 300) == 5760);
    CHECK(tr_capture_scale_pixel_size(0, 100) == 0);
    CHECK(tr_capture_scale_pixel_size(-5, 100) == 0);
    CHECK(tr_capture_scale_pixel_size(1920, 50) == 0);
    CHECK(tr_capture_scale_pixel_size(1920, 400) == 0);

    /* Every representable logical size yields even pixels that Hyprland honours exactly. */
    for (int c = 0; c < TR_SCALE_PERCENT_CANDIDATE_COUNT; ++c) {
        const int p = TR_SCALE_PERCENT_CANDIDATES[c];
        const int mult = tr_capture_scale_logical_multiple(p);
        for (int logical = mult; logical <= 7680; logical += mult) {
            const int pixel = tr_capture_scale_pixel_size(logical, p);
            CHECK(pixel > 0 && (pixel & 1) == 0);
            CHECK((int64_t)pixel * 100 / p == logical);
            CHECK(tr_capture_scale_percent_fits(p, pixel, pixel));
        }
    }

    printf("test_capture_scale (linux): %d checks passed\n", g_checks);
    return 0;
}
