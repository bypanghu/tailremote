#pragma once

#include <math.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* Virtual display scaling on Hyprland.
 *
 * Hyprland (>= 0.47, Monitor::cleanScale) only honours a monitor scale when
 * pixel / scale is an integral logical size on both axes. Any other scale is
 * silently auto-adjusted to the nearest 1/120 step that is integral (with a
 * notification on the host) or falls back to the default scale. To never claim
 * a scale the compositor will not apply as requested, the host only offers the
 * standard candidates below that fit the display's current pixel size. */
#define TR_SCALE_PERCENT_MIN 100
#define TR_SCALE_PERCENT_MAX 300

static const int TR_SCALE_PERCENT_CANDIDATES[] = {100, 125, 150, 175, 200, 225, 250, 300};
#define TR_SCALE_PERCENT_CANDIDATE_COUNT \
    ((int)(sizeof(TR_SCALE_PERCENT_CANDIDATES) / sizeof(TR_SCALE_PERCENT_CANDIDATES[0])))

static inline int tr_capture_scale_gcd(int a, int b) {
    while (b != 0) {
        int t = a % b;
        a = b;
        b = t;
    }
    return a < 0 ? -a : a;
}

/* Compositor scale (1.5f) -> percentage (150). Non-finite or <= 0 scales read as 100. */
static inline int tr_capture_scale_to_percent(float scale) {
    if (!isfinite(scale) || scale <= 0.05f) return TR_SCALE_PERCENT_MIN;
    int percent = (int)lroundf(scale * 100.0f);
    if (percent < TR_SCALE_PERCENT_MIN) percent = TR_SCALE_PERCENT_MIN;
    if (percent > TR_SCALE_PERCENT_MAX) percent = TR_SCALE_PERCENT_MAX;
    return percent;
}

static inline bool tr_capture_scale_percent_is_candidate(int percent) {
    for (int i = 0; i < TR_SCALE_PERCENT_CANDIDATE_COUNT; ++i) {
        if (TR_SCALE_PERCENT_CANDIDATES[i] == percent) return true;
    }
    return false;
}

/* True when Hyprland applies `percent` to a pixel_w x pixel_h output exactly
 * (pixel * 100 / percent is integral on both axes), i.e. without auto-adjusting. */
static inline bool tr_capture_scale_percent_fits(int percent, int pixel_w, int pixel_h) {
    if (percent < TR_SCALE_PERCENT_MIN || percent > TR_SCALE_PERCENT_MAX) return false;
    if (pixel_w <= 0 || pixel_h <= 0) return false;
    return ((int64_t)pixel_w * 100) % percent == 0 && ((int64_t)pixel_h * 100) % percent == 0;
}

/* Ascending standard candidates that fit pixel_w x pixel_h; 100 is always first for a
 * known size. Returns the count written to out (<= max_out), 0 for unknown sizes. */
static inline int tr_capture_supported_scale_percents(int pixel_w, int pixel_h,
                                                      int *out, int max_out) {
    if (!out || max_out <= 0 || pixel_w <= 0 || pixel_h <= 0) return 0;
    int n = 0;
    for (int i = 0; i < TR_SCALE_PERCENT_CANDIDATE_COUNT && n < max_out; ++i) {
        int p = TR_SCALE_PERCENT_CANDIDATES[i];
        if (tr_capture_scale_percent_fits(p, pixel_w, pixel_h)) out[n++] = p;
    }
    return n;
}

/* Logical dimensions that produce whole, even pixels at `percent` are multiples of this
 * (e.g. 4 at 150%: 1368 x 768 -> 2052 x 1152; 1366 x 768 cannot be represented). */
static inline int tr_capture_scale_logical_multiple(int percent) {
    if (percent < TR_SCALE_PERCENT_MIN || percent > TR_SCALE_PERCENT_MAX) return 0;
    return 200 / tr_capture_scale_gcd(percent, 200);
}

/* Exact pixel size for a logical size at `percent`, or 0 when it is not a whole even
 * number of pixels (callers reject instead of distorting the requested logical size). */
static inline int tr_capture_scale_pixel_size(int logical, int percent) {
    if (logical <= 0 || percent < TR_SCALE_PERCENT_MIN || percent > TR_SCALE_PERCENT_MAX) return 0;
    int64_t num = (int64_t)logical * percent;
    if (num % 200 != 0) return 0;
    int64_t pixel = num / 100;
    if (pixel <= 0 || pixel > INT32_MAX || (pixel & 1) != 0) return 0;
    return (int)pixel;
}
