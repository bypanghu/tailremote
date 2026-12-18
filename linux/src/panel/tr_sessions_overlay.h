#pragma once

/*
 * Floating "remote sessions" overlay: a wlr-layer-shell surface anchored to the
 * bottom-right corner of the compositor that lists every active incoming remote
 * session (peer IP, mode, established time, duration) and, when the host has a
 * pending remote-control approval, shows Approve / Deny buttons. It runs inside
 * the host process on its own thread and only reads host state through the
 * snapshot callback so the host's locking rules stay in one place.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define TR_OVERLAY_MAX_SESSIONS  8
#define TR_OVERLAY_MAX_APPROVALS 8

typedef struct {
    char client_ip[64];
    int mode;                     /* tr_session_mode_t: 0 = view, 1 = control */
    bool connected;
    int64_t connected_wall_ms;    /* epoch milliseconds; 0 until connected */
    uint64_t connected_mono_ms;   /* CLOCK_MONOTONIC milliseconds; 0 until connected */
} tr_overlay_session_t;

typedef struct {
    uint64_t id;
    char client_ip[64];
    int mode;                     /* requested mode (always control today) */
    uint64_t created_mono_ms;
    uint64_t wait_ms;             /* full approval window in milliseconds */
} tr_overlay_approval_t;

typedef struct {
    uint64_t now_mono_ms;
    int session_count;
    tr_overlay_session_t sessions[TR_OVERLAY_MAX_SESSIONS];
    int approval_count;
    tr_overlay_approval_t approvals[TR_OVERLAY_MAX_APPROVALS];
} tr_overlay_snapshot_t;

typedef struct {
    void *ctx;
    /* Invoked on the overlay thread; the implementer takes the host lock. */
    void (*fill)(void *ctx, tr_overlay_snapshot_t *out);
    /* Invoked on the overlay thread when the user clicks Approve / Deny. */
    void (*decide)(void *ctx, uint64_t approval_id, bool approve);
} tr_overlay_callbacks_t;

/* Start the overlay thread. Returns 0 when started, -1 when unavailable (no
 * Wayland display, missing layer-shell support, or libcairo not installed).
 * Always safe to call; the host keeps running without the overlay. */
int tr_sessions_overlay_start(const tr_overlay_callbacks_t *cb);

/* Stop and join the overlay thread. Safe to call when never started. */
void tr_sessions_overlay_stop(void);

/* Ask the overlay to refresh immediately (new approval, decision, session change).
 * Lock-free and safe from any thread, including with the host lock held. */
void tr_sessions_overlay_kick(void);

#ifdef __cplusplus
}
#endif
