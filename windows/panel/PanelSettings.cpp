#include "PanelState.h"
#include "DirectNetwork.h"
#include <cwchar>
#include <thread>

// Settings dialog: manual language choice (Follow System + every supported language) and the Direct Network
// fixed key. Same construction as the VDD dialog: a D2D-painted WS_POPUP with native child controls that are
// owner-drawn to match the panel theme. The fixed-key switch is a real BS_AUTOCHECKBOX (so UI Automation sees
// a checkbox/toggle with its checked state) painted as a toggle switch. The key is write-only here: it is typed
// into a masked field, sent to the local-only /api/direct setter and never read back or displayed.

namespace panel_ui {
namespace {

constexpr int kSettingsW = 420;
constexpr int kSettingsH = 544;

int dpx(int n, int dpi) { return MulDiv(n, dpi * theme.textScale, 9600); }

void applySettingsDwmStyle(HWND w) {
    BOOL dark = theme.darkMode ? TRUE : FALSE;
    DwmSetWindowAttribute(w, 20, &dark, sizeof dark);
    DWORD corner = 2; // DWMWCP_ROUND
    DwmSetWindowAttribute(w, 33, &corner, sizeof corner);
    COLORREF border = theme.line;
    DwmSetWindowAttribute(w, 34, &border, sizeof border);
}

void setEditPassword(HWND edit, bool masked) {
    // EM_SETPASSWORDCHAR with 0 reveals; 0x25CF is the default bullet used by comctl v6 for ES_PASSWORD.
    SendMessageW(edit, EM_SETPASSWORDCHAR, masked ? 0x25CF : 0, 0);
    InvalidateRect(edit, nullptr, TRUE);
}

void layoutSettingsControls(HWND w, int dpi) {
    auto d = [dpi](int n) { return dpx(n, dpi); };
    // Consolas for the key field, matching the Direct port popover's mono input.
    HFONT nextFont = CreateFontW(-d(13), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                                 OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_NATURAL_QUALITY, DEFAULT_PITCH,
                                 L"Consolas");
    if (nextFont) {
        if (dialogs.settingsKeyEdit) SendMessageW(dialogs.settingsKeyEdit, WM_SETFONT, (WPARAM)nextFont, TRUE);
        if (dialogs.settingsEditFont) DeleteObject(dialogs.settingsEditFont);
        dialogs.settingsEditFont = nextFont;
    }
    auto mv = [&](HWND h, int x, int y, int cw, int ch) {
        if (h) MoveWindow(h, d(x), d(y), d(cw), d(ch), TRUE);
    };
    mv(dialogs.settingsLangCombo, 20, 72, 240, 30);
    mv(dialogs.settingsFixedSwitch, 20, 136, 380, 30);
    mv(dialogs.settingsKeyEdit, 26, 198, 228, 22);
    mv(dialogs.settingsKeySaveBtn, 272, 193, 80, 30);
    mv(dialogs.settingsRevealBtn, 250, 274, 150, 30);
    // Security section below the passcode block.
    mv(dialogs.settingsConfirmSwitch, 20, 336, 380, 30);
    mv(dialogs.settingsLockSwitch, 20, 406, 380, 30);
    RECT cr{};
    GetClientRect(w, &cr);
    mv(dialogs.settingsDoneBtn, MulDiv(cr.right, 9600, dpi * theme.textScale) - 20 - 84, kSettingsH - 20 - 32, 84, 32);
    InvalidateRect(w, nullptr, TRUE);
}

void paintSettingsSwitch(HWND w) {
    PAINTSTRUCT ps{};
    HDC dc = BeginPaint(w, &ps);
    ensureD2D();
    if (!theme.d2dRT) {
        EndPaint(w, &ps);
        return;
    }
    RECT r{};
    GetClientRect(w, &r);
    int bw = std::max(1L, r.right), bh = std::max(1L, r.bottom);
    HDC mem = CreateCompatibleDC(dc);
    HBITMAP bmp = CreateCompatibleBitmap(dc, bw, bh);
    auto oldBmp = SelectObject(mem, bmp);
    RECT lr{0, 0, bw, bh};

    theme.d2dRT->BindDC(mem, &lr);
    theme.d2dRT->BeginDraw();
    theme.d2dRT->SetTransform(D2D1::Matrix3x2F::Identity());
    theme.d2dRT->Clear(d2dColor(theme.card));

    const bool enabled = IsWindowEnabled(w) != FALSE;
    const bool hot = (hotButton == w) && enabled;
    const bool checked = SendMessageW(w, BM_GETCHECK, 0, 0) == BST_CHECKED;
    const std::wstring label = getText(w);
    const float sw = pxf(38.0f), sh = pxf(22.0f);
    const float labelW = std::max(0.0f, float(bw) - sw - pxf(12.0f));
    drawText(label, theme.fmtRegular.Get(), pxf(2.0f), 0.0f, labelW, float(bh), enabled ? theme.ink : theme.muted);
    const float sx = float(bw) - sw - pxf(2.0f);
    const float sy = (float(bh) - sh) * 0.5f;
    drawToggleSwitch(sx, sy, sw, sh, checked ? 1.0f : 0.0f, hot, enabled);

    theme.d2dRT->EndDraw();

    BitBlt(dc, 0, 0, bw, bh, mem, 0, 0, SRCCOPY);
    if (GetFocus() == w) {
        RECT focus{0, 0, bw, bh};
        InflateRect(&focus, -px(4), -px(4));
        DrawFocusRect(dc, &focus);
    }
    SelectObject(mem, oldBmp);
    DeleteObject(bmp);
    DeleteDC(mem);
    EndPaint(w, &ps);
}

LRESULT CALLBACK settingsSwitchProc(HWND w, UINT msg, WPARAM a, LPARAM b, UINT_PTR subclassId, DWORD_PTR) {
    if (msg == WM_PAINT) {
        paintSettingsSwitch(w);
        return 0;
    }
    if (msg == WM_ERASEBKGND) return 1;
    if (msg == WM_SETFOCUS || msg == WM_KILLFOCUS || msg == WM_ENABLE) {
        LRESULT result = DefSubclassProc(w, msg, a, b);
        InvalidateRect(w, nullptr, FALSE);
        return result;
    }
    if (msg == WM_NCDESTROY) RemoveWindowSubclass(w, settingsSwitchProc, subclassId);
    return DefSubclassProc(w, msg, a, b);
}

void paintSettings(HWND w) {
    ensureD2D();
    PAINTSTRUCT ps{};
    HDC dc = BeginPaint(w, &ps);
    RECT cr{};
    GetClientRect(w, &cr);
    int cw = std::max(1L, cr.right), ch = std::max(1L, cr.bottom);
    HDC mem = CreateCompatibleDC(dc);
    HBITMAP bmp = CreateCompatibleBitmap(dc, cw, ch);
    auto oldBmp = SelectObject(mem, bmp);

    if (theme.d2dRT) {
        RECT lr{0, 0, cw, ch};
        theme.d2dRT->BindDC(mem, &lr);
        theme.d2dRT->BeginDraw();
        theme.d2dRT->SetTransform(D2D1::Matrix3x2F::Identity());
        theme.d2dRT->Clear(d2dColor(theme.card));

        auto edgeBr = makeBrush(theme.line, theme.highContrast ? 1.0f : theme.darkMode ? 0.85f : 1.0f);
        theme.d2dRT->DrawRectangle(D2D1::RectF(0.5f, 0.5f, float(cw) - 0.5f, float(ch) - 0.5f), edgeBr.Get(), 1.0f);

        // Title with the brand tile, like the VDD dialog header.
        float iconSz = pxf(34.0f);
        drawBrandIcon(pxf(20.0f), pxf(16.0f), iconSz, iconSz);
        drawText(T(tv::i18n::Key::SettingsTitle), theme.fmtHost.Get(), pxf(64.0f), pxf(14.0f), float(cw) - pxf(84.0f),
                 pxf(36.0f), theme.ink);

        // Language
        drawText(T(tv::i18n::Key::SettingsLanguageLabel), theme.fmtMedium.Get(), pxf(20.0f), pxf(52.0f),
                 float(cw) - pxf(40.0f), pxf(18.0f), muted);

        // Direct Network passcode
        drawText(T(tv::i18n::Key::SettingsDirectKeyLabel), theme.fmtMedium.Get(), pxf(20.0f), pxf(116.0f),
                 float(cw) - pxf(40.0f), pxf(18.0f), muted);
        tv::i18n::Key statusKey = model.directFixedKey ? tv::i18n::Key::DirectKeyStatusFixed
                                                       : tv::i18n::Key::DirectKeyStatusGenerated;
        if (dialogs.settingsSwitchOn && !model.directFixedKey)
            statusKey = tv::i18n::Key::DirectKeyStatusDraft;
        drawText(T(statusKey), theme.fmtSmall.Get(), pxf(20.0f), pxf(170.0f), float(cw) - pxf(40.0f), pxf(18.0f),
                 muted);
        // Rounded frame behind the key edit (the EDIT paints theme.bg itself via WM_CTLCOLOREDIT).
        if (dialogs.settingsSwitchOn) {
            fillRoundRect(pxf(20.0f), pxf(193.0f), pxf(240.0f), pxf(30.0f), pxf(7.0f), theme.bg, theme.line, 1.0f, 1.0f);
        }

        // Hint / validation / result line (wraps to two lines). Hidden while the switch is off.
        std::wstring hint;
        if (!dialogs.settingsHintText.empty()) hint = dialogs.settingsHintText;
        else if (dialogs.settingsSwitchOn) hint = T(tv::i18n::Key::DirectKeyHint);
        if (!hint.empty() && theme.dwFactory && theme.fmtSmall) {
            ComPtr<IDWriteTextLayout> layout;
            if (SUCCEEDED(theme.dwFactory->CreateTextLayout(hint.c_str(), UINT32(hint.size()), theme.fmtSmall.Get(),
                                                            float(cw) - pxf(40.0f), pxf(40.0f), &layout))) {
                layout->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
                layout->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
                COLORREF col = dialogs.settingsHintError ? RGB(224, 68, 62) : theme.muted;
                auto br = makeBrush(col);
                theme.d2dRT->DrawTextLayout(D2D1::Point2F(pxf(20.0f), pxf(231.0f)), layout.Get(), br.Get(),
                                            D2D1_DRAW_TEXT_OPTIONS_CLIP);
            }
        }

        // Security: remote-session confirmation and lock-on-control-end switches with explanatory hints.
        drawText(T(tv::i18n::Key::SettingsSecurityLabel), theme.fmtMedium.Get(), pxf(20.0f), pxf(314.0f),
                 float(cw) - pxf(40.0f), pxf(18.0f), muted);
        if (theme.dwFactory && theme.fmtSmall) {
            const std::pair<tv::i18n::Key, float> hints[] = {{tv::i18n::Key::SecurityConfirmHint, 368.0f},
                                                             {tv::i18n::Key::SecurityLockHint, 438.0f}};
            for (const auto& [key, y] : hints) {
                auto hint = T(key);
                ComPtr<IDWriteTextLayout> layout;
                if (SUCCEEDED(theme.dwFactory->CreateTextLayout(hint.c_str(), UINT32(hint.size()), theme.fmtSmall.Get(),
                                                                float(cw) - pxf(40.0f), pxf(36.0f), &layout))) {
                    layout->SetWordWrapping(DWRITE_WORD_WRAPPING_WRAP);
                    layout->SetParagraphAlignment(DWRITE_PARAGRAPH_ALIGNMENT_NEAR);
                    auto br = makeBrush(theme.muted);
                    theme.d2dRT->DrawTextLayout(D2D1::Point2F(pxf(20.0f), pxf(y)), layout.Get(), br.Get(),
                                                D2D1_DRAW_TEXT_OPTIONS_CLIP);
                }
            }
        }
        // Divider above the bottom row.
        {
            auto dbr = makeBrush(theme.dividerLine);
            float fy = pxf(float(kSettingsH) - 20.0f - 32.0f - 10.0f);
            theme.d2dRT->DrawLine(D2D1::Point2F(pxf(20.0f), fy), D2D1::Point2F(float(cw) - pxf(20.0f), fy), dbr.Get(), 1.0f);
        }

        theme.d2dRT->EndDraw();
    }

    BitBlt(dc, 0, 0, cw, ch, mem, 0, 0, SRCCOPY);
    SelectObject(mem, oldBmp);
    DeleteObject(bmp);
    DeleteDC(mem);
    EndPaint(w, &ps);
}

void drawSettingsButton(const DRAWITEMSTRUCT &d) {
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

    if (d.CtlID == SettingsKeyReveal) {
        // Checkbox-style toggle: drawCheckbox + label, matching the footer toggles.
        float cbSize = pxf(15.0f);
        float cbY = (float(bh) - cbSize) * 0.5f;
        drawCheckbox(pxf(6.0f), cbY, cbSize, dialogs.settingsReveal, hot, enabled);
        drawText(name, theme.fmtRegular.Get(), pxf(6.0f) + cbSize + pxf(8.0f), 0.0f,
                 float(bw) - cbSize - pxf(14.0f), float(bh), enabled ? muted : line);
    } else if (d.CtlID == SettingsLangCombo) {
        // Combo styled like the Direct address picker on the LAN card.
        COLORREF fill = !enabled ? bg : pressed ? tint : hot ? btnHover : (darkMode ? RGB(42, 46, 54) : card);
        COLORREF edge = !enabled ? line : hot ? muted : line;
        fillRoundRect(0.0f, 0.0f, float(bw), float(bh), pxf(8.0f), fill, edge, 1.0f, 1.0f);
        drawText(name, fmtRegular.Get(), pxf(10.0f), 0.0f, float(bw) - pxf(28.0f), float(bh), enabled ? ink : muted);
        auto br = makeBrush(muted);
        auto st = roundStroke();
        float sw = std::max(1.25f, pxf(1.35f));
        float cx = float(bw) - pxf(14.0f), cy = float(bh) * 0.5f;
        theme.d2dRT->DrawLine(D2D1::Point2F(cx - pxf(3.4f), cy - pxf(1.6f)), D2D1::Point2F(cx, cy + pxf(2.0f)), br.Get(),
                              sw, st.Get());
        theme.d2dRT->DrawLine(D2D1::Point2F(cx, cy + pxf(2.0f)), D2D1::Point2F(cx + pxf(3.4f), cy - pxf(1.6f)), br.Get(),
                              sw, st.Get());
    } else {
        bool primary = (d.CtlID == SettingsKeySave);
        COLORREF fg = !enabled ? muted : primary ? accentText : ink;
        if (primary && enabled) {
            COLORREF topC = pressed ? RGB(32, 96, 212) : hot ? RGB(48, 120, 242) : RGB(45, 117, 240);
            COLORREF botC = pressed ? RGB(40, 106, 224) : hot ? RGB(66, 138, 252) : RGB(58, 130, 246);
            fillGradientButton(0.0f, 0.0f, float(bw), float(bh), pxf(8.0f), topC, botC, pressed ? 0.08f : 0.16f);
        } else {
            COLORREF fill = !enabled ? bg : pressed ? tint : hot ? btnHover : card;
            COLORREF edge = !enabled ? line : hot ? muted : line;
            fillRoundRect(0.0f, 0.0f, float(bw), float(bh), pxf(8.0f), fill, edge, 1.0f, 1.0f);
        }
        drawText(name, fmtSemiBold.Get(), 0.0f, 0.0f, float(bw), float(bh), fg, DWRITE_TEXT_ALIGNMENT_CENTER);
    }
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

void showLanguageMenu(HWND w) {
    std::vector<PopupMenuItem> items;
    const auto &opts = tv::i18n::allOptions();
    for (size_t i = 0; i < opts.size(); ++i) {
        items.push_back({UINT(4000 + i), tv::i18n::languageLabel(model.language, opts[i].code),
                         opts[i].code == model.languagePreference, false});
    }
    RECT r{};
    GetWindowRect(dialogs.settingsLangCombo, &r);
    UINT choice = showPopupMenu(w, r.left, r.bottom + px(4), items);
    if (!w || !IsWindow(w)) return;
    if (choice >= 4000 && choice < 4000 + opts.size()) applyLanguagePreference(opts[choice - 4000].code);
}

void saveKeyFromDialog() {
    if (!dialogs.settingsWindow || dialogs.settingsKeyBusy || !dialogs.settingsSwitchOn) return;
    // Validate the exact typed value: fixed keys exclude spaces and are case-sensitive, so no trimming.
    const std::string key = utf8(getText(dialogs.settingsKeyEdit));
    if (!tv::isValidDirectKey(key)) {
        dialogs.settingsHintText = T(tv::i18n::Key::DirectKeyInvalid);
        dialogs.settingsHintError = true;
        InvalidateRect(dialogs.settingsWindow, nullptr, FALSE);
        return;
    }
    dialogs.settingsKeyBusy = true;
    dialogs.settingsPendingOp = SettingsPendingOp::SaveKey;
    dialogs.settingsHintText.clear();
    dialogs.settingsHintError = false;
    syncSettingsControls();
    HWND owner = window;
    std::thread([owner, key] {
        auto doc = tv::MutJsonDoc::object();
        doc.root().set("key", key);
        auto err = updateDirect(doc.dump());
        auto *ptr = err ? new std::wstring(*err) : nullptr;
        if (!PostMessageW(owner, settingsKeyDone, 1, (LPARAM)ptr)) delete ptr;
    }).detach();
}

void toggleFixedSwitchFromDialog() {
    if (!dialogs.settingsWindow || dialogs.settingsKeyBusy) return;
    const bool requestedOn = SendMessageW(dialogs.settingsFixedSwitch, BM_GETCHECK, 0, 0) == BST_CHECKED;
    if (requestedOn) {
        // Turning the switch on starts a draft only: real mode stays generated until a valid key is saved.
        dialogs.settingsDraftOn = !model.directFixedKey;
        dialogs.settingsSwitchOn = true;
        dialogs.settingsHintText.clear();
        dialogs.settingsHintError = false;
        syncSettingsControls();
        SetFocus(dialogs.settingsKeyEdit);
        return;
    }
    if (!model.directFixedKey) {
        // Draft was never saved: discarding it changes nothing on the host.
        dialogs.settingsDraftOn = false;
        dialogs.settingsSwitchOn = false;
        dialogs.settingsHintText.clear();
        dialogs.settingsHintError = false;
        resetSettingsKeyInput();
        syncSettingsControls();
        return;
    }
    // Turning off a saved fixed key immediately rotates to a generated code. The UI is optimistic; a failure
    // restores the switch/key editor in settingsKeyDone while the host keeps the existing fixed key.
    dialogs.settingsDraftOn = false;
    dialogs.settingsSwitchOn = false;
    dialogs.settingsHintText.clear();
    dialogs.settingsHintError = false;
    dialogs.settingsKeyBusy = true;
    dialogs.settingsPendingOp = SettingsPendingOp::RotateRandom;
    syncSettingsControls();
    HWND owner = window;
    std::thread([owner] {
        auto doc = tv::MutJsonDoc::object();
        doc.root().set("rotateToken", true);
        auto err = updateDirect(doc.dump());
        auto *ptr = err ? new std::wstring(*err) : nullptr;
        if (!PostMessageW(owner, settingsKeyDone, 0, (LPARAM)ptr)) delete ptr;
    }).detach();
}

void createSettingsControls(HWND w) {
    applySettingsDwmStyle(w);
    dialogs.settingsKeyBusy = false;
    dialogs.settingsSwitchOn = model.directFixedKey;
    dialogs.settingsDraftOn = false;
    dialogs.settingsPendingOp = SettingsPendingOp::None;
    dialogs.settingsReveal = false;
    dialogs.settingsHintText.clear();
    dialogs.settingsHintError = false;
    dialogs.settingsLangCombo = CreateWindowExW(0, L"BUTTON", tv::i18n::languageLabel(model.language, model.languagePreference).c_str(),
                                                WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 0, 0, 1, 1, w,
                                                (HMENU)(INT_PTR)SettingsLangCombo, GetModuleHandleW(nullptr), nullptr);
    dialogs.settingsFixedSwitch = CreateWindowExW(0, L"BUTTON", T(tv::i18n::Key::DirectKeySwitchLabel).c_str(),
                                                  WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX, 0, 0, 1, 1, w,
                                                  (HMENU)(INT_PTR)SettingsFixedSwitch, GetModuleHandleW(nullptr), nullptr);
    dialogs.settingsKeyEdit = CreateWindowExW(0, L"EDIT", L"",
                                              WS_CHILD | WS_VISIBLE | WS_TABSTOP | ES_PASSWORD | ES_AUTOHSCROLL, 0, 0, 1, 1, w,
                                              (HMENU)(INT_PTR)SettingsKeyEdit, GetModuleHandleW(nullptr), nullptr);
    SendMessageW(dialogs.settingsKeyEdit, EM_SETCUEBANNER, TRUE, (LPARAM)T(tv::i18n::Key::DirectKeyPlaceholder).c_str());
    SendMessageW(dialogs.settingsKeyEdit, EM_LIMITTEXT, 64, 0);
    dialogs.settingsKeySaveBtn = CreateWindowExW(0, L"BUTTON", T(tv::i18n::Key::DirectApplyBtn).c_str(),
                                                 WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 0, 0, 1, 1, w,
                                                 (HMENU)(INT_PTR)SettingsKeySave, GetModuleHandleW(nullptr), nullptr);
    dialogs.settingsRevealBtn = CreateWindowExW(0, L"BUTTON", T(tv::i18n::Key::DirectKeyRevealCheck).c_str(),
                                                WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 0, 0, 1, 1, w,
                                                (HMENU)(INT_PTR)SettingsKeyReveal, GetModuleHandleW(nullptr), nullptr);
    dialogs.settingsDoneBtn = CreateWindowExW(0, L"BUTTON", T(tv::i18n::Key::SettingsDoneBtn).c_str(),
                                              WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_OWNERDRAW, 0, 0, 1, 1, w,
                                              (HMENU)(INT_PTR)SettingsDone, GetModuleHandleW(nullptr), nullptr);
    dialogs.settingsConfirmSwitch = CreateWindowExW(0, L"BUTTON", T(tv::i18n::Key::SecurityConfirmLabel).c_str(),
                                                    WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX, 0, 0, 1, 1, w,
                                                    (HMENU)(INT_PTR)SettingsConfirmSwitch, GetModuleHandleW(nullptr), nullptr);
    dialogs.settingsLockSwitch = CreateWindowExW(0, L"BUTTON", T(tv::i18n::Key::SecurityLockLabel).c_str(),
                                                 WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX, 0, 0, 1, 1, w,
                                                 (HMENU)(INT_PTR)SettingsLockSwitch, GetModuleHandleW(nullptr), nullptr);
    for (HWND h : {dialogs.settingsLangCombo, dialogs.settingsKeySaveBtn, dialogs.settingsRevealBtn,
                   dialogs.settingsDoneBtn}) {
        SetWindowSubclass(h, hoverProc, 1, 0);
    }
    SetWindowSubclass(dialogs.settingsFixedSwitch, hoverProc, 1, 0);
    SetWindowSubclass(dialogs.settingsFixedSwitch, settingsSwitchProc, 2, 0);
    for (HWND h : {dialogs.settingsConfirmSwitch, dialogs.settingsLockSwitch}) {
        SetWindowSubclass(h, hoverProc, 1, 0);
        SetWindowSubclass(h, settingsSwitchProc, 2, 0);
    }
    dialogs.settingsSecurityBusy = false;
    layoutSettingsControls(w, GetDpiForWindow(w));
}

} // namespace

void resetSettingsKeyInput() {
    if (!dialogs.settingsWindow) return;
    if (dialogs.settingsKeyEdit) {
        SetWindowTextW(dialogs.settingsKeyEdit, L"");
        setEditPassword(dialogs.settingsKeyEdit, true);
    }
    dialogs.settingsReveal = false;
    if (dialogs.settingsRevealBtn) InvalidateRect(dialogs.settingsRevealBtn, nullptr, FALSE);
}

// Sync the dialog when it opens, when the relevant host status changes, and after local edits.
// Enable and show controls based on the current model and any unsaved key draft.
void syncSettingsControls() {
    if (!dialogs.settingsWindow) return;
    const bool busy = dialogs.settingsKeyBusy;
    // Follow the host's real mode whenever no operation is in flight, plus any unsaved draft toggle.
    if (!busy) dialogs.settingsSwitchOn = model.directFixedKey || dialogs.settingsDraftOn;
    const bool on = dialogs.settingsSwitchOn;
    if (dialogs.settingsLangCombo)
        SetWindowTextW(dialogs.settingsLangCombo, tv::i18n::languageLabel(model.language, model.languagePreference).c_str());
    if (dialogs.settingsFixedSwitch)
        SetWindowTextW(dialogs.settingsFixedSwitch, T(tv::i18n::Key::DirectKeySwitchLabel).c_str());
    if (dialogs.settingsKeySaveBtn)
        SetWindowTextW(dialogs.settingsKeySaveBtn, T(tv::i18n::Key::DirectApplyBtn).c_str());
    if (dialogs.settingsRevealBtn)
        SetWindowTextW(dialogs.settingsRevealBtn, T(tv::i18n::Key::DirectKeyRevealCheck).c_str());
    if (dialogs.settingsDoneBtn)
        SetWindowTextW(dialogs.settingsDoneBtn, T(tv::i18n::Key::SettingsDoneBtn).c_str());
    if (dialogs.settingsConfirmSwitch)
        SetWindowTextW(dialogs.settingsConfirmSwitch, T(tv::i18n::Key::SecurityConfirmLabel).c_str());
    if (dialogs.settingsLockSwitch)
        SetWindowTextW(dialogs.settingsLockSwitch, T(tv::i18n::Key::SecurityLockLabel).c_str());
    if (dialogs.settingsKeyEdit)
        SendMessageW(dialogs.settingsKeyEdit, EM_SETCUEBANNER, TRUE, (LPARAM)T(tv::i18n::Key::DirectKeyPlaceholder).c_str());
    if (dialogs.settingsFixedSwitch)
        SendMessageW(dialogs.settingsFixedSwitch, BM_SETCHECK, on ? BST_CHECKED : BST_UNCHECKED, 0);
    if (dialogs.settingsKeyEdit) ShowWindow(dialogs.settingsKeyEdit, on ? SW_SHOWNA : SW_HIDE);
    if (dialogs.settingsKeySaveBtn) ShowWindow(dialogs.settingsKeySaveBtn, on ? SW_SHOWNA : SW_HIDE);
    if (dialogs.settingsRevealBtn) ShowWindow(dialogs.settingsRevealBtn, on ? SW_SHOWNA : SW_HIDE);
    if (dialogs.settingsFixedSwitch)
        EnableWindow(dialogs.settingsFixedSwitch, !busy && (!model.directFixedKey || model.reachable));
    if (dialogs.settingsKeySaveBtn) EnableWindow(dialogs.settingsKeySaveBtn, !busy && on && model.reachable);
    if (dialogs.settingsRevealBtn) EnableWindow(dialogs.settingsRevealBtn, !busy && on);
    if (dialogs.settingsKeyEdit) EnableWindow(dialogs.settingsKeyEdit, !busy && on);
    if (dialogs.settingsDoneBtn) EnableWindow(dialogs.settingsDoneBtn, TRUE);
    if (dialogs.settingsLangCombo) EnableWindow(dialogs.settingsLangCombo, TRUE);
    // Security switches mirror the host's persisted state; a click already flipped the checkbox, so while a
    // write is in flight the box keeps the requested value instead of snapping back to the stale model.
    const bool secBusy = dialogs.settingsSecurityBusy;
    if (dialogs.settingsConfirmSwitch) {
        if (!secBusy) SendMessageW(dialogs.settingsConfirmSwitch, BM_SETCHECK, model.confirmConnections ? BST_CHECKED : BST_UNCHECKED, 0);
        EnableWindow(dialogs.settingsConfirmSwitch, model.reachable && !secBusy);
        InvalidateRect(dialogs.settingsConfirmSwitch, nullptr, FALSE);
    }
    if (dialogs.settingsLockSwitch) {
        if (!secBusy) SendMessageW(dialogs.settingsLockSwitch, BM_SETCHECK, model.lockOnControlEnd ? BST_CHECKED : BST_UNCHECKED, 0);
        EnableWindow(dialogs.settingsLockSwitch, model.reachable && !secBusy);
        InvalidateRect(dialogs.settingsLockSwitch, nullptr, FALSE);
    }
    if (dialogs.settingsFixedSwitch) InvalidateRect(dialogs.settingsFixedSwitch, nullptr, FALSE);
    InvalidateRect(dialogs.settingsWindow, nullptr, FALSE);
}

void openSettingsDialog() {
    if (dialogs.settingsWindow) {
        SetForegroundWindow(dialogs.settingsWindow);
        return;
    }
    RECT r{};
    GetWindowRect(mainWindow, &r);
    MONITORINFO mi{sizeof mi};
    GetMonitorInfoW(MonitorFromWindow(mainWindow, MONITOR_DEFAULTTONEAREST), &mi);
    int w = std::min<int>(px(kSettingsW), mi.rcWork.right - mi.rcWork.left);
    int h = std::min<int>(px(kSettingsH), mi.rcWork.bottom - mi.rcWork.top);
    int x = std::clamp<int>((r.left + r.right - w) / 2, mi.rcWork.left, mi.rcWork.right - w);
    int y = std::clamp<int>((r.top + r.bottom - h) / 2, mi.rcWork.top, mi.rcWork.bottom - h);
    dialogs.settingsWindow = CreateWindowExW(WS_EX_TOOLWINDOW, settingsClass, L"", WS_POPUP | WS_CLIPCHILDREN,
                                             x, y, w, h, mainWindow, nullptr, GetModuleHandleW(nullptr), nullptr);
    if (dialogs.settingsWindow) {
        // WM_CREATE runs before settingsWindow is assigned; sync before showing the dialog.
        syncSettingsControls();
        ShowWindow(dialogs.settingsWindow, SW_SHOW);
    }
}

void applyLanguagePreference(const std::string &pref) {
    const std::string norm = tv::i18n::normalizePreference(pref);
    if (norm == model.languagePreference) return;
    model.languagePreference = norm;
    // Resolve in the panel process so "Follow System" follows the signed-in user's Windows UI language.
    model.language = tv::i18n::resolveLanguage(norm);
    if (dialogs.settingsLangCombo)
        SetWindowTextW(dialogs.settingsLangCombo, tv::i18n::languageLabel(model.language, norm).c_str());
    render();
    HWND owner = window;
    std::thread([owner, norm] {
        const bool ok = panel::saveLanguagePreference(norm);
        PostMessageW(owner, languageSaved, ok ? 1 : 0, 0);
    }).detach();
}

void toggleSecuritySetting(int id) {
    if (!dialogs.settingsWindow || dialogs.settingsSecurityBusy) return;
    const HWND sw = id == SettingsConfirmSwitch ? dialogs.settingsConfirmSwitch : dialogs.settingsLockSwitch;
    if (!sw || !IsWindowEnabled(sw)) return;
    // BS_AUTOCHECKBOX already flipped the state; send the requested value through the local-only settings route.
    const bool value = SendMessageW(sw, BM_GETCHECK, 0, 0) == BST_CHECKED;
    dialogs.settingsSecurityBusy = true;
    syncSettingsControls();
    HWND owner = window;
    std::thread([owner, id, value] {
        auto doc = tv::MutJsonDoc::object();
        doc.root().set(id == SettingsConfirmSwitch ? "confirmConnections" : "lockOnControlEnd", value);
        const bool ok = panel::postSettings(doc.dump());
        PostMessageW(owner, securitySettingDone, ok ? 1 : 0, LPARAM((id << 1) | (value ? 1 : 0)));
    }).detach();
}

void securitySettingFinished(bool ok, int id, bool value) {
    dialogs.settingsSecurityBusy = false;
    if (!window || !IsWindow(window)) return;
    if (ok) {
        if (id == SettingsConfirmSwitch) model.confirmConnections = value;
        else model.lockOnControlEnd = value;
    } else {
        MessageBoxW(dialogs.settingsWindow ? dialogs.settingsWindow : window, T(tv::i18n::Key::ErrSaveSecurity).c_str(),
                    T(tv::i18n::Key::AppTitle).c_str(), MB_ICONWARNING);
    }
    if (dialogs.settingsWindow) syncSettingsControls();
    refresh();
}

LRESULT CALLBACK settingsProc(HWND w, UINT msg, WPARAM a, LPARAM b) {
    switch (msg) {
    case WM_CREATE:
        createSettingsControls(w);
        return 0;
    case WM_NCHITTEST: {
        LRESULT hit = DefWindowProcW(w, msg, a, b);
        return hit == HTCLIENT ? HTCAPTION : hit;
    }
    case WM_DPICHANGED: {
        auto r = reinterpret_cast<const RECT *>(b);
        SetWindowPos(w, nullptr, r->left, r->top, r->right - r->left, r->bottom - r->top, SWP_NOZORDER);
        layoutSettingsControls(w, HIWORD(a));
        return 0;
    }
    case WM_CTLCOLOREDIT: {
        SetBkColor((HDC)a, theme.bg);
        SetTextColor((HDC)a, theme.ink);
        return (LRESULT)theme.surfaceBrush;
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT:
        paintSettings(w);
        return 0;
    case WM_DRAWITEM:
        drawSettingsButton(*(DRAWITEMSTRUCT *)b);
        return TRUE;
    case WM_COMMAND: {
        int id = LOWORD(a), code = HIWORD(a);
        // IsDialogMessage turns Enter pressed inside the key field into IDOK: treat it as "Apply".
        if (id == IDOK) { saveKeyFromDialog(); return 0; }
        if (code != BN_CLICKED) break;
        if (id == SettingsLangCombo) { showLanguageMenu(w); return 0; }
        if (id == SettingsFixedSwitch) { toggleFixedSwitchFromDialog(); return 0; }
        if (id == SettingsConfirmSwitch || id == SettingsLockSwitch) { toggleSecuritySetting(id); return 0; }
        if (id == SettingsKeySave) { saveKeyFromDialog(); return 0; }
        if (id == SettingsKeyReveal) {
            dialogs.settingsReveal = !dialogs.settingsReveal;
            setEditPassword(dialogs.settingsKeyEdit, !dialogs.settingsReveal);
            InvalidateRect(dialogs.settingsRevealBtn, nullptr, FALSE);
            return 0;
        }
        if (id == SettingsDone) {
            if (!dialogs.settingsKeyBusy) DestroyWindow(w);
            return 0;
        }
        break;
    }
    case WM_CLOSE:
        if (dialogs.settingsKeyBusy || dialogs.settingsSecurityBusy) return 0;
        DestroyWindow(w);
        return 0;
    case WM_DESTROY:
        if (dialogs.settingsKeyEdit) SetWindowTextW(dialogs.settingsKeyEdit, L"");
        if (dialogs.settingsEditFont) { DeleteObject(dialogs.settingsEditFont); dialogs.settingsEditFont = nullptr; }
        dialogs.settingsWindow = nullptr;
        dialogs.settingsLangCombo = nullptr;
        dialogs.settingsKeyEdit = nullptr;
        dialogs.settingsKeySaveBtn = nullptr;
        dialogs.settingsFixedSwitch = nullptr;
        dialogs.settingsRevealBtn = nullptr;
        dialogs.settingsDoneBtn = nullptr;
        dialogs.settingsConfirmSwitch = nullptr;
        dialogs.settingsLockSwitch = nullptr;
        dialogs.settingsSecurityBusy = false;
        // Closing discards any unsaved draft and leaves the real host mode untouched.
        dialogs.settingsKeyBusy = false;
        dialogs.settingsSwitchOn = false;
        dialogs.settingsDraftOn = false;
        dialogs.settingsPendingOp = SettingsPendingOp::None;
        dialogs.settingsReveal = false;
        dialogs.settingsHintText.clear();
        dialogs.settingsHintError = false;
        return 0;
    }
    return DefWindowProcW(w, msg, a, b);
}

} // namespace panel_ui
