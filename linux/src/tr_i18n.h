#pragma once

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/*
 * Native Hub UI localization for Linux / Omarchy.
 *
 * Mirrors the Windows tray/panel I18n model: a persisted preference of "system" or one of
 * the 8 supported language codes, resolved to a concrete code for string lookup. Every
 * language table is a NUL-separated blob with exactly one entry per tr_i18n_key_t.
 */

#define TR_I18N_LANG_COUNT 9
#define TR_I18N_LANG_MAX   16

typedef enum {
    TR_I18N_KEY_STATUS_OFFLINE = 0,
    TR_I18N_KEY_STATUS_NO_DISPLAY,
    TR_I18N_KEY_STATUS_READY,
    TR_I18N_KEY_STATUS_CONNECTED_FMT,      /* "{n} connected" */
    TR_I18N_KEY_TAB_TAILSCALE,
    TR_I18N_KEY_TAB_LAN_VPN,
    TR_I18N_KEY_SHARE_THIS_DEVICE,
    TR_I18N_KEY_HINT_TS_SIGNIN,
    TR_I18N_KEY_HINT_TS_NOT_INSTALLED,
    TR_I18N_KEY_HINT_TS_NOT_RUNNING,
    TR_I18N_KEY_HINT_TS_ATTENTION,
    TR_I18N_KEY_HINT_TS_SCAN_OR_COPY,
    TR_I18N_KEY_HINT_TS_NOT_CONNECTED,
    TR_I18N_KEY_BTN_COPY_LINK,
    TR_I18N_KEY_BTN_COPIED,
    TR_I18N_KEY_BTN_FIX_AI,
    TR_I18N_KEY_BTN_COPY_PROMPT_AI,
    TR_I18N_KEY_DIRECT_NETWORK,
    TR_I18N_KEY_DIRECT_NEEDS_ATTENTION,
    TR_I18N_KEY_DIRECT_SUB_ACTIVE,
    TR_I18N_KEY_DIRECT_SUB_INACTIVE,
    TR_I18N_KEY_DIRECT_NO_NETWORK,
    TR_I18N_KEY_MY_DEVICES,
    TR_I18N_KEY_DEVICES_SCANNING,
    TR_I18N_KEY_DEVICES_EMPTY,
    TR_I18N_KEY_PEER_CONTROLLING,
    TR_I18N_KEY_PEER_ONLINE,
    TR_I18N_KEY_PEER_MS_FMT,               /* "{n} ms" */
    TR_I18N_KEY_PEER_MS_DERP_FMT,          /* "{n} ms · DERP ({relay})" */
    TR_I18N_KEY_PEER_DERP_FMT,             /* "DERP ({relay})" */
    TR_I18N_KEY_PEER_OFFLINE_AT_FMT,       /* "Offline · {time}" */
    TR_I18N_KEY_TIME_JUST_NOW,
    TR_I18N_KEY_TIME_MIN_AGO_FMT,          /* "{n}m ago" */
    TR_I18N_KEY_TIME_HOUR_AGO_FMT,         /* "{n}h ago" */
    TR_I18N_KEY_TIME_DAY_AGO_FMT,          /* "{n}d ago" */
    TR_I18N_KEY_PEER_OFFLINE,
    TR_I18N_KEY_BTN_CONNECTING,
    TR_I18N_KEY_BTN_SHOW,
    TR_I18N_KEY_BTN_CONNECT,
    TR_I18N_KEY_BTN_WAKING,
    TR_I18N_KEY_BTN_WAKE,
    TR_I18N_KEY_UPDATE_FMT,                /* "Update · v{version}" */
    TR_I18N_KEY_LAUNCH_AT_LOGIN,
    TR_I18N_KEY_SETTINGS,
    TR_I18N_KEY_SETTINGS_TITLE,
    TR_I18N_KEY_SETTINGS_DONE,
    TR_I18N_KEY_LANGUAGE,
    TR_I18N_KEY_LANG_FOLLOW_SYSTEM,
    TR_I18N_KEY_ACCESS_KEY,                /* "Direct Network Key" */
    TR_I18N_KEY_ACCESS_CODE_FMT,           /* "Code {code}" */
    TR_I18N_KEY_ACCESS_KEY_CUSTOM_SET,
    TR_I18N_KEY_ACCESS_KEY_SET_BTN,
    TR_I18N_KEY_ACCESS_KEY_CHANGE_BTN,
    TR_I18N_KEY_ACCESS_KEY_RESET_BTN,
    TR_I18N_KEY_ACCESS_KEY_INPUT_HINT,
    TR_I18N_KEY_ACCESS_KEY_PLACEHOLDER,
    TR_I18N_KEY_ACCESS_KEY_SAVE,
    TR_I18N_KEY_ACCESS_KEY_CANCEL,
    TR_I18N_KEY_ACCESS_KEY_SHARE_HINT,
    TR_I18N_KEY_ACCESS_KEY_HOST_OFFLINE,
    TR_I18N_KEY_ACCESS_KEY_INVALID,
    TR_I18N_KEY_ACCESS_KEY_SAVED,
    TR_I18N_KEY_ACCESS_KEY_RESET_DONE,
    TR_I18N_KEY_TOAST_DEVICES_REFRESHED,
    TR_I18N_KEY_TOAST_OPENED_AI_FMT,       /* "Opened {cli} to troubleshoot" */
    TR_I18N_KEY_TOAST_AI_CLI,
    TR_I18N_KEY_TOAST_COPIED_PROMPT_AI,
    TR_I18N_KEY_TOAST_CLIPBOARD_FAILED,
    TR_I18N_KEY_TOAST_INSTALL_WLCLIP,
    TR_I18N_KEY_TOAST_NO_SHARE_URL,
    TR_I18N_KEY_TOAST_NO_DIRECT_URL,
    TR_I18N_KEY_TOAST_START_HOST_DIRECT,
    TR_I18N_KEY_TOAST_DIRECT_UPDATE_FAILED,
    TR_I18N_KEY_TOAST_PORT_INVALID,
    TR_I18N_KEY_TOAST_HOST_NOT_RUNNING,
    TR_I18N_KEY_TOAST_PORT_UPDATE_FAILED,
    TR_I18N_KEY_TOAST_PORT_UPDATED,
    TR_I18N_KEY_TOAST_ROTATE_FAILED,
    TR_I18N_KEY_TOAST_TOKEN_ROTATED,
    TR_I18N_KEY_TOAST_AUTOSTART_FAILED,
    TR_I18N_KEY_TOAST_OPENING_TERMINAL_UPDATE,
    TR_I18N_KEY_TOAST_NO_UPDATE_CMD,
    TR_I18N_KEY_TOAST_COPIED_UPDATE_CMD,
    TR_I18N_KEY_TOAST_UPDATE_LAUNCH_FAILED,
    TR_I18N_KEY_TOAST_UP_TO_DATE_FMT,      /* "TailRemote v{version} — Up to date" */
    TR_I18N_KEY_TOAST_LANGUAGE_UPDATED,
    TR_I18N_KEY_PEER_WAKE_SENT,
    TR_I18N_KEY_PEER_WAKE_SENT_VIA_FMT,    /* "Wake sent via {host}" */
    TR_I18N_KEY_PEER_WAKE_FAILED,
    TR_I18N_KEY_PEER_OUT_OF_MEMORY,
    TR_I18N_KEY_PEER_WAKE_WORKER_FAILED,
    TR_I18N_KEY_ACCESS_KEY_RANDOM,         /* "Random" */
    TR_I18N_KEY_ACCESS_KEY_FIXED,          /* "Fixed" */
    TR_I18N_KEY_SECURITY,
    TR_I18N_KEY_SEC_APPROVE_CONTROL,
    TR_I18N_KEY_SEC_APPROVE_HINT,          /* ask before non-fixed-key connections can control */
    TR_I18N_KEY_SEC_LOCK_AFTER,
    TR_I18N_KEY_SEC_LOCK_HINT,
    TR_I18N_KEY_SEC_REQUEST_FMT,           /* "Control request from {ip}" */
    TR_I18N_KEY_SEC_REQUEST_HINT,          /* "Waiting for your approval · {sec}s" */
    TR_I18N_KEY_SEC_APPROVE,
    TR_I18N_KEY_SEC_DENY,
    TR_I18N_KEY_TOAST_SEC_UPDATED,
    TR_I18N_KEY_TOAST_SEC_UPDATE_FAILED,
    TR_I18N_KEY_TOAST_APPROVAL_GONE,
    TR_I18N_KEY_TOAST_APPROVAL_FAILED,
    TR_I18N_KEY_OVERLAY_TITLE,             /* "Remote sessions" */
    TR_I18N_KEY_OVERLAY_VIEW,              /* "View only" */
    TR_I18N_KEY_OVERLAY_CONTROL,           /* "Control" */
    TR_I18N_KEY_OVERLAY_CONNECTING,        /* "Connecting…" */
    TR_I18N_KEY_COUNT
} tr_i18n_key_t;

/* Concrete language codes in table order: en, zh-Hans, zh-Hant, ja, ko, de, fr, es, pt. */
const char *tr_i18n_language_code(int index);

/* Native display name ("English", "简体中文", ...). Returns NULL for bad indexes. */
const char *tr_i18n_language_label(const char *code);

/* True when code is one of the 8 concrete language codes ("en", "zh-Hans", ...). */
bool tr_i18n_is_supported_language(const char *code);

/* Maps a raw locale tag (e.g. "zh_TW.UTF-8", "pt-BR", "ja_JP") to a supported code, or NULL. */
const char *tr_i18n_match_locale(const char *tag);

/* Normalizes a saved preference: "system" (also for NULL/empty/unknown) or a supported code. */
bool tr_i18n_normalize_preference(const char *pref, char *out, size_t cap);

/* Detects the desktop language from LANGUAGE / LC_ALL / LC_MESSAGES / LANG (fallback "en"). */
void tr_i18n_detect_system_language(char *out, size_t cap);

/* Resolves "system" or a concrete preference into a concrete code (never "system"). */
void tr_i18n_resolve_language(const char *pref, char *out, size_t cap);

/* Looks up a localized UTF-8 string. Unknown languages or keys fall back to English. */
const char *tr_i18n_tr(const char *lang, tr_i18n_key_t key);

/* Replaces every "{token}" in tmpl with value. Returns false if the output was truncated. */
bool tr_i18n_format(char *out, size_t cap, const char *tmpl, const char *token, const char *value);

/* Convenience: look up a formatted string. */
bool tr_i18n_trf(char *out, size_t cap, const char *lang, tr_i18n_key_t key,
                 const char *token, const char *value);

/* Runtime integrity check used by tests: every table has exactly TR_I18N_KEY_COUNT entries.
 * Returns the number of malformed tables. */
int tr_i18n_validate_tables(void);

#ifdef __cplusplus
}
#endif
