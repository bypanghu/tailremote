#include "PanelState.h"
#include "SessionsOverlayLayout.h"

// Remote-session UI in the panel process, driven by the existing local /api/status poll (see apply()):
//  - a small topmost overlay pinned to the bottom-right of the primary monitor listing every active remote
//    session (who, from which address, view-only or control, since when / for how long). Its header chevron
//    collapses it to a tiny pill (icon + session count) in the same corner; clicking the pill expands it again.
//    The approval prompt is a separate window, so consent controls stay reachable while collapsed;
//  - a topmost consent prompt while a connection request is parked on the host waiting for the person at this
//    PC to allow or deny it (remote input is paused host-side for the duration).
// Both are unowned popups so they stay up when the main panel window is hidden.

namespace panel_ui {
namespace {

constexpr wchar_t sessionsClass[] = L"TailRemote.SessionsOverlay";
constexpr wchar_t approvalClass[] = L"TailRemote.ApprovalPrompt";
enum OverlayID { ApprovalDeny = 501, ApprovalAllow = 502 };
constexpr UINT_PTR kOverlayTimer = 15;
constexpr int kOverlayHeaderH = overlay::kHeaderH;
constexpr int kOverlayRowH = overlay::kRowH;
constexpr int kOverlayMaxRows = overlay::kMaxRows; // Match the host session limit.
constexpr int kOverlayMargin = overlay::kMargin;
constexpr int kApprovalW = 392;
constexpr int kApprovalH = 204;

// Hover / press state of the collapse chevron and the collapsed pill (overlay thread only).
bool chevronHot = false, pillHot = false, pressArmed = false;

ULONGLONG unixNowMs() {
    FILETIME ft{};
    GetSystemTimeAsFileTime(&ft);
    ULARGE_INTEGER u{};
    u.LowPart = ft.dwLowDateTime;
    u.HighPart = ft.dwHighDateTime;
    return (u.QuadPart - 116444736000000000ULL) / 10000ULL;
}

std::wstring formatClock(ULONGLONG unixMs) {
    if (!unixMs) return {};
    ULARGE_INTEGER u{};
    u.QuadPart = unixMs * 10000ULL + 116444736000000000ULL;
    FILETIME ft{u.LowPart, u.HighPart}, local{};
    SYSTEMTIME st{};
    if (!FileTimeToLocalFileTime(&ft, &local) || !FileTimeToSystemTime(&local, &st)) return {};
    wchar_t buf[16]{};
    swprintf_s(buf, L"%02u:%02u", unsigned(st.wHour), unsigned(st.wMinute));
    return buf;
}

std::wstring formatDuration(ULONGLONG ms) {
    const ULONGLONG total = ms / 1000ULL;
    const ULONGLONG h = total / 3600ULL, m = (total % 3600ULL) / 60ULL, s = total % 60ULL;
    wchar_t buf[24]{};
    if (h) swprintf_s(buf, L"%llu:%02llu:%02llu", h, m, s);
    else swprintf_s(buf, L"%02llu:%02llu", m, s);
    return buf;
}

std::wstring sessionTitle(const RemoteSession &session) {
    if (!session.peerName.empty()) return session.peerName;
    return T(session.direct ? tv::i18n::Key::SessionsDirectNetwork : tv::i18n::Key::SessionsTailscale);
}

RECT primaryWorkArea() {
    MONITORINFO mi{sizeof mi};
    if (GetMonitorInfoW(MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY), &mi)) return mi.rcWork;
    RECT work{0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)};
    return work;
}

void positionSessionsWindow(HWND w, size_t count) {
    const RECT work = primaryWorkArea();
    const overlay::Size size = overlay::sizeFor(dialogs.sessionsCollapsed, int(count));
    const int width = px(size.w);
    const int height = px(size.h);
    // Keep the right edge where the user dragged the overlay to (so the pill stays under the chevron's corner);
    // only pin the bottom-right corner on first show. Re-clamp into the work area so it can never end up
    // off-screen.
    RECT cur{};
    const bool placed = GetWindowRect(w, &cur) && !IsRectEmpty(&cur) && cur.left != 0 && cur.top != 0;
    const int x = placed ? overlay::leftForRightEdge(cur.right, width, work.left, work.right)
                         : work.right - width - px(kOverlayMargin);
    int y = work.bottom - height - px(kOverlayMargin);
    y = std::clamp<int>(y, work.top, std::max<int>(work.top, work.bottom - height));
    SetWindowPos(w, HWND_TOPMOST, x, y, width, height, SWP_NOACTIVATE | SWP_SHOWWINDOW);
}

// Shared DC-target paint scaffold (same construction as the Settings / VDD dialogs).
struct OverlayPaint {
    PAINTSTRUCT ps{};
    HWND w = nullptr;
    HDC dc = nullptr, mem = nullptr;
    HBITMAP bmp = nullptr;
    HGDIOBJ old = nullptr;
    bool began = false;
    int cw = 1, ch = 1;
    explicit OverlayPaint(HWND window) : w(window) {
        dc = BeginPaint(w, &ps);
        RECT cr{};
        GetClientRect(w, &cr);
        cw = std::max(1L, cr.right);
        ch = std::max(1L, cr.bottom);
        mem = CreateCompatibleDC(dc);
        bmp = CreateCompatibleBitmap(dc, cw, ch);
        old = SelectObject(mem, bmp);
        ensureD2D();
        if (theme.d2dRT && mem && bmp) {
            RECT lr{0, 0, cw, ch};
            theme.d2dRT->BindDC(mem, &lr);
            theme.d2dRT->BeginDraw();
            began = true;
            theme.d2dRT->SetTransform(D2D1::Matrix3x2F::Identity());
            theme.d2dRT->Clear(d2dColor(theme.card));
            auto edge = makeBrush(theme.line, theme.highContrast ? 1.0f : theme.darkMode ? 0.85f : 1.0f);
            theme.d2dRT->DrawRoundedRectangle(
                D2D1::RoundedRect(D2D1::RectF(0.5f, 0.5f, float(cw) - 0.5f, float(ch) - 0.5f), pxf(10.0f), pxf(10.0f)),
                edge.Get(), 1.0f);
        }
    }
    ~OverlayPaint() {
        if (began) theme.d2dRT->EndDraw();
        if (dc && mem) BitBlt(dc, 0, 0, cw, ch, mem, 0, 0, SRCCOPY);
        if (mem && old) SelectObject(mem, old);
        if (bmp) DeleteObject(bmp);
        if (mem) DeleteDC(mem);
        if (dc) EndPaint(w, &ps);
    }
};

void drawWrapped(const std::wstring &text, IDWriteTextFormat *fmt, float x, float y, float w, float h, COLORREF color) {
    if (text.empty() || !theme.dwFactory || !fmt) return;
    ComPtr<IDWriteTextLayout> layout;
    if (SUCCEEDED(theme.dwFactory->CreateTextLayout(text.c_str(), UINT32(text.size()), fmt, w, h, &layout)) && layout) {
        layout->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
        layout->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
        auto br = makeBrush(color);
        theme.d2dRT->DrawTextLayout(D2D1::Point2F(x, y), layout.Get(), br.Get(), D2D1_DRAW_TEXT_OPTIONS_CLIP);
    }
}

void drawOverlayButton(const DRAWITEMSTRUCT &d, bool primary) {
    ensureD2D();
    if (!theme.d2dRT) return;
    RECT r = d.rcItem;
    int bw = std::max(1L, r.right - r.left), bh = std::max(1L, r.bottom - r.top);
    HDC mem = CreateCompatibleDC(d.hDC);
    HBITMAP bmp = CreateCompatibleBitmap(d.hDC, bw, bh);
    auto oldBmp = SelectObject(mem, bmp);
    RECT lr{0, 0, bw, bh};

    theme.d2dRT->BindDC(mem, &lr);
    theme.d2dRT->BeginDraw();
    theme.d2dRT->SetTransform(D2D1::Matrix3x2F::Identity());
    theme.d2dRT->Clear(d2dColor(theme.card));
    bool hot = (d.hwndItem == hotButton);
    bool pressed = (d.itemState & ODS_SELECTED) != 0;
    bool enabled = !(d.itemState & ODS_DISABLED);
    auto name = getText(d.hwndItem);
    COLORREF fg = !enabled ? theme.muted : primary ? theme.accentText : theme.ink;
    if (primary && enabled) {
        COLORREF topC = pressed ? RGB(32, 96, 212) : hot ? RGB(48, 120, 242) : RGB(45, 117, 240);
        COLORREF botC = pressed ? RGB(40, 106, 224) : hot ? RGB(66, 138, 252) : RGB(58, 130, 246);
        fillGradientButton(0.0f, 0.0f, float(bw), float(bh), pxf(8.0f), topC, botC, pressed ? 0.08f : 0.16f);
    } else {
        COLORREF fill = !enabled ? theme.bg : pressed ? theme.tint : hot ? theme.btnHover : theme.card;
        COLORREF edge = !enabled ? theme.line : hot ? theme.muted : theme.line;
        fillRoundRect(0.0f, 0.0f, float(bw), float(bh), pxf(8.0f), fill, edge, 1.0f, 1.0f);
    }
    drawText(name, theme.fmtSemiBold.Get(), 0.0f, 0.0f, float(bw), float(bh), fg, DWRITE_TEXT_ALIGNMENT_CENTER);
    theme.d2dRT->EndDraw();

    BitBlt(d.hDC, r.left, r.top, bw, bh, mem, 0, 0, SRCCOPY);
    if ((d.itemState & ODS_FOCUS) && !(d.itemState & ODS_NOFOCUSRECT)) {
        RECT focus = r;
        InflateRect(&focus, -px(4), -px(4));
        DrawFocusRect(d.hDC, &focus);
    }
    SelectObject(mem, oldBmp);
    DeleteObject(bmp);
    DeleteDC(mem);
}

void applyOverlayDwmStyle(HWND w) {
    BOOL dark = theme.darkMode ? TRUE : FALSE;
    DwmSetWindowAttribute(w, 20, &dark, sizeof dark);
    DWORD corner = 2; // DWMWCP_ROUND
    DwmSetWindowAttribute(w, 33, &corner, sizeof corner);
    COLORREF border = theme.line;
    DwmSetWindowAttribute(w, 34, &border, sizeof border);
}

// Collapsed state: brand icon + live session count in a tiny pill; the whole pill is the expand button.
void paintCollapsedPill(OverlayPaint &paint) {
    const float cw = float(paint.cw), ch = float(paint.ch);
    if (pillHot) fillRoundRect(0.0f, 0.0f, cw, ch, pxf(10.0f), theme.btnHover, theme.line, 0.0f, 0.0f);
    const float icon = pxf(float(overlay::kCollapsedIcon));
    const float ix = pxf(float(overlay::kCollapsedPadX)), iy = std::floor((ch - icon) * 0.5f);
    drawBrandIcon(ix, iy, icon, icon);
    const std::wstring count = std::to_wstring(dialogs.overlaySessions.size());
    const float tx = ix + icon + pxf(float(overlay::kCollapsedGap));
    drawText(count, theme.fmtSemiBold.Get(), tx, 0.0f, cw - tx - pxf(float(overlay::kCollapsedPadX)), ch, theme.ink);
}

void paintSessionsOverlay(HWND w) {
    OverlayPaint paint(w);
    if (!paint.began) return;
    if (dialogs.sessionsCollapsed) {
        paintCollapsedPill(paint);
        return;
    }
    const float cw = float(paint.cw);
    // Collapse chevron on the right of the title strip; the title stops short of it.
    const overlay::Rect chev = overlay::chevronRect(false, MulDiv(paint.cw, 9600, theme.dpi * theme.textScale));
    const float chevX = pxf(float(chev.x)), chevY = pxf(float(chev.y)), chevSize = pxf(float(chev.w));
    if (chevronHot)
        fillRoundRect(chevX, chevY, chevSize, chevSize, pxf(6.5f), theme.btnHover, theme.line, 0.0f, 0.0f);
    {
        auto br = makeBrush(chevronHot ? theme.ink : theme.muted);
        auto st = roundStroke();
        const float sw = std::max(1.5f, pxf(1.7f));
        const float cx = chevX + chevSize * 0.5f, cy = chevY + chevSize * 0.5f;
        const float hw = pxf(4.0f), hh = pxf(2.3f);
        theme.d2dRT->DrawLine(D2D1::Point2F(cx - hw, cy - hh), D2D1::Point2F(cx, cy + hh), br.Get(), sw, st.Get());
        theme.d2dRT->DrawLine(D2D1::Point2F(cx, cy + hh), D2D1::Point2F(cx + hw, cy - hh), br.Get(), sw, st.Get());
    }
    drawText(T(tv::i18n::Key::SessionsPanelTitle), theme.fmtSemiBold.Get(), pxf(16.0f), 0.0f,
             chevX - pxf(16.0f) - pxf(8.0f), pxf(float(kOverlayHeaderH)), theme.ink);
    auto dbr = makeBrush(theme.dividerLine);
    theme.d2dRT->DrawLine(D2D1::Point2F(pxf(16.0f), pxf(float(kOverlayHeaderH)) - 0.5f), D2D1::Point2F(cw - pxf(16.0f), pxf(float(kOverlayHeaderH)) - 0.5f), dbr.Get(), 1.0f);
    const auto &sessions = dialogs.overlaySessions;
    const ULONGLONG now = unixNowMs();
    const size_t shown = std::min<size_t>(sessions.size(), kOverlayMaxRows);
    for (size_t i = 0; i < shown; ++i) {
        const auto &s = sessions[i];
        const float y = pxf(float(kOverlayHeaderH + int(i) * kOverlayRowH));
        auto dot = makeBrush(s.connected ? (s.control ? theme.accent : theme.good) : theme.muted);
        theme.d2dRT->FillEllipse(D2D1::Ellipse(D2D1::Point2F(pxf(22.0f), y + pxf(13.0f)), pxf(3.2f), pxf(3.2f)), dot.Get());
        const float textX = pxf(32.0f);
        const float textW = cw - textX - pxf(118.0f);
        drawText(sessionTitle(s), theme.fmtSemiBold.Get(), textX, y + pxf(5.0f), textW, pxf(20.0f), theme.ink);
        drawText(s.peerIP, theme.fmtSmall.Get(), textX, y + pxf(24.0f), textW, pxf(18.0f), theme.muted);
        const float rightW = pxf(108.0f);
        const float rightX = cw - pxf(14.0f) - rightW;
        const bool paused = s.inputPaused;
        drawText(paused ? T(tv::i18n::Key::ApprovalPausedHint) : T(s.control ? tv::i18n::Key::SessionsModeControl : tv::i18n::Key::SessionsModeView),
                 theme.fmtSmall.Get(), rightX, y + pxf(5.0f), rightW, pxf(18.0f),
                 s.control ? (paused ? theme.warnOrange : theme.accent) : theme.muted, DWRITE_TEXT_ALIGNMENT_TRAILING);
        std::wstring timing;
        if (s.connected) {
            timing = tv::i18n::format(T(tv::i18n::Key::SessionsSinceFmt), L"{time}", formatClock(s.establishedAtMs)) +
                     L" \u00B7 " + formatDuration(now > s.establishedAtMs ? now - s.establishedAtMs : 0);
        } else {
            timing = T(tv::i18n::Key::SessionsConnecting);
        }
        drawText(timing, theme.fmtSmall.Get(), rightX, y + pxf(24.0f), rightW, pxf(18.0f), theme.muted, DWRITE_TEXT_ALIGNMENT_TRAILING);
    }
    if (sessions.size() > shown) {
        const float y = pxf(float(kOverlayHeaderH + int(shown) * kOverlayRowH));
        drawText(L"+" + std::to_wstring(sessions.size() - shown), theme.fmtSmall.Get(), pxf(32.0f), y, cw - pxf(48.0f), pxf(float(kOverlayRowH)), theme.muted);
    }
}

void paintApprovalPrompt(HWND w) {
    OverlayPaint paint(w);
    if (!paint.began) return;
    const float cw = float(paint.cw);
    float iconSz = pxf(34.0f);
    drawBrandIcon(pxf(20.0f), pxf(16.0f), iconSz, iconSz);
    drawText(T(tv::i18n::Key::ApprovalTitle), theme.fmtHost.Get(), pxf(64.0f), pxf(14.0f), cw - pxf(84.0f), pxf(36.0f), theme.ink);
    if (!model.pendingApproval) return;
    const auto &pa = *model.pendingApproval;
    std::wstring peer = !pa.peerName.empty() ? pa.peerName + L" (" + pa.peerIP + L")" : pa.peerIP;
    drawWrapped(tv::i18n::format(T(tv::i18n::Key::ApprovalBodyFmt), L"{peer}", peer), theme.fmtRegular.Get(),
                pxf(20.0f), pxf(62.0f), cw - pxf(40.0f), pxf(40.0f), theme.ink);
    drawText(T(pa.direct ? tv::i18n::Key::SessionsDirectNetwork : tv::i18n::Key::SessionsTailscale), theme.fmtSmall.Get(),
             pxf(20.0f), pxf(102.0f), cw - pxf(40.0f), pxf(18.0f), theme.muted);
    drawText(T(tv::i18n::Key::ApprovalPausedHint), theme.fmtSmall.Get(), pxf(20.0f), pxf(120.0f), cw - pxf(40.0f), pxf(18.0f), theme.warnOrange);
    const ULONGLONG now = unixNowMs();
    const ULONGLONG remain = pa.expiresAtMs > now ? (pa.expiresAtMs - now) / 1000ULL : 0;
    drawText(tv::i18n::format(T(tv::i18n::Key::ApprovalExpiresFmt), L"{n}", std::to_wstring(remain)), theme.fmtSmall.Get(),
             pxf(20.0f), pxf(float(kApprovalH) - 20.0f - 32.0f), pxf(150.0f), pxf(32.0f), theme.muted);
}

void destroyApprovalPrompt() {
    if (dialogs.approvalWindow && IsWindow(dialogs.approvalWindow)) DestroyWindow(dialogs.approvalWindow);
    dialogs.approvalWindow = nullptr;
    dialogs.approvalDenyBtn = nullptr;
    dialogs.approvalAllowBtn = nullptr;
    dialogs.approvalShownId.clear();
    dialogs.approvalBusy = false;
}

void postApproval(bool allow) {
    if (!dialogs.approvalWindow || dialogs.approvalBusy || !model.pendingApproval) return;
    dialogs.approvalBusy = true;
    EnableWindow(dialogs.approvalDenyBtn, FALSE);
    EnableWindow(dialogs.approvalAllowBtn, FALSE);
    HWND owner = window;
    const std::string id = dialogs.approvalShownId;
    std::thread([owner, id, allow] {
        const bool ok = panel::postSessionApproval(id, allow);
        PostMessageW(owner, approvalPosted, ok ? 1 : 0, 0);
    }).detach();
}

void layoutApprovalControls(HWND w, int dpi) {
    auto d = [dpi](int n) { return MulDiv(n, dpi * theme.textScale, 9600); };
    RECT cr{};
    GetClientRect(w, &cr);
    const int denyW = d(84), allowW = d(96), gap = d(8), btnH = d(32);
    const int btnY = MulDiv(cr.bottom, 9600, dpi * theme.textScale) - 20 - 32;
    if (dialogs.approvalDenyBtn) MoveWindow(dialogs.approvalDenyBtn, cr.right - d(20) - allowW - gap - denyW, d(btnY), denyW, btnH, TRUE);
    if (dialogs.approvalAllowBtn) MoveWindow(dialogs.approvalAllowBtn, cr.right - d(20) - allowW, d(btnY), allowW, btnH, TRUE);
    InvalidateRect(w, nullptr, TRUE);
}

// Dip (device-independent) value of a client pixel length for the current DPI / text scale.
int dipOf(int pxValue) { return MulDiv(pxValue, 9600, theme.dpi * theme.textScale); }

// Hit test in dip space (the same geometry the renderer draws) for a client pixel point.
overlay::Hit overlayHitAt(HWND w, POINT pt) {
    RECT cr{};
    GetClientRect(w, &cr);
    return overlay::hitTest(dialogs.sessionsCollapsed, dipOf(pt.x), dipOf(pt.y), dipOf(cr.right), dipOf(cr.bottom));
}

// Client point of a mouse message (already in client coordinates).
overlay::Hit overlayHit(HWND w, LPARAM b, POINT &ptOut) {
    ptOut = POINT{GET_X_LPARAM(b), GET_Y_LPARAM(b)};
    return overlayHitAt(w, ptOut);
}

void setOverlayHot(bool hot) {
    bool &state = dialogs.sessionsCollapsed ? pillHot : chevronHot;
    if (state == hot) return;
    state = hot;
    HWND w = dialogs.sessionsWindow;
    if (w && IsWindow(w)) InvalidateRect(w, nullptr, FALSE);
}

void destroySessionsWindow() {
    if (dialogs.sessionsWindow && IsWindow(dialogs.sessionsWindow)) DestroyWindow(dialogs.sessionsWindow);
    dialogs.sessionsWindow = nullptr;
    chevronHot = pillHot = pressArmed = false;
}

} // namespace

LRESULT CALLBACK sessionsOverlayProc(HWND w, UINT msg, WPARAM a, LPARAM b) {
    switch (msg) {
    case WM_NCHITTEST: {
        LRESULT hit = DefWindowProcW(w, msg, a, b);
        if (hit != HTCLIENT) return hit;
        // b carries screen coordinates here; the hit test works in client pixels.
        POINT pt{GET_X_LPARAM(b), GET_Y_LPARAM(b)};
        ScreenToClient(w, &pt);
        // Collapsed: the whole pill is the expand button. Expanded: the chevron is a button, the title strip
        // drags the overlay and everything else behaves like a normal client area.
        if (dialogs.sessionsCollapsed) return HTCLIENT;
        if (overlayHitAt(w, pt) == overlay::Hit::Chevron) return HTCLIENT;
        return pt.y < px(kOverlayHeaderH) ? HTCAPTION : HTCLIENT;
    }
    case WM_SETCURSOR:
        if (LOWORD(b) == HTCLIENT) {
            POINT pt{};
            if (GetCursorPos(&pt) && ScreenToClient(w, &pt) &&
                overlayHitAt(w, pt) != overlay::Hit::None) {
                SetCursor(LoadCursorW(nullptr, IDC_HAND));
                return TRUE;
            }
        }
        break;
    case WM_MOUSEMOVE: {
        POINT pt{};
        setOverlayHot(overlayHit(w, b, pt) != overlay::Hit::None);
        TRACKMOUSEEVENT track{sizeof track, TME_LEAVE, w, 0};
        TrackMouseEvent(&track);
        return 0;
    }
    case WM_MOUSELEAVE:
        setOverlayHot(false);
        return 0;
    case WM_LBUTTONDOWN: {
        POINT pt{};
        pressArmed = overlayHit(w, b, pt) != overlay::Hit::None;
        if (pressArmed) SetCapture(w);
        return 0;
    }
    case WM_CAPTURECHANGED:
        pressArmed = false;
        return 0;
    case WM_LBUTTONUP: {
        POINT pt{};
        const overlay::Hit hit = overlayHit(w, b, pt);
        const bool armed = pressArmed;
        pressArmed = false;
        if (GetCapture() == w) ReleaseCapture();
        if (armed && hit != overlay::Hit::None) {
            // Chevron collapses to the pill; the pill expands back. The right edge stays where it was.
            dialogs.sessionsCollapsed = !dialogs.sessionsCollapsed;
            chevronHot = pillHot = false;
            syncSessionOverlays();
            return 0;
        }
        // Clicking the overlay brings the main panel back (it may be hidden while sessions are active).
        if (window && IsWindow(window)) {
            ShowWindow(window, SW_SHOW);
            SetForegroundWindow(window);
        }
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        paintSessionsOverlay(w);
        return 0;
    case WM_DPICHANGED: {
        auto r = reinterpret_cast<const RECT *>(b);
        SetWindowPos(w, HWND_TOPMOST, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOACTIVATE | SWP_SHOWWINDOW);
        InvalidateRect(w, nullptr, FALSE);
        return 0;
    }
    case WM_SETTINGCHANGE:
    case WM_DISPLAYCHANGE:
        InvalidateRect(w, nullptr, FALSE);
        return 0;
    case WM_DESTROY:
        dialogs.sessionsWindow = nullptr;
        return 0;
    }
    return DefWindowProcW(w, msg, a, b);
}

LRESULT CALLBACK approvalProc(HWND w, UINT msg, WPARAM a, LPARAM b) {
    switch (msg) {
    case WM_CREATE: {
        applyOverlayDwmStyle(w);
        dialogs.approvalDenyBtn = CreateWindowExW(0, L"BUTTON", T(tv::i18n::Key::ApprovalDenyBtn).c_str(),
                                                  WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 0, 0, 1, 1, w,
                                                  (HMENU)(INT_PTR)ApprovalDeny, GetModuleHandleW(nullptr), nullptr);
        dialogs.approvalAllowBtn = CreateWindowExW(0, L"BUTTON", T(tv::i18n::Key::ApprovalAllowBtn).c_str(),
                                                   WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 0, 0, 1, 1, w,
                                                   (HMENU)(INT_PTR)ApprovalAllow, GetModuleHandleW(nullptr), nullptr);
        for (HWND h : {dialogs.approvalDenyBtn, dialogs.approvalAllowBtn}) {
            SetWindowSubclass(h, hoverProc, 1, 0);
        }
        layoutApprovalControls(w, GetDpiForWindow(w));
        // Deny is the safe default for keyboard users.
        if (dialogs.approvalDenyBtn) SetFocus(dialogs.approvalDenyBtn);
        return 0;
    }
    case WM_DPICHANGED: {
        auto r = reinterpret_cast<const RECT *>(b);
        SetWindowPos(w, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER);
        layoutApprovalControls(w, HIWORD(a));
        return 0;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        paintApprovalPrompt(w);
        return 0;
    case WM_DRAWITEM:
        if (reinterpret_cast<const DRAWITEMSTRUCT *>(b)->CtlID == ApprovalAllow) drawOverlayButton(*reinterpret_cast<const DRAWITEMSTRUCT *>(b), true);
        else drawOverlayButton(*reinterpret_cast<const DRAWITEMSTRUCT *>(b), false);
        return TRUE;
    case WM_COMMAND: {
        int id = LOWORD(a), code = HIWORD(a);
        if (code != BN_CLICKED) break;
        if (id == ApprovalDeny || id == IDCANCEL) { postApproval(false); return 0; }
        if (id == ApprovalAllow && reinterpret_cast<HWND>(b) == dialogs.approvalAllowBtn) {
            postApproval(true);
            return 0;
        }
        break;
    }
    case WM_KEYDOWN:
        if (a == VK_ESCAPE) { postApproval(false); return 0; }
        if (a == VK_RETURN) return 0; // Consent requires an explicit Allow action.
        break;
    case WM_CLOSE:
        // Closing the prompt is a denial; never leave the request pending without a decision on screen.
        postApproval(false);
        return 0;
    case WM_DESTROY:
        dialogs.approvalDenyBtn = nullptr;
        dialogs.approvalAllowBtn = nullptr;
        return 0;
    }
    return DefWindowProcW(w, msg, a, b);
}

void syncSessionOverlays() {
    if (!window || !IsWindow(window)) return;
    // Consent prompt: one per pending request; it disappears once the host no longer reports the request.
    if (model.pendingApproval) {
        const auto &pa = *model.pendingApproval;
        if (!dialogs.approvalWindow || dialogs.approvalShownId != pa.id) {
            destroyApprovalPrompt();
            const RECT work = primaryWorkArea();
            const int w = std::min<int>(px(kApprovalW), work.right - work.left);
            const int h = std::min<int>(px(kApprovalH), work.bottom - work.top);
            const int x = work.left + std::max<int>(0, (work.right - work.left - w) / 2);
            const int y = work.top + std::max<int>(0, (work.bottom - work.top - h) / 3);
            dialogs.approvalShownId = pa.id;
            dialogs.approvalBusy = false;
            dialogs.approvalWindow = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, approvalClass, L"",
                                                     WS_POPUP | WS_VISIBLE | WS_CLIPCHILDREN, x, y, w, h, nullptr,
                                                     nullptr, GetModuleHandleW(nullptr), nullptr);
            if (dialogs.approvalWindow) SetForegroundWindow(dialogs.approvalWindow);
        } else {
            InvalidateRect(dialogs.approvalWindow, nullptr, FALSE);
        }
    } else if (dialogs.approvalWindow) {
        destroyApprovalPrompt();
    }
    // Sessions overlay: bottom-right while any remote session exists and the host is reachable.
    dialogs.overlaySessions = model.sessions;
    // A collapsed card expands whenever a connection request needs a decision, and the choice only lasts
    // for the current run of sessions: the next session starts expanded again so it is clearly announced.
    if (model.pendingApproval) dialogs.sessionsCollapsed = false;
    const bool show = model.reachable && !model.sessions.empty();
    if (!show) {
        dialogs.sessionsCollapsed = false;
        destroySessionsWindow();
        KillTimer(window, kOverlayTimer);
        return;
    }
    if (!dialogs.sessionsWindow) {
        dialogs.sessionsWindow = CreateWindowExW(WS_EX_TOPMOST | WS_EX_TOOLWINDOW, sessionsClass, L"",
                                                 WS_POPUP | WS_CLIPCHILDREN, 0, 0, 0, 0, nullptr, nullptr,
                                                 GetModuleHandleW(nullptr), nullptr);
        if (dialogs.sessionsWindow) applyOverlayDwmStyle(dialogs.sessionsWindow);
    }
    if (dialogs.sessionsWindow) {
        positionSessionsWindow(dialogs.sessionsWindow, model.sessions.size());
        InvalidateRect(dialogs.sessionsWindow, nullptr, FALSE);
        SetTimer(window, kOverlayTimer, 1000, nullptr);
    }
}

void overlayTick() {
    if (dialogs.sessionsWindow && IsWindow(dialogs.sessionsWindow)) InvalidateRect(dialogs.sessionsWindow, nullptr, FALSE);
    if (dialogs.approvalWindow && IsWindow(dialogs.approvalWindow)) InvalidateRect(dialogs.approvalWindow, nullptr, FALSE);
}

void sessionOverlayRequestDone(UINT msg, WPARAM ok) {
    if (msg != approvalPosted) return;
    dialogs.approvalBusy = false;
    if (dialogs.approvalDenyBtn) EnableWindow(dialogs.approvalDenyBtn, TRUE);
    if (dialogs.approvalAllowBtn) EnableWindow(dialogs.approvalAllowBtn, TRUE);
    // A 404 means the request already expired or was answered elsewhere; the next poll clears the prompt.
    refresh();
}

void shutdownSessionOverlays() {
    destroyApprovalPrompt();
    destroySessionsWindow();
    dialogs.overlaySessions.clear();
    if (window) KillTimer(window, kOverlayTimer);
}

} // namespace panel_ui
