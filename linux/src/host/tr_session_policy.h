#pragma once

/*
 * Pure session-mode / approval policy helpers shared by the host HTTP layer,
 * the floating sessions overlay, and the Linux unit tests. No Wayland, tailrtc,
 * or networking dependencies live here.
 */

#include "tr_json.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    TR_SESSION_MODE_VIEW = 0,     /* watch only: no input, no host mutations */
    TR_SESSION_MODE_CONTROL = 1,  /* full remote control */
} tr_session_mode_t;

#define TR_SESSION_MODE_VIEW_STR     "view"
#define TR_SESSION_MODE_CONTROL_STR  "control"

/* Parse "view" / "control" (ASCII case-insensitive). Returns false for anything else. */
bool tr_session_mode_parse_str(const char *s, tr_session_mode_t *out);
bool tr_session_mode_parse_jv(const tr_jv_t *v, tr_session_mode_t *out);
const char *tr_session_mode_str(tr_session_mode_t mode);

/* Verdict for HTTP endpoints that mutate host state (clipboard writes, file
 * uploads/paste, virtual display changes). */
typedef enum {
    TR_MUTATION_ALLOW = 0,
    TR_MUTATION_DENY_VIEW_ONLY,    /* the identified session is view-only */
    TR_MUTATION_DENY_NO_CONTROL,   /* approval required and caller holds no approved control session */
} tr_mutation_verdict_t;

typedef struct {
    bool local;                    /* trusted loopback request (local panel) */
    bool approval_required;        /* caller's credential is not a fixed key and approval is enabled */
    bool header_session_found;     /* X-TailRemote-Session matched a session owned by the caller */
    tr_session_mode_t header_session_mode;
    bool caller_has_control;       /* caller owns at least one control-mode session */
    bool caller_has_view;          /* caller owns at least one view-mode session */
} tr_mutation_ctx_t;

/*
 * Header present and matched: control allows, view denies.
 * Header missing/unmatched (legacy client): allowed only when the caller has no
 * view-only session; additionally, when approval is required, the caller must
 * hold an approved control session. Local requests are always allowed.
 */
tr_mutation_verdict_t tr_session_mutation_decide(const tr_mutation_ctx_t *ctx);
const char *tr_session_mutation_code(tr_mutation_verdict_t v);
const char *tr_session_mutation_message(tr_mutation_verdict_t v);

typedef enum {
    TR_APPROVAL_APPROVED = 0,
    TR_APPROVAL_DENIED,
    TR_APPROVAL_TIMEOUT,
    TR_APPROVAL_REVOKED,   /* host stopping or credential changed while waiting */
} tr_approval_result_t;

#define TR_APPROVAL_WAIT_MS 45000ULL
#define TR_APPROVAL_CODE_DENIED  "approval_denied"
#define TR_APPROVAL_CODE_TIMEOUT "approval_timeout"

/* TR_APPROVAL_WAIT_MS, or TAILREMOTE_APPROVAL_WAIT_MS clamped to [500, 60000] (tests). */
uint64_t tr_approval_wait_ms(void);

/* Compact durations: "45s", "5m 12s", "1h 03m", "2d 5h". */
void tr_format_duration_ms(uint64_t ms, char *out, size_t cap);
/* Local wall-clock "HH:MM" from epoch milliseconds. */
void tr_format_clock_local(int64_t wall_ms, char *out, size_t cap);

typedef bool (*tr_lock_find_fn)(const char *cmd, void *ctx);

/*
 * Pick an actual OS screen-lock command. Prefers Omarchy's themed `lock` script
 * when Omarchy is detected, then hyprlock / swaylock, then logind. argv_out is a
 * NULL-terminated argv of static strings. Returns false when nothing is available.
 */
bool tr_lock_select_command(bool omarchy_detected, tr_lock_find_fn find, void *ctx,
                            const char *argv_out[4]);

#ifdef __cplusplus
}
#endif
