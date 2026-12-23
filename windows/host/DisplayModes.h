#pragma once
#include "media/Desktop.h"
#include "Json.h"

namespace tv::modes {
// Display row shared by status and mode responses; carries the optional "scalePercent" (active OS
// scale) and "scales" (offered percentages) fields, both left out when Windows reports no range.
void writeRow(MutJsonVal out, const Display& display);
bool writeChoices(MutJsonVal outArr, const Display& display, std::string* err = nullptr);
bool change(const Display& display, int width, int height, std::string* err = nullptr);
// Changes the OS DPI scale (a percentage from the Windows scale table) of one monitor through
// DisplayConfig. Fails with an empty error when the monitor cannot be scaled that way, and with a
// message for fixable problems.
bool changeScale(const Display& display, int scalePercent, std::string* err = nullptr);
bool restore(const Display& display);
}
