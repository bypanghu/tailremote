#pragma once

#include "tr_host.h"
#include "tr_capture_fit.h"
#include "tr_update.h"
#include "tr_audio.h"
#include "tr_capture.h"
#include "tr_encoder.h"
#include "tailhttp/tailhttp.h"
#include "tr_input.h"
#include "tr_json.h"
#include "tr_omarchy.h"
#include "tr_tailscale.h"
#include "tr_settings.h"
#include "transfer/tr_transfer.h"
#include "tr_session_policy.h"
#include "panel/tr_sessions_overlay.h"
#include "tailrtc.h"

#include <limits.h>
#include <pthread.h>
#include <stdatomic.h>

#define TR_MAX_SESSIONS              8
#define TR_MAX_DISPLAYS              16
#define TR_MAX_AUTH_TRACK            64

typedef struct {
    bool active;
    uint64_t id;
    char owner[64];
    bool invalidated;
} pending_offer_t;

/* In-flight local confirmation for a remote connection (view or control) that did not
 * authenticate with a fixed key. Guarded by host->mu. */
typedef struct {
    bool active;
    uint64_t id;
    char owner[64];
    bool is_direct;
    int mode;                /* tr_session_mode_t requested by the connection */
    uint64_t direct_auth_gen;
    int decision;            /* 0 pending, 1 approved, -1 denied */
    bool invalidated;
    uint64_t created_ms;     /* monotonic */
    int64_t created_wall_ms; /* epoch */
} pending_approval_t;

typedef struct {
    char ip[64];
    int fails;
    uint64_t window_start_ms;
} auth_fail_entry_t;

typedef struct tr_session {
    bool in_use;
    char id[40];
    char owner[64];
    char display_id[64];
    char host_ip[64];
    bool direct;
    int fps;
    uint32_t max_bitrate_bps;
    bool show_cursor;
    bool audio_enabled;
    tr_codec_t codec;
    tr_capture_limits_t capture_limits;
    uint32_t max_capture_width;
    uint32_t max_capture_height;
    int enc_fps;

    struct tr_host *host;
    tailrtc_t *rtc;
    tr_capture_t *cap;
    tr_encoder_t *enc;
    tr_audio_t *audio;
    tr_input_t *input;

    pthread_mutex_t media_mu;
    atomic_bool force_idr;
    atomic_bool connected;
    atomic_bool pacer_active;
    atomic_bool tearing_down;
    atomic_bool capture_dmabuf;
    atomic_uint_fast64_t frames_encoded;
    atomic_uint_fast64_t disconnected_ms;
    uint64_t created_ms;
    double total_encode_sec;
    uint32_t frame_width;
    uint32_t frame_height;
    uint32_t target_bitrate_bps;
    char backend[64];
    char last_error[128];
    int64_t first_video_pts_us;
    int64_t first_audio_pts_us;
    uint32_t last_pointer_seq;

    /* Session mode + establishment timing (view-only enforcement). A session only exists
     * after its connection was approved locally (or exempt via the fixed LAN key), so
     * later view/control switches never prompt again. */
    atomic_int mode;                    /* tr_session_mode_t */
    atomic_bool ever_connected;
    _Atomic int64_t connected_wall_ms;  /* epoch ms at first connect; 0 until then */
    _Atomic uint64_t connected_mono_ms; /* monotonic ms at first connect; 0 until then */
} tr_session_t;

struct tr_host {
    tr_host_config_t cfg;
    char web_dir[PATH_MAX];
    char hostname[128];
    const char *device_type;
    char direct_token[65];
    bool direct_fixed_key;
    char url[320];
    char headless_name[64];
    bool dynamic_headless;
    uint64_t idle_since_ms;
    uint64_t vdisp_lease_until_ms;
    bool serve_started;
    bool serve_owned;

    tailhttp_server_t *http;
    tailhttp_server_t *direct_http;
    uint16_t direct_port;
    bool direct_want_enabled;
    char direct_error[192];
    tr_transfer_t *transfer;
    tr_input_t *input;
    tr_ts_status_t ts;
    tr_omarchy_theme_t omarchy;
    tr_sleep_inhibit_t sleep_inhibit;
    tr_update_info_t update;
    char notified_update_version[64];

    pthread_mutex_t mu;
    pthread_mutex_t direct_ctrl_mu;
    pthread_mutex_t vdisp_mu;
    bool stopping;
    uint64_t direct_auth_gen;
    int pending_offers;
    uint64_t next_pending_offer_id;
    pending_offer_t pending_offers_list[TR_MAX_SESSIONS];
    tr_session_t *sessions[TR_MAX_SESSIONS];
    auth_fail_entry_t auth_fails[TR_MAX_AUTH_TRACK];
    uint64_t global_auth_fails[8];
    int global_auth_fail_count;
    char last_session_error[256];

    pthread_t reaper_thread;
    bool reaper_started;
    pthread_mutex_t reaper_mu;
    pthread_cond_t reaper_cv;
    bool reaper_stop;
    atomic_bool update_stop;

    /* Security: local confirmation + lock-after-control (guarded by mu unless noted). */
    tr_security_settings_t security;
    bool control_ever_connected;    /* a control session connected since the last lock */
    uint64_t lock_grace_until_ms;   /* 0 = idle; otherwise monotonic deadline for the lock */
    int pending_approvals;
    uint64_t next_approval_id;
    pending_approval_t approvals[TR_MAX_SESSIONS];
    pthread_cond_t approval_cv;     /* CLOCK_MONOTONIC; signalled on decision/invalidation */
    bool approval_cv_init;
    atomic_bool approval_pause;     /* mirrors pending_approvals > 0; pauses remote input */
};

/* tr_host.c */
uint64_t tr_host_now_ms(void);
int64_t tr_host_wall_ms(void);
void tr_host_generate_random_hex(char *out, size_t nbytes);
int tr_host_generate_direct_token(char *out, size_t cap);
bool tr_host_is_short_direct_token(const char *token);
bool tr_host_direct_token_matches(const char *candidate, const char *expected);
void tr_host_format_direct_share_url(const char *ip, uint16_t port, const char *token,
                                     char *out, size_t cap);
void tr_host_refresh_idle_inhibit_locked(tr_host_t *host);
bool tr_host_detach_session_locked(tr_host_t *host, tr_session_t *s);
void tr_host_wake_reaper(tr_host_t *host);
bool tr_host_update_idle_state_locked(tr_host_t *host);
void tr_host_reap_stale_sessions(tr_host_t *host);
bool tr_session_is_control(const tr_session_t *s);

/* tr_host_http.c */
void tr_host_get_caller_ip(const tr_host_t *host, const tailhttp_req_t *req, bool is_direct_req,
                           char *out, size_t cap);
bool tr_host_is_local_request(const tr_host_t *host, const tailhttp_req_t *req, bool is_direct_req);
tailhttp_server_t *tr_host_start_direct_listener(tr_host_t *host, uint16_t port);
int tr_host_start_http(tr_host_t *host);

/* tr_host_status.c */
void tr_host_write_display_json(tr_jb_t *jb, const tr_display_t *d);
void tr_host_handle_status(tr_host_t *host, tailhttp_conn_t *conn,
                           const tailhttp_req_t *req, bool is_direct_req);
void tr_host_handle_index_html(tr_host_t *host, tailhttp_conn_t *conn, const tailhttp_req_t *req,
                               bool is_direct_req, bool inline_status, const char *extra_headers);
void tr_host_handle_device(tr_host_t *host, tailhttp_conn_t *conn,
                           const tailhttp_req_t *req, bool is_direct_req);
void tr_host_handle_wake(tr_host_t *host, tailhttp_conn_t *conn,
                         const tailhttp_req_t *req, bool is_direct_req, bool local);

/* tr_host_media.c */
tailrtc_t *tr_host_create_rtc(tr_session_t *s);
tr_capture_t *tr_host_create_capture(tr_session_t *s);
void tr_host_start_audio(tr_session_t *s);
void tr_host_teardown_session_resources(tr_session_t *s);

/* tr_host_offer.c */
void tr_host_handle_offer(tr_host_t *host, tailhttp_conn_t *conn, const tailhttp_req_t *req,
                          bool is_direct_req, uint64_t offer_direct_gen);

/* tr_host_sessions.c */
bool tr_host_parse_valid_fps(const tr_jv_t *v, int *out);
bool tr_host_parse_bitrate_limit(const tr_jv_t *obj, uint32_t *out);
tr_session_t *tr_host_find_session_locked(tr_host_t *host, const char *sid, const char *owner);
void tr_host_handle_control_state(tr_host_t *host, tailhttp_conn_t *conn,
                                  const tailhttp_req_t *req, bool is_direct_req);
void tr_host_handle_session_routes(tr_host_t *host, tailhttp_conn_t *conn,
                                   const tailhttp_req_t *req, bool is_direct_req);
void tr_host_handle_displays(tr_host_t *host, tailhttp_conn_t *conn, const tailhttp_req_t *req);

/* tr_host_security.c */
void tr_host_security_init(tr_host_t *host);
void tr_host_security_destroy(tr_host_t *host);
/* A connection (view or control) needs local confirmation when the opt-in setting is on
 * and the caller did not authenticate with a fixed key (Direct Network fixed key). */
bool tr_host_approval_required_locked(const tr_host_t *host, bool is_direct_req);
typedef struct {
    uint64_t id;
    char owner[64];
} tr_approval_ref_t;
/* Reserve an approval slot and pause remote input while the prompt is up. 0 on success. */
int tr_host_begin_approval(tr_host_t *host, const char *owner, bool is_direct_req,
                           tr_session_mode_t mode, tr_approval_ref_t *ref);
/* Block up to tr_approval_wait_ms() for a local decision. Always releases the slot. */
tr_approval_result_t tr_host_wait_approval(tr_host_t *host, const tr_approval_ref_t *ref);
/* Local decision (panel or overlay). Returns false when the approval no longer exists. */
bool tr_host_decide_approval(tr_host_t *host, uint64_t id, bool approve);
bool tr_host_has_pending_approval(tr_host_t *host);
/* Mark pending approvals revoked (optionally only Direct Network ones) and wake waiters. */
void tr_host_invalidate_approvals_locked(tr_host_t *host, bool direct_only);
/* View-only / approval enforcement for host-mutating HTTP endpoints. Sends the 403 and
 * returns true when the request must not proceed. */
bool tr_host_reject_mutation(tr_host_t *host, tailhttp_conn_t *conn,
                             const tailhttp_req_t *req, bool is_direct_req);
/* POST /api/session-mode {sessionID, mode} -> {mode}. Never prompts: the connection was
 * already approved (or exempt) when its /api/offer was accepted. */
void tr_host_handle_session_mode(tr_host_t *host, tailhttp_conn_t *conn,
                                 const tailhttp_req_t *req, bool is_direct_req);
/* POST /api/security {requireApproval?, lockAfterControl?} (local only) */
void tr_host_handle_security_settings(tr_host_t *host, tailhttp_conn_t *conn,
                                      const tailhttp_req_t *req);
/* POST /api/approvals/<id>/approve | /deny (local only) */
void tr_host_handle_approval_route(tr_host_t *host, tailhttp_conn_t *conn,
                                   const tailhttp_req_t *req);
/* Status fields: sessionApprovalRequired (every caller), security + pendingApprovals (local). mu held. */
void tr_host_write_security_status(tr_host_t *host, tr_jb_t *jb, const tailhttp_req_t *req,
                                   bool is_direct_req, bool local);
/* Overlay glue (tr_overlay_callbacks_t). */
void tr_host_fill_overlay_snapshot(tr_host_t *host, tr_overlay_snapshot_t *out);
void tr_host_overlay_decide(tr_host_t *host, uint64_t approval_id, bool approve);
/* Lock-after-control: call with mu held whenever a session connects or disconnects. */
void tr_host_note_viewers_changed_locked(tr_host_t *host);
/* Runs the lock once the grace window expired (called from the reaper, outside mu). */
void tr_host_maybe_lock(tr_host_t *host);

/* tr_host_transfer.c */
void tr_host_handle_drop_target(tr_host_t *host, tailhttp_conn_t *conn, const tailhttp_req_t *req);
void tr_host_handle_clipboard(tr_host_t *host, tailhttp_conn_t *conn, const tailhttp_req_t *req);
void tr_host_handle_upload(tr_host_t *host, tailhttp_conn_t *conn, const tailhttp_req_t *req);
