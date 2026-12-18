#pragma once
#include <string>
#include <string_view>
#include <vector>

namespace tv::i18n {

struct LanguageOption {
    const char* code;       // "system", "en", "zh-Hans", "zh-Hant", "ja", "ko", "de", "fr", "es", "pt"
    const wchar_t* label;   // Native display name (for "system", use localized followSystem label)
};

// Manual language preference persisted by the host (see tv::languagePreference / tv::saveSettings).
constexpr std::string_view kLanguageFollowSystem = "system";

enum class Key {
    // Tray & general
    AppTitle,
    TrayOpen,
    TrayUpdateAvailableFmt, // "Update Available (v{version})…"
    TrayQuit,

    // Panel header & status
    StatusStarting,
    StatusOffline,
    StatusNoDisplay,
    StatusReady,
    StatusConnectedFmt, // "{n} connected"

    // Share This PC card
    SectionShareThisPc,
    ThisPc,
    HintStartingHost,
    HintWaitingHost,
    HintScanOrCopy,
    HintConnectingTailscale,
    HintConnectDisplay,
    BtnCopyLink,
    BtnCopied,

    // Direct Network pill & inline card & port popover
    DirectCardTitle,
    DirectSubtitleInactive,
    DirectSubtitleActive,
    DirectPortTooltip,
    DirectPortPopoverTitle,
    DirectPortHint,
    DirectApplyBtn,
    DirectRotateTooltip,
    DirectInvalidPort,

    // My Devices section
    SectionMyDevices,
    DevicesLooking,
    DevicesEmpty,
    DeviceOnline,
    DeviceLastSeenOnline,
    DeviceConnectBtn,
    DeviceConnected,
    DeviceControlling,
    DeviceShowBtn,
    DeviceAccessibleOnlineFmt,   // "Connect to {name}, online"
    DeviceAccessibleLastSeenFmt, // "Connect to {name}, last seen online"

    // Footer & settings
    RemoteUnlockLabel,
    RemoteUnlockTooltip,
    LaunchAtLoginLabel,
    LanguageFollowSystem,

    // Auto-update UI
    UpdateCheckMenu,
    UpdateAvailableTitle,
    UpdateUpToDateTitle,
    UpdateUpToDateBodyFmt, // "You're up to date! TailRemote {version} is the latest version."
    UpdateDownloading,
    UpdateVerifying,
    UpdateInstalling,

    // Virtual Display UI
    VddAddMenu,
    VddRemoveMenu,
    VddDialogTitle,
    VddDialogBody,
    VddInstallBtn,
    VddCancelBtn,
    VddDownloading,
    VddVerifying,
    VddInstalling,

    // Native Installer UI
    InstSubtitle,
    InstRemoteUnlockOpt,
    InstDesktopShortcutOpt,
    InstChangeFolder,
    InstPrivacyLink,
    InstInstallBtn,
    InstInstalling,
    InstDoneTitle,
    InstOpenBtn,
    InstUninstallTitle,
    InstUninstallBody,
    InstUninstallBtn,
    InstUninstalling,
    InstUninstallDone,
    InstCloseBtn,

    // Tailscale HTTPS guide
    TailscaleHttpsRequired,
    TailscaleOpenConsole,

    // AI troubleshooting
    AiCopyBtn,
    AiCopiedBtn,

    // Wake-on-LAN
    DeviceOffline,
    DeviceWakeBtn,
    DeviceWakeSentViaFmt,
    DeviceWakeNoRelay,
    DeviceWakeFailed,

    TimeJustNow,
    TimeMinAgoFmt,
    TimeHourAgoFmt,
    TimeDayAgoFmt,

    // Settings dialog (header sliders button / tray) and Direct Network fixed key
    SettingsTitle,              // "Settings" (sliders tooltip, tray item, dialog title)
    SettingsLanguageLabel,      // "Language"
    SettingsDirectKeyLabel,     // "Direct Network passcode"
    DirectKeyStatusGenerated,   // "Using a generated 6-character code. Share links include it."
    DirectKeyStatusFixed,       // "Using a fixed key. Share links open the passcode prompt instead."
    DirectKeyPlaceholder,       // "Enter a fixed key" (edit cue banner)
    DirectKeyHint,              // "6–32 printable ASCII characters without spaces (case-sensitive). …"
    DirectKeyInvalid,           // "Key must be 6–32 printable ASCII characters without spaces."
    DirectKeySwitchLabel,       // "Fixed key" (accessible label of the off=generated / on=fixed switch)
    DirectKeyRevealCheck,       // "Show key"
    DirectKeySavedFixed,        // "Fixed key saved. Previous codes, links and sessions no longer work."
    DirectKeySavedGenerated,    // "Switched to a generated code. Previous links and sessions no longer work."
    SettingsDoneBtn,            // "Done"
    DirectKeyStatusDraft,       // "Enter and save a key to switch." (switch on, key not saved yet)

    // Remote session security: Settings dialog section, floating sessions overlay, connection approval prompt
    SettingsSecurityLabel,      // "Security"
    SecurityConfirmLabel,       // "Confirm remote connections"
    SecurityConfirmHint,        // "Ask before viewers connecting with a rotating code or through Tailscale start a session. Fixed keys are exempt."
    SecurityLockLabel,          // "Lock this PC when remote control ends"
    SecurityLockHint,           // "Locks Windows a few seconds after the last remote session that had control disconnects."
    SessionsPanelTitle,         // "Remote sessions"
    SessionsModeControl,        // "Control"
    SessionsModeView,           // "View only"
    SessionsConnecting,         // "Connecting…"
    SessionsSinceFmt,           // "since {time}"
    SessionsDirectNetwork,      // "Direct Network"
    SessionsTailscale,          // "Tailscale"
    ApprovalTitle,              // "Remote connection request"
    ApprovalBodyFmt,            // "{peer} wants to connect to this PC. Allowing it may enable remote control."
    ApprovalPausedHint,         // "Remote input is paused until you decide."
    ApprovalAllowBtn,           // "Allow"
    ApprovalDenyBtn,            // "Deny"
    ApprovalExpiresFmt,         // "Expires in {n} s"

    // English-only technical errors (non-English tables omit these and fall back to kEn)
    DirectStatusNoInterface,
    DevicesLoadFailed,
    ErrClipboardBusy,
    ErrOpenBrowser,
    ErrUpdateLogin,
    ErrEnableRemoteUnlock,
    ErrDisableRemoteUnlock,
    UpdateCheckFailedTitle,
    UpdateCheckFailedBodyFmt, // "Could not check for updates: {error}"
    VddFailedTitle,
    VddFailedBodyFmt, // "Could not set up virtual display: {error}"
    AiDirectFailed,
    AiTailscaleFailed,
    DirectKeySaveFailedFmt, // "Could not save the Direct Network key: {error}"
    ErrSaveLanguage,        // "Could not save the language setting. Check the host and try again."
    ErrSaveSecurity,        // "Could not save the security setting. Check the host and try again."

    Count
};

// Returns all selector options: "system" (Follow System) followed by the supported language codes.
const std::vector<LanguageOption>& allOptions();

// Returns true if code is one of the concrete language codes ("en", "zh-Hans", ...).
bool isSupportedLanguage(std::string_view code);

// Normalizes a saved preference ("system" or a concrete code). Unknown values fall back to "system".
std::string normalizePreference(std::string_view pref);

// Detects the Windows UI language and maps it to one of the concrete codes (fallback "en").
std::string detectSystemLanguage();

// Resolves a preference ("system" or concrete code) into one of the concrete codes. Never returns "system".
std::string resolveLanguage(std::string_view pref);

// Display label for a preference in the given UI language: localized "Follow System" or the native name.
std::wstring languageLabel(std::string_view lang, std::string_view pref);

// Looks up a localized wide string for the given concrete (or preference) language code.
std::wstring tr(std::string_view lang, Key key);

// Replaces {token} in template string with replacement value.
std::wstring format(std::wstring tmpl, std::wstring_view token, std::wstring_view value);

// UTF-8 / UTF-16 helpers
std::wstring toWide(std::string_view utf8);
std::string toUtf8(std::wstring_view wide);

} // namespace tv::i18n
