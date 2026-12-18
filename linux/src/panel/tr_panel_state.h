#pragma once

#include "MiniQr.h"
#include "tr_i18n.h"
#include "tr_panel.h"
#include "tr_settings.h"
#include "tr_tailscale.h"
#include "wol/tr_wol.h"

#ifndef TAILREMOTE_VERSION
#define TAILREMOTE_VERSION "2.0.0"
#endif

typedef enum {
    TR_TAB_TAILSCALE = 0,
    TR_TAB_DIRECT = 1,
} tr_share_tab_t;

/* Longest user-chosen Direct Network key (6..32 printable non-space ASCII) + NUL. */
#define TR_PANEL_KEY_MAX_LEN 32
#define TR_PANEL_KEY_BUF_MAX (TR_PANEL_KEY_MAX_LEN + 1)

/* A remote control request waiting for a local decision (host-side approval). */
typedef struct {
    uint64_t id;
    char client_ip[64];
    int64_t remaining_ms;
} tr_panel_pending_approval_t;

typedef struct {
    char id[128];
    char hostname[128];
    char dns[256];
    char ipv4[64];
    char ipv6[64];
    char url[300];
    char relay[64];
    tr_lan_iface_t wol_lans[TR_WOL_MAX_PEER_LANS];
    size_t wol_lan_count;
    bool online;
    bool viewing;
    bool incoming;
    bool is_relayed;
    bool can_wake;
    bool is_desktop;
    int latency_ms; /* < 0 if unknown */
    int probe_misses;
    int64_t last_seen_epoch;

    /* Transient UI states matching macOS / Windows Hub */
    int64_t connecting_until_ms;
    int64_t waking_until_ms;
    int64_t copied_until_ms;
    char pending_wake_feedback[96];
    bool pending_wake_is_err;
    char wake_feedback[96];
    bool wake_feedback_is_err;
    int64_t wake_feedback_until_ms;
} tr_panel_peer_t;

typedef struct {
    char hostname[128];
    char url[300];
    char version[64];
    char network_error[192];
    bool host_running;
    uint16_t host_port;
    int active_sessions;
    int display_count;
    bool launch_at_login;

    /* Share tab & Direct Network (LAN / VPN) */
    tr_share_tab_t share_tab;
    bool direct_enabled;
    uint16_t direct_port;
    char direct_token[64];
    char direct_addrs[8][64];
    size_t direct_addr_count;
    size_t direct_addr_index;
    char direct_url[300];
    uint8_t direct_qr_buf[MINIQR_BUF_LEN];
    bool direct_qr_valid;
    char direct_qr_url[300];
    int64_t direct_copied_until_ms;
    char direct_error[128];
    bool port_editing;
    char port_buf[8];
    bool port_err;

    /* True when the active Direct Network credential is a user-chosen fixed key.
     * The key itself is never held or displayed by the panel: share links are the
     * bare base URL and viewers are prompted for the key. */
    bool direct_fixed_key;

    /* Settings disclosure (sliders button in the header) */
    bool settings_open;
    bool lang_open;                       /* language option list expanded */
    /* Fixed-key switch draft: turning the switch on while real mode is Random only
     * opens the editor; the host activates Fixed when a valid key is saved. Closing
     * settings discards this draft and clears key_buf. */
    bool key_fixed_draft;
    char key_buf[TR_PANEL_KEY_BUF_MAX];   /* typed key; cleared on close/save */
    bool key_err;
    char lang_pref[TR_I18N_LANG_MAX];     /* normalized preference: "system" or a concrete code */
    char lang[TR_I18N_LANG_MAX];          /* resolved concrete UI language */

    /* Security (local-only /api/status + /api/security) */
    bool sec_require_approval;            /* local confirmation before non-fixed-key control */
    bool sec_lock_after_control;          /* lock after the last remote controller leaves */
    tr_panel_pending_approval_t pending_approvals[4];
    size_t pending_approval_count;
    int64_t pending_approval_at_ms;       /* monotonic time the remaining_ms values were read */

    /* Cached AI CLI detection for One-Click Fix with AI */
    bool has_ai_cli;
    char ai_cli_name[32];

    tr_panel_peer_t peers[TR_TS_MAX_PEERS];
    size_t peer_count;
    bool peers_scanning;
    char incoming_ips[16][64];
    size_t incoming_ip_count;

    uint8_t qr_buf[MINIQR_BUF_LEN];
    bool qr_valid;
    char qr_url[300];

    /* In-app update notification */
    bool update_available;
    char update_latest[64];
    char update_notes[512];
    char update_release_url[320];
    char update_pkg_url[320];

    int64_t copied_until_ms;
    char toast_text[128];
    int64_t toast_until_ms;
} tr_panel_state_t;

static inline bool tr_panel_key_switch_on(const tr_panel_state_t *st) {
    return st && (st->direct_fixed_key || st->key_fixed_draft);
}

int64_t tr_panel_monotonic_ms(void);
void tr_panel_key_discard_draft(tr_panel_state_t *st);
char *tr_panel_build_fixed_key_payload(const char *key, size_t *out_len);
void tr_panel_update_direct_url_and_qr(tr_panel_state_t *st);
bool tr_panel_autostart_set_enabled(bool enable);
void tr_panel_sync_peer_incoming_flags(tr_panel_state_t *st);
/* Resolve a persisted preference ("system" or a concrete code) into st->lang. */
void tr_panel_state_set_language(tr_panel_state_t *st, const char *pref);
/* Initialize st->lang. When persist_enabled, the saved preference is loaded via
 * tr_settings_load_language; otherwise the system language is detected directly. */
void tr_panel_state_init_language(tr_panel_state_t *st, bool persist_enabled);
bool tr_panel_local_http_request(uint16_t port, const char *method, const char *path,
                                 const char *json_body, int timeout_ms,
                                 char *resp_buf, size_t resp_cap,
                                 const char **body_out, size_t *body_len_out,
                                 int *http_status_out);
bool tr_panel_post_local_direct(uint16_t port, const char *json_body, tr_panel_state_t *st,
                                char *err_out, size_t err_cap);
/* POST /api/security (local only). Sends only the fields present in json_body and
 * applies the host's answer to st. */
bool tr_panel_post_local_security(uint16_t port, const char *json_body, tr_panel_state_t *st,
                                  char *err_out, size_t err_cap);
/* POST /api/approvals/<id>/approve|deny (local only). */
bool tr_panel_post_local_approval(uint16_t port, uint64_t approval_id, bool approve,
                                  char *err_out, size_t err_cap);
void tr_panel_refresh_live_state(tr_panel_state_t *st, uint16_t host_port, bool fuzz_mode);
void tr_panel_populate_preview_state(tr_panel_state_t *st);
