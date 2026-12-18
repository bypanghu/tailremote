#pragma once
#include "Model.h"
#include "I18n.h"
#include "updater/Updater.h"
#include "VirtualDisplay.h"
#include <windowsx.h>
#include <commctrl.h>
#include <dwmapi.h>
#include <shellapi.h>
#include <shlwapi.h>
#include <shlobj.h>
#include <d2d1.h>
#include <dwrite.h>
#include <wrl/client.h>
#include "MiniQr.h"
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <optional>
#include <string>
#include <vector>

namespace panel_ui {

struct QrCode {
    uint8_t modules[MINIQR_BUF_LEN]{};
    int getSize() const { return miniqr_getSize(modules); }
    bool getModule(int x, int y) const { return miniqr_getModule(modules, x, y); }
    static QrCode encodeText(const char *text) {
        QrCode qr;
        if (text && !miniqr_encode(reinterpret_cast<const uint8_t *>(text),
                                   std::strlen(text), qr.modules)) {
            qr.modules[0] = 0;
        }
        return qr;
    }
};

using namespace panel;
using Microsoft::WRL::ComPtr;

constexpr wchar_t mainClass[] = L"TailRemote.NativePanel";
constexpr wchar_t portClass[] = L"TailRemote.PortPopover";
constexpr wchar_t vddClass[] = L"TailRemote.VddDialog";
constexpr wchar_t settingsClass[] = L"TailRemote.SettingsDialog";


constexpr UINT fetched = WM_APP + 1, discovered = WM_APP + 2, serviceDone = WM_APP + 3, directDone = WM_APP + 4,
               updateChecked = WM_APP + 5, updateStageMsg = WM_APP + 6, updateApplied = WM_APP + 7,
               directToggleStepDone = WM_APP + 8, vddStageMsg = WM_APP + 9, vddInstallDone = WM_APP + 10,
               vddActionDone = WM_APP + 11, triggerManualUpdateCheck = WM_APP + 20,
               triggerSilentUpdateCheck = WM_APP + 21, uiaActivateMsg = WM_APP + 22,
               wakeDone = WM_APP + 23, triggerOpenSettings = WM_APP + 24, settingsKeyDone = WM_APP + 25,
               languageSaved = WM_APP + 26, securitySettingDone = WM_APP + 27, approvalPosted = WM_APP + 28;

enum ID {
    QR = 10,
    Copy = 11,
    Login = 13,
    RemoteUnlock = 15,
    TabTailscale = 20,
    TabDirect = 21,
    DirToggle = 22,
    DirPortPill = 23,
    DirAddrCombo = 24,
    DirCopyBtn = 25,
    DirResetBtn = 26,
    DirQrBtn = 27,
    WinMinBtn = 28,
    WinCloseBtn = 29,
    FooterVersion = 30,
    TsOpenConsole = 31,
    TsCopyAiBtn = 32,
    DirCopyAiBtn = 33,
    WinSettingsBtn = 34,
    StatusLabel, SectionLabel, HostLabel, HintLabel, DirectTitle, DirectSubtitle, NoInterface,
    PeersTitle, EmptyLabel, FirstPeer
};
enum PortPopID { PortEdit = 151, PortApply = 152 };
enum VddID { VddInstall = 301, VddCancel = 302 };
// Child control ids of the Settings dialog (PanelSettings.cpp).
enum SettingsID {
    SettingsLangCombo = 401, SettingsKeyEdit = 402, SettingsKeySave = 403, SettingsFixedSwitch = 404,
    SettingsKeyReveal = 405, SettingsDone = 406, SettingsConfirmSwitch = 407, SettingsLockSwitch = 408
};

enum class SettingsPendingOp { None, SaveKey, RotateRandom };

enum class ShareTab { Tailscale, Direct };

constexpr int kRowH = 56;
constexpr int kHeaderH = 48;
constexpr int kFooterH = 46;
constexpr int kDefaultW = 520;
constexpr int kMinH = 400;
constexpr int kMaxAutoH = 620;
constexpr int kMaxH = 680;

struct ThemeState {
    ComPtr<ID2D1Factory> d2dFactory;
    ComPtr<ID2D1DCRenderTarget> d2dRT;
    ComPtr<ID2D1HwndRenderTarget> hwndRT;
    ID2D1RenderTarget *drawingTarget() const {
        return drawingPanel ? static_cast<ID2D1RenderTarget *>(hwndRT.Get()) : d2dRT.Get();
    }
    bool drawingPanel = false;
    ComPtr<IDWriteFactory> dwFactory;
    ComPtr<IDWriteTextFormat> fmtRegular, fmtMedium, fmtSemiBold, fmtSmall, fmtHost, fmtPeer, fmtMono,
        fmtTabMedium, fmtTabSemiBold;
    ComPtr<ID2D1Bitmap> cardShadowBmp, btnGlowBmp, greenGlowBmp, compactGlowBmp;
    int shadowDpi = 0;
    bool shadowDark = false;
    HBRUSH surfaceBrush = nullptr;
    bool highContrast = false;
    bool darkMode = false;
    int textScale = 100;
    int dpi = 96;
    COLORREF bg = 0, card = 0, line = 0, dividerLine = 0, ink = 0, muted = 0, accent = 0, accentHover = 0,
             accentText = 0, tint = 0, good = 0, goodPill = 0, goodText = 0, rowHover = 0,
             btnHover = 0, segTrack = 0, segSelected = 0, warnOrange = 0;
};

struct DialogState {
    HWND portWindow = nullptr, portEdit = nullptr, portApplyBtn = nullptr;
    HFONT portMonoFont = nullptr;
    std::wstring portHintText;
    bool portHintError = false;
    bool portApplying = false;

    std::optional<tv::updater::UpdateInfo> activeUpdateInfo;
    std::string activeUpdateCurrentVer;
    bool updateCheckBusy = false, updateApplyBusy = false;
    float updateSpinAngle = 0.0f;

    HWND vddWindow = nullptr, vddStatusLbl = nullptr, vddInstallBtn = nullptr, vddCancelBtn = nullptr;
    bool vddBusy = false;

    // Settings dialog (PanelSettings.cpp): language + Direct Network fixed key
    HWND settingsWindow = nullptr, settingsLangCombo = nullptr, settingsKeyEdit = nullptr, settingsKeySaveBtn = nullptr,
         settingsFixedSwitch = nullptr, settingsRevealBtn = nullptr, settingsDoneBtn = nullptr;
    HFONT settingsEditFont = nullptr;
    bool settingsKeyBusy = false;
    bool settingsSwitchOn = false; // visual switch: off = generated/random, on = fixed-key draft or saved fixed
    bool settingsDraftOn = false;  // switch on as an unsaved draft while the host is still in generated mode
    bool settingsReveal = false;
    bool settingsHintError = false;
    std::wstring settingsHintText; // hint / validation / result line under the key field ("" = default hint)
    SettingsPendingOp settingsPendingOp = SettingsPendingOp::None;
    // Security section of the Settings dialog (remote-session confirmation / lock on control end)
    HWND settingsConfirmSwitch = nullptr, settingsLockSwitch = nullptr;
    bool settingsSecurityBusy = false; // a security switch write is in flight

    // Sessions overlay and connection approval prompt (PanelSessions.cpp)
    HWND sessionsWindow = nullptr, approvalWindow = nullptr, approvalDenyBtn = nullptr, approvalAllowBtn = nullptr;
    bool approvalBusy = false;          // a decision for the shown prompt has been sent and is awaiting the host
    std::string approvalShownId;        // prompt currently on screen ("" = none)
    std::vector<RemoteSession> overlaySessions;
};

extern ThemeState theme;
extern DialogState dialogs;
extern Snapshot model;
extern HWND mainWindow;
extern HWND hotButton;
RECT controlScreenRect(int id);
extern ShareTab shareTab;

// Shared helpers implemented in Panel.cpp
std::wstring T(tv::i18n::Key k);
std::wstring getText(HWND h);
void refresh();
void render(bool forceLayout = false);
void resetRenderCache();
void sendDirectAction(std::string payload);
LRESULT CALLBACK hoverProc(HWND w, UINT msg, WPARAM a, LPARAM b, UINT_PTR, DWORD_PTR);

// Theme & Direct2D rendering implemented in PanelRender.cpp
int px(int n);
float pxf(float n);
D2D1_COLOR_F d2dColor(COLORREF c, float a = 1.0f);
ComPtr<ID2D1SolidColorBrush> makeBrush(COLORREF c, float a = 1.0f);
void ensureD2D();
void fillRoundRect(float x, float y, float w, float h, float r, COLORREF fill, COLORREF edge,
                   float edgeAlpha = 1.0f, float stroke = 1.0f);
void fillGradientButton(float x, float y, float w, float h, float r, COLORREF topCol, COLORREF botCol,
                        float highlightAlpha = 0.14f);
void ensureShadows();
void drawNineSliceShadow(ID2D1Bitmap *bmp, float x, float y, float w, float h, int cornerPx, int blurPx, float yOff);
void drawText(const std::wstring &text, IDWriteTextFormat *fmt, float x, float y, float w, float h, COLORREF color,
              DWRITE_TEXT_ALIGNMENT align = DWRITE_TEXT_ALIGNMENT_LEADING);
float measureTextWidth(const std::wstring &text, IDWriteTextFormat *fmt);
void updateQrFont(HWND popup);
ComPtr<ID2D1StrokeStyle> roundStroke();
void drawBrandIcon(float x, float y, float w, float h);
void drawLaptopTile(float x, float y, float w, float h, float radius, bool connectedTint = false, bool isDesktop = false);
void drawLinkIcon(float cx, float cy, COLORREF color);
void drawCheckIcon(float cx, float cy, COLORREF color);
void drawArrowUpRight(float cx, float cy, COLORREF color);
void drawCheckbox(float x, float y, float size, bool checked, bool hot, bool enabled);
void drawRotateIcon(float cx, float cy, COLORREF color);
void drawSlidersIcon(float cx, float cy, COLORREF color);
void drawUpdateArrowCircle(float cx, float cy, float r, COLORREF circleColor, COLORREF arrowColor);
void drawUpdateProgressRing(float cx, float cy, float r, bool determinate, float progress, float spinDeg,
                            COLORREF trackColor, COLORREF arcColor);
void drawToggleSwitch(float x, float y, float w, float h, float t, bool hot, bool enabled);
void initThemeColors();
void initThemeFonts();
void readTextScale();
void releaseRenderResources();

struct PopupMenuItem {
    UINT id = 0; // 0 = separator
    std::wstring label;
    bool checked = false;
    bool disabled = false;
};

// Dialog window procs & launchers implemented in PanelDialogs.cpp
UINT showPopupMenu(HWND owner, int screenX, int screenY, const std::vector<PopupMenuItem> &items);
LRESULT CALLBACK portProc(HWND w, UINT msg, WPARAM a, LPARAM b);
void openPortPopover();
void applyPortFromPopover();
LRESULT CALLBACK vddProc(HWND w, UINT msg, WPARAM a, LPARAM b);
void openVddDialog();
void triggerVirtualDisplayAction();
void startUpdateCheck(bool manual);
void startUpdateInstall();

// Settings dialog implemented in PanelSettings.cpp
LRESULT CALLBACK settingsProc(HWND w, UINT msg, WPARAM a, LPARAM b);
void openSettingsDialog();
// Applies a language choice ("system" or a supported code) to the panel immediately and persists it.
void applyLanguagePreference(const std::string &pref);
// Re-evaluates enabled/visible state of the Settings dialog's child controls from the model.
void syncSettingsControls();
// Clears the write-only key field and re-masks it (on save/rotate success or draft discard).
void resetSettingsKeyInput();
// Security section switches (PanelSettings.cpp): posts the new value through the local /api/settings route.
void toggleSecuritySetting(int id);
// Completion of that write (posted as securitySettingDone): ok, the SettingsID, the value sent.
void securitySettingFinished(bool ok, int id, bool value);

// Remote-session overlay implemented in PanelSessions.cpp
LRESULT CALLBACK sessionsOverlayProc(HWND w, UINT msg, WPARAM a, LPARAM b);
LRESULT CALLBACK approvalProc(HWND w, UINT msg, WPARAM a, LPARAM b);
// Reconciles the floating windows with the latest status snapshot (called from apply()).
void syncSessionOverlays();
// Destroys the overlay windows (main window teardown).
void shutdownSessionOverlays();
// Per-second tick for durations and the prompt countdown.
void overlayTick();
// Completion of a posted approval decision (wparam ok).
void sessionOverlayRequestDone(UINT msg, WPARAM ok);

} // namespace panel_ui
