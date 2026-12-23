#include "DisplayModes.h"
#include "DisplayScalePolicy.h"
#include "SmallContainers.h"
#include "VirtualDisplay.h"
#include <algorithm>
#include <functional>

namespace tv::modes {
namespace {
constexpr auto records = L"Software\\TailRemote\\TemporaryDisplayModes";
struct Mode {
    DWORD width, height, hz, bits, orientation, flags;
    bool operator==(const Mode&) const = default;
};
// Scale fields are OS DPI percentages recorded alongside the mode so `restore` undoes both. Zero
// marks records written before scale support, whose scale was never touched.
struct Record { Mode original, applied; int originalScale, appliedScale; };
Mode signature(const DEVMODEW& m) {
    return {m.dmPelsWidth, m.dmPelsHeight, m.dmDisplayFrequency, m.dmBitsPerPel, m.dmDisplayOrientation, m.dmDisplayFlags};
}
bool current(const Display& d, DEVMODEW& m, std::string* err = nullptr) {
    m = {};
    m.dmSize = sizeof(m);
    if (!EnumDisplaySettingsExW(d.name.c_str(), ENUM_CURRENT_SETTINGS, &m, 0)) {
        if (err) *err = "Display is no longer available";
        return false;
    }
    return true;
}
std::wstring identity(const Display& d) {
    DISPLAY_DEVICEW monitor{};
    monitor.cb = sizeof(monitor);
    if (!EnumDisplayDevicesW(d.name.c_str(), 0, &monitor, EDD_GET_DEVICE_INTERFACE_NAME)) return {};
    return monitor.DeviceID;
}
bool read(const std::wstring& id, Record& rec) {
    constexpr DWORD legacySize = sizeof(Mode) * 2;
    if (id.empty()) return false;
    DWORD size = sizeof(rec);
    if (RegGetValueW(HKEY_CURRENT_USER, records, id.c_str(), RRF_RT_REG_BINARY, nullptr, &rec, &size) != ERROR_SUCCESS)
        return false;
    if (size == sizeof(rec)) return true;
    if (size != legacySize) return false;
    rec.originalScale = rec.appliedScale = 0;
    return true;
}
bool save(const std::wstring& id, const Record& rec, std::string* err = nullptr) {
    if (RegSetKeyValueW(HKEY_CURRENT_USER, records, id.c_str(), REG_BINARY, &rec, sizeof(rec)) != ERROR_SUCCESS) {
        if (err) *err = "Could not save original display mode";
        return false;
    }
    return true;
}
void forget(const std::wstring& id) {
    RegDeleteKeyValueW(HKEY_CURRENT_USER, records, id.c_str());
}
template<class F> void enumerate(const Display& d, F visit) {
    DEVMODEW m{};
    m.dmSize = sizeof(m);
    for (DWORD i = 0; EnumDisplaySettingsExW(d.name.c_str(), i, &m, 0); ++i) visit(m);
}
bool compatible(const DEVMODEW& m, const DEVMODEW& active) {
    return m.dmBitsPerPel == active.dmBitsPerPel && m.dmDisplayOrientation == active.dmDisplayOrientation &&
           m.dmDisplayFlags == active.dmDisplayFlags && (m.dmDisplayFrequency == active.dmDisplayFrequency ||
           m.dmDisplayFrequency >= std::min<DWORD>(active.dmDisplayFrequency > 1 ? active.dmDisplayFrequency : 60, 60));
}
bool apply(const Display& d, DEVMODEW mode) {
    // Change only the mode, preserving the monitor's place in the extended desktop.
    mode.dmFields = DM_PELSWIDTH | DM_PELSHEIGHT | DM_DISPLAYFREQUENCY | DM_BITSPERPEL | DM_DISPLAYFLAGS;
    return ChangeDisplaySettingsExW(d.name.c_str(), &mode, nullptr, CDS_TEST, nullptr) == DISP_CHANGE_SUCCESSFUL &&
           ChangeDisplaySettingsExW(d.name.c_str(), &mode, nullptr, 0, nullptr) == DISP_CHANGE_SUCCESSFUL;
}

// Undocumented DisplayConfig device-info types behind the Settings app's per-monitor scale. They
// work on a source (adapter + id) and address the scale table by index relative to the monitor's
// recommended scale, so resolution is never touched.
constexpr auto kGetDpiScale = static_cast<DISPLAYCONFIG_DEVICE_INFO_TYPE>(-3);
constexpr auto kSetDpiScale = static_cast<DISPLAYCONFIG_DEVICE_INFO_TYPE>(-4);
struct SourceDpiScaleGet {
    DISPLAYCONFIG_DEVICE_INFO_HEADER header;
    INT32 minScaleRel, curScaleRel, maxScaleRel;
};
struct SourceDpiScaleSet {
    DISPLAYCONFIG_DEVICE_INFO_HEADER header;
    INT32 scaleRel;
};
struct ScaleInfo {
    LUID adapter{};
    UINT32 sourceId = 0;
    int minRel = 0, curRel = 0, maxRel = 0;
};

// Maps a display's GDI device name to the active source that drives it and reads its scale range.
bool queryScale(const Display& d, ScaleInfo& out) {
    for (int attempt = 0; attempt < 3; ++attempt) {
        UINT32 pathCount = 0, modeCount = 0;
        if (GetDisplayConfigBufferSizes(QDC_ONLY_ACTIVE_PATHS, &pathCount, &modeCount) != ERROR_SUCCESS || pathCount == 0)
            return false;
        std::vector<DISPLAYCONFIG_PATH_INFO> paths(pathCount);
        std::vector<DISPLAYCONFIG_MODE_INFO> modes(modeCount);
        const LONG status = QueryDisplayConfig(QDC_ONLY_ACTIVE_PATHS, &pathCount, paths.data(),
                                               &modeCount, modes.data(), nullptr);
        if (status == ERROR_INSUFFICIENT_BUFFER) continue;
        if (status != ERROR_SUCCESS) return false;
        for (const auto& path : paths) {
            DISPLAYCONFIG_SOURCE_DEVICE_NAME src{};
            src.header.type = DISPLAYCONFIG_DEVICE_INFO_GET_SOURCE_NAME;
            src.header.size = sizeof(src);
            src.header.adapterId = path.sourceInfo.adapterId;
            src.header.id = path.sourceInfo.id;
            if (DisplayConfigGetDeviceInfo(&src.header) != ERROR_SUCCESS ||
                _wcsicmp(src.viewGdiDeviceName, d.name.c_str()) != 0) continue;
            SourceDpiScaleGet get{};
            get.header.type = kGetDpiScale;
            get.header.size = sizeof(get);
            get.header.adapterId = path.sourceInfo.adapterId;
            get.header.id = path.sourceInfo.id;
            if (DisplayConfigGetDeviceInfo(&get.header) != ERROR_SUCCESS) return false;
            // Keep every index inside the table. A current index outside the offered range means a
            // custom scale Windows cannot express this way, so the display counts as unsupported.
            const int minRel = get.minScaleRel;
            const int maxRel = std::min(get.maxScaleRel, minRel + scale::kScaleCount - 1);
            if (minRel > get.curScaleRel || get.curScaleRel > maxRel) return false;
            out = {path.sourceInfo.adapterId, path.sourceInfo.id, minRel, get.curScaleRel, maxRel};
            return true;
        }
        return false;
    }
    return false;
}
bool setScaleRel(const ScaleInfo& info, int rel) {
    SourceDpiScaleSet set{};
    set.header.type = kSetDpiScale;
    set.header.size = sizeof(set);
    set.header.adapterId = info.adapter;
    set.header.id = info.sourceId;
    set.scaleRel = rel;
    return DisplayConfigSetDeviceInfo(&set.header) == ERROR_SUCCESS;
}
int percentOf(const ScaleInfo& info) { return scale::percentAt(info.curRel, info.minRel); }
// Scale right now, or 0 when the OS does not report one for this display.
int livePercent(const Display& d) {
    ScaleInfo info;
    return queryScale(d, info) ? percentOf(info) : 0;
}
bool scaleMatches(const Record& rec, int percent) { return rec.appliedScale == 0 || rec.appliedScale == percent; }
// Confirms a scale through the same query the OS answers to callers, waiting for it to settle.
bool settleScale(const Display& d, int percent) {
    for (int i = 0; i < 20; ++i) {
        if (livePercent(d) == percent) return true;
        Sleep(50);
    }
    return false;
}
void writeScaleInfo(MutJsonVal out, const ScaleInfo& info) {
    const int percent = percentOf(info);
    if (percent <= 0) return;
    out.set("scalePercent", percent);
    auto arr = out.addArr("scales");
    for (int rel = info.minRel; rel <= info.maxRel; ++rel) {
        if (int p = scale::percentAt(rel, info.minRel); p > 0) arr.push(p);
    }
}
} // namespace

void writeRow(MutJsonVal out, const Display& d) {
    const int w = d.bounds.right - d.bounds.left, h = d.bounds.bottom - d.bounds.top;
    const bool isVirt = vdd::isVirtualOutput(d.name);
    ScaleInfo info;
    const bool scalable = queryScale(d, info);
    const int curScale = scalable ? percentOf(info) : 0;
    Record rec{};
    DEVMODEW cur{};
    // A record is only worth offering to restore while our applied resolution and scale are still live.
    const bool saved = read(identity(d), rec) && current(d, cur) && signature(cur) == rec.applied &&
                       scaleMatches(rec, curScale);
    out.set("id", d.id)
       .set("name", isVirt ? std::string("Virtual Display") : d.id)
       .set("width", MulDiv(w, 96, d.dpi))
       .set("height", MulDiv(h, 96, d.dpi))
       .set("pixelWidth", w)
       .set("pixelHeight", h)
       .set("refreshRate", d.refreshRate)
       .set("primary", d.primary)
       .set("isVirtual", isVirt)
       .set("canRestore", saved)
       .set("gpu", d.gpu)
       .set("hdr", d.hdr);
    if (scalable) writeScaleInfo(out, info);
}
bool writeChoices(MutJsonVal outArr, const Display& d, std::string* err) {
    DEVMODEW active{};
    if (!current(d, active, err)) return false;
    std::vector<std::pair<int, int>> sizes;
    enumerate(d, [&](auto& m) {
        if (compatible(m, active)) insertUnique(sizes, std::pair<int, int>{int(m.dmPelsWidth), int(m.dmPelsHeight)});
    });
    insertionSort(sizes.begin(), sizes.end(), std::greater<>{});
    for (auto [w, h] : sizes) outArr.pushObj().set("width", w).set("height", h);
    return true;
}
bool change(const Display& d, int w, int h, std::string* err) {
    DEVMODEW active{};
    if (!current(d, active, err)) return false;
    auto before = signature(active);
    if (before.width == DWORD(w) && before.height == DWORD(h)) return true;
    DEVMODEW target{};
    enumerate(d, [&](auto& m) {
        int preferred = active.dmDisplayFrequency > 1 ? int(active.dmDisplayFrequency) : 60;
        if (m.dmPelsWidth == DWORD(w) && m.dmPelsHeight == DWORD(h) && compatible(m, active) &&
            (!target.dmSize || std::abs(int(m.dmDisplayFrequency) - preferred) < std::abs(int(target.dmDisplayFrequency) - preferred)))
            target = m;
    });
    if (!target.dmSize) return false;
    auto id = identity(d);
    if (id.empty()) {
        if (err) *err = "Could not identify physical monitor";
        return false;
    }
    Record previous{};
    const int curScale = livePercent(d);
    bool owned = read(id, previous) && previous.applied == before && scaleMatches(previous, curScale);
    // A resolution change never touches the scale, so a fresh record starts balanced.
    Record next{owned ? previous.original : before, signature(target),
                owned ? previous.originalScale : curScale, owned ? previous.appliedScale : curScale};
    if (!save(id, next, err)) return false;
    if (!apply(d, target)) {
        if (owned) save(id, previous); else forget(id);
        return false;
    }
    if (next.original == next.applied && next.originalScale == next.appliedScale) forget(id);
    return true;
}
bool changeScale(const Display& d, int percent, std::string* err) {
    if (!scale::isScale(percent)) {
        if (err) *err = "Invalid scale percentage";
        return false;
    }
    ScaleInfo info;
    if (!queryScale(d, info)) return false;
    const int rel = scale::relFor(percent, info.minRel);
    if (!scale::inRange(rel, info.minRel, info.maxRel)) return false;
    const int curScale = percentOf(info);
    if (curScale == percent) return true;
    DEVMODEW cur{};
    if (!current(d, cur, err)) return false;
    auto id = identity(d);
    if (id.empty()) {
        if (err) *err = "Could not identify physical monitor";
        return false;
    }
    Record previous{};
    bool owned = read(id, previous) && previous.applied == signature(cur) && scaleMatches(previous, curScale);
    Record next{owned ? previous.original : signature(cur), signature(cur),
                owned && previous.originalScale ? previous.originalScale : curScale, percent};
    if (!save(id, next, err)) return false;
    if (!setScaleRel(info, rel) || !settleScale(d, percent)) {
        if (owned) save(id, previous); else forget(id);
        return false;
    }
    if (next.original == next.applied && next.originalScale == next.appliedScale) forget(id);
    return true;
}
bool restore(const Display& d) {
    auto id = identity(d);
    Record rec{};
    if (!read(id, rec)) return true;
    DEVMODEW cur{};
    if (!current(d, cur)) return false;
    const int curScale = livePercent(d);
    // Someone changed the mode or scale after us: nothing of ours is left to undo.
    if (signature(cur) != rec.applied || !scaleMatches(rec, curScale)) { forget(id); return true; }
    if (signature(cur) != rec.original) {
        DEVMODEW target{};
        enumerate(d, [&](auto& m) { if (signature(m) == rec.original) target = m; });
        if (!target.dmSize || !apply(d, target)) return false;
    }
    // A mode change may itself move the DPI, so decide on the scale after restoring resolution.
    if (rec.originalScale && rec.originalScale != livePercent(d)) {
        ScaleInfo info;
        if (!queryScale(d, info)) return false;
        const int rel = scale::relFor(rec.originalScale, info.minRel);
        if (!scale::inRange(rel, info.minRel, info.maxRel) || !setScaleRel(info, rel) || !settleScale(d, rec.originalScale))
            return false;
    }
    forget(id);
    return true;
}
} // namespace tv::modes
