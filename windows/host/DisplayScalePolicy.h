#pragma once

#include <cstddef>
#include <cstdint>

// Pure arithmetic for Windows per-monitor DPI scaling: the OS "Scale" percentage (100%, 150%, ...)
// that changes desktop DPI, not a viewer zoom.
//
// Windows exposes the scale through undocumented DisplayConfig device-info types -3 (get) and -4
// (set). A monitor's offered scales are reported as indices relative to its recommended scale, and
// the percentages themselves come from a fixed table. Everything here is platform independent so
// the arithmetic can be unit tested anywhere.
namespace tv::modes::scale {

// Percentages Windows indexes by position; this is the list its Settings app offers.
constexpr int kScaleTable[] = {100, 125, 150, 175, 200, 225, 250, 300, 350, 400, 450, 500};
constexpr int kScaleCount = static_cast<int>(sizeof(kScaleTable) / sizeof(kScaleTable[0]));
// Returned by relFor() when the percentage is not one Windows can select.
constexpr int kNoScale = -1000;

// Relative indices are anchored at the recommended scale, which sits at -minRel, so index `rel`
// selects table[rel - minRel] and 100% is always the smallest value offered.
constexpr int tableIndex(int rel, int minRel) { return rel - minRel; }
constexpr bool inRange(int rel, int minRel, int maxRel) { return minRel <= rel && rel <= maxRel; }

// Percentage for a relative index, or 0 when it falls outside the table.
constexpr int percentAt(int rel, int minRel) {
    const int index = tableIndex(rel, minRel);
    return index >= 0 && index < kScaleCount ? kScaleTable[index] : 0;
}

constexpr bool isScale(int percent) {
    for (int i = 0; i < kScaleCount; ++i) {
        if (kScaleTable[i] == percent) return true;
    }
    return false;
}

// Relative index that selects `percent` on a display with this minimum, or kNoScale. The result is
// only settable when inRange() accepts it for the display's reported range.
constexpr int relFor(int percent, int minRel) {
    for (int i = 0; i < kScaleCount; ++i) {
        if (kScaleTable[i] == percent) return i + minRel;
    }
    return kNoScale;
}

} // namespace tv::modes::scale
