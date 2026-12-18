#include "tr_host_internal.h"
#include "tr_settings.h"
#include "tr_proc.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#define TR_SESSION_HEADER "X-TailRemote-Session"
#define TR_SESSION_QUERY  "sessionID"
#define TR_LOCK_GRACE_MS  5000ULL

bool tr_session_is_control(const tr_session_t *s) {
    return s && atomic_load(&s->mode) == TR_SESSION_MODE_CONTROL;
}

/* ------------------------------------------------------------------------
 * Lifecycle
 * ---------------------------------------------------------------------- */

void tr_host_security_init(tr_host_t *host) {
    if (!host) return;
    tr_security_settings_t sec;
    tr_settings_load_security(&sec);
    host->security = sec;
    host->control_ever_connected = false;
    host->lock_grace_until_ms = 0;
    host->pending_approvals = 0;
    host->next_approval_id = 0;
    memset(host->approvals, 0, sizeof(host->approvals));
    atomic_init(&host->approval_pause, false);

    pthread_condattr_t attr;
    pthread_condattr_init(&attr);
    pthread_condattr_setclock(&attr, CLOCK_MONOTONIC);
    host->approval_cv_init = (pthread_cond_init(&host->approval_cv, &attr) == 0);
    pthread_condattr_destroy(&attr);
}

void tr_host_security_destroy(tr_host_t *host) {
    if (!host) return;
    if (host->approval_cv_init) {
        pthread_cond_destroy(&host->approval_cv);
        host->approval_cv_init = false;
    }
}

bool tr_host_approval_required_locked(const tr_host_t *host, bool is_direct_req) {
    if (!host || !host->security.require_approval) return false;
    /* Fixed-key Direct Network authentication is the exemption; tailnet identity and
     * rotating short codes are not fixed keys. */
    return !(is_direct_req && host->direct_fixed_key);
}

/* ------------------------------------------------------------------------
 * Approval queue (guarded by host->mu)
 * ---------------------------------------------------------------------- */

static pending_approval_t *find_approval_locked(tr_host_t *host, uint64_t id) {
    for (int i = 0; i < TR_MAX_SESSIONS; ++i) {
        if (host->approvals[i].active && host->approvals[i].id == id) {
            return &host->approvals[i];
        }
    }
    return NULL;
}

static void sync_approval_pause_locked(tr_host_t *host) {
    atomic_store(&host->approval_pause, host->pending_approvals > 0);
}

static void wake_approval_waiters(tr_host_t *host) {
    if (host->approval_cv_init) pthread_cond_broadcast(&host->approval_cv);
}

static void release_approval_locked(tr_host_t *host, uint64_t id) {
    for (int i = 0; i < TR_MAX_SESSIONS; ++i) {
        if (host->approvals[i].active && host->approvals[i].id == id) {
            memset(&host->approvals[i], 0, sizeof(host->approvals[i]));
            if (host->pending_approvals > 0) host->pending_approvals--;
            break;
        }
    }
    sync_approval_pause_locked(host);
}

void tr_host_invalidate_approvals_locked(tr_host_t *host, bool direct_only) {
    if (!host) return;
    bool any = false;
    for (int i = 0; i < TR_MAX_SESSIONS; ++i) {
        pending_approval_t *a = &host->approvals[i];
        if (!a->active) continue;
        if (direct_only && !a->is_direct) continue;
        a->invalidated = true;
        any = true;
    }
    if (any) wake_approval_waiters(host);
}

static void release_all_held_input_locked(tr_host_t *host) {
    for (int i = 0; i < TR_MAX_SESSIONS; ++i) {
        const tr_session_t *s = host->sessions[i];
        if (s && s->input) tr_input_release_all(s->input);
    }
    if (host->input) tr_input_release_all(host->input);
}

int tr_host_begin_approval(tr_host_t *host, const char *owner, bool is_direct_req,
                           tr_session_mode_t mode, tr_approval_ref_t *ref) {
    if (!host || !ref) return -1;
    memset(ref, 0, sizeof(*ref));

    pthread_mutex_lock(&host->mu);
    int slot = -1;
    for (int i = 0; i < TR_MAX_SESSIONS; ++i) {
        if (!host->approvals[i].active) {
            slot = i;
            break;
        }
    }
    if (slot < 0) {
        pthread_mutex_unlock(&host->mu);
        return -1;
    }
    pending_approval_t *a = &host->approvals[slot];
    memset(a, 0, sizeof(*a));
    a->active = true;
    a->id = ++host->next_approval_id;
    snprintf(a->owner, sizeof(a->owner), "%s", owner ? owner : "");
    a->is_direct = is_direct_req;
    a->mode = (int)mode;
    /* Pin the credential generation so a rotation during the wait revokes the request. */
    a->direct_auth_gen = host->direct_auth_gen;
    a->decision = 0;
    a->invalidated = false;
    a->created_ms = tr_host_now_ms();
    a->created_wall_ms = tr_host_wall_ms();
    host->pending_approvals++;

    /* Protect the local prompt: no remote session may inject input while it is up. */
    release_all_held_input_locked(host);
    sync_approval_pause_locked(host);

    ref->id = a->id;
    snprintf(ref->owner, sizeof(ref->owner), "%s", a->owner);
    pthread_mutex_unlock(&host->mu);
    tr_sessions_overlay_kick();
    return 0;
}

tr_approval_result_t tr_host_wait_approval(tr_host_t *host, const tr_approval_ref_t *ref) {
    if (!host || !ref) return TR_APPROVAL_REVOKED;
    uint64_t wait_ms = tr_approval_wait_ms();

    struct timespec deadline;
    clock_gettime(CLOCK_MONOTONIC, &deadline);
    deadline.tv_sec += (time_t)(wait_ms / 1000ULL);
    deadline.tv_nsec += (long)((wait_ms % 1000ULL) * 1000000ULL);
    if (deadline.tv_nsec >= 1000000000L) {
        deadline.tv_sec += 1;
        deadline.tv_nsec -= 1000000000L;
    }

    tr_approval_result_t result = TR_APPROVAL_REVOKED;
    pthread_mutex_lock(&host->mu);
    pending_approval_t *a = find_approval_locked(host, ref->id);
    if (!a || strcmp(a->owner, ref->owner) != 0) {
        pthread_mutex_unlock(&host->mu);
        return TR_APPROVAL_REVOKED;
    }
    if (!host->approval_cv_init) {
        release_approval_locked(host, ref->id);   /* cannot wait: fail closed */
        pthread_mutex_unlock(&host->mu);
        return TR_APPROVAL_TIMEOUT;
    }
    for (;;) {
        a = find_approval_locked(host, ref->id);
        if (!a) {
            result = TR_APPROVAL_REVOKED;
            break;
        }
        if (a->decision > 0) {
            result = TR_APPROVAL_APPROVED;
            break;
        }
        if (a->decision < 0) {
            result = TR_APPROVAL_DENIED;
            break;
        }
        if (host->stopping || a->invalidated ||
            (a->is_direct && a->direct_auth_gen != host->direct_auth_gen)) {
            result = TR_APPROVAL_REVOKED;
            break;
        }
        uint64_t now = tr_host_now_ms();
        if (now >= a->created_ms && (now - a->created_ms) >= wait_ms) {
            result = TR_APPROVAL_TIMEOUT;
            break;
        }
        int rc = pthread_cond_timedwait(&host->approval_cv, &host->mu, &deadline);
        if (rc == ETIMEDOUT) {
            result = TR_APPROVAL_TIMEOUT;
            break;
        }
        if (rc != 0 && rc != EINTR) {
            result = TR_APPROVAL_TIMEOUT;
            break;
        }
    }
    release_approval_locked(host, ref->id);
    pthread_mutex_unlock(&host->mu);
    tr_sessions_overlay_kick();
    return result;
}

bool tr_host_decide_approval(tr_host_t *host, uint64_t id, bool approve) {
    if (!host) return false;
    pthread_mutex_lock(&host->mu);
    pending_approval_t *a = find_approval_locked(host, id);
    if (!a || a->decision != 0) {
        pthread_mutex_unlock(&host->mu);
        return false;
    }
    a->decision = approve ? 1 : -1;
    wake_approval_waiters(host);
    pthread_mutex_unlock(&host->mu);
    tr_sessions_overlay_kick();
    return true;
}

bool tr_host_has_pending_approval(tr_host_t *host) {
    return host && atomic_load(&host->approval_pause);
}

void tr_host_overlay_decide(tr_host_t *host, uint64_t approval_id, bool approve) {
    (void)tr_host_decide_approval(host, approval_id, approve);
}

/* ------------------------------------------------------------------------
 * View-only / approval enforcement for host-mutating HTTP endpoints
 * ---------------------------------------------------------------------- */

bool tr_host_reject_mutation(tr_host_t *host, tailhttp_conn_t *conn,
                             const tailhttp_req_t *req, bool is_direct_req) {
    if (!host || !conn || !req) return false;
    if (tr_host_is_local_request(host, req, is_direct_req)) return false;

    char owner[64] = {0};
    tr_host_get_caller_ip(host, req, is_direct_req, owner, sizeof(owner));

    /* Session identity: X-TailRemote-Session header, or sessionID query for
     * browser-initiated downloads/uploads that cannot set custom headers. */
    char sid_buf[64];
    const char *sid = tailhttp_header(req, TR_SESSION_HEADER);
    if ((!sid || !sid[0]) && tailhttp_query_param(req, TR_SESSION_QUERY, sid_buf, sizeof(sid_buf))) {
        sid = sid_buf;
    }

    tr_mutation_ctx_t ctx;
    memset(&ctx, 0, sizeof(ctx));
    ctx.header_session_mode = TR_SESSION_MODE_VIEW;

    pthread_mutex_lock(&host->mu);
    if (host->pending_approvals > 0) {
        pthread_mutex_unlock(&host->mu);
        tailhttp_send_error(conn, 403, "A connection request is awaiting local approval.", "approval_pending", false);
        return true;
    }
    ctx.approval_required = tr_host_approval_required_locked(host, is_direct_req);
    for (int i = 0; i < TR_MAX_SESSIONS; ++i) {
        const tr_session_t *s = host->sessions[i];
        if (!s || strcmp(s->owner, owner) != 0) continue;
        if (atomic_load(&s->mode) == TR_SESSION_MODE_CONTROL) {
            ctx.caller_has_control = true;
        } else {
            ctx.caller_has_view = true;
        }
    }
    if (sid && sid[0] && strlen(sid) < sizeof(((tr_session_t *)0)->id)) {
        const tr_session_t *s = tr_host_find_session_locked(host, sid, owner);
        if (s) {
            ctx.header_session_found = true;
            ctx.header_session_mode = (tr_session_mode_t)atomic_load(&s->mode);
        }
    }
    pthread_mutex_unlock(&host->mu);

    tr_mutation_verdict_t verdict = tr_session_mutation_decide(&ctx);
    if (verdict == TR_MUTATION_ALLOW) return false;
    tailhttp_send_error(conn, 403, tr_session_mutation_message(verdict),
                        tr_session_mutation_code(verdict), false);
    return true;
}

/* ------------------------------------------------------------------------
 * POST /api/session-mode  {sessionID, mode:'view'|'control'} -> {mode}
 * ---------------------------------------------------------------------- */

static void send_mode_json(tailhttp_conn_t *conn, tr_session_mode_t mode) {
    tr_jb_t jb;
    tr_jb_init(&jb, 64);
    tr_jb_obj_begin(&jb);
    tr_jb_kv_str(&jb, "mode", tr_session_mode_str(mode));
    tr_jb_obj_end(&jb);
    size_t jlen = 0;
    char *json = tr_jb_take(&jb, &jlen);
    tailhttp_send_json(conn, 200, json, jlen, NULL);
    free(json);
}

void tr_host_handle_session_mode(tr_host_t *host, tailhttp_conn_t *conn,
                                 const tailhttp_req_t *req, bool is_direct_req) {
    tr_jv_t *body = tr_json_parse(req->body ? req->body : "", req->body_len);
    if (!tr_jv_is_obj(body)) {
        tr_json_free(body);
        tailhttp_send_error(conn, 400, "Invalid JSON body", NULL, false);
        return;
    }
    /* sessionID is canonical (matches /api/offer); accept sessionId as well. */
    char sid_buf[64] = {0};
    const char *sid = tr_jv_str(tr_jv_get(body, "sessionID"), NULL);
    if (!sid || !sid[0]) sid = tr_jv_str(tr_jv_get(body, "sessionId"), NULL);
    if (sid) snprintf(sid_buf, sizeof(sid_buf), "%s", sid);
    tr_session_mode_t want;
    bool mode_ok = tr_session_mode_parse_jv(tr_jv_get(body, "mode"), &want);
    tr_json_free(body);
    sid = sid_buf;
    if (!sid[0]) {
        tailhttp_send_error(conn, 400, "Missing sessionID", NULL, false);
        return;
    }
    if (strlen(sid) >= sizeof(((tr_session_t *)0)->id)) {
        tailhttp_send_error(conn, 404, "Session closed", NULL, false);
        return;
    }
    if (!mode_ok) {
        tailhttp_send_error(conn, 400, "Invalid session mode", NULL, false);
        return;
    }

    char owner[64] = {0};
    tr_host_get_caller_ip(host, req, is_direct_req, owner, sizeof(owner));

    pthread_mutex_lock(&host->mu);
    tr_session_t *s = tr_host_find_session_locked(host, sid, owner);
    if (!s || s->direct != is_direct_req) {
        pthread_mutex_unlock(&host->mu);
        tailhttp_send_error(conn, 404, "Session closed", NULL, false);
        return;
    }
    /* Consent is checked when admitting a session, not each time the viewer changes modes. */
    tr_session_mode_t old = (tr_session_mode_t)atomic_exchange(&s->mode, want);
    if (want == TR_SESSION_MODE_VIEW && old != want) release_all_held_input_locked(host);
    pthread_mutex_unlock(&host->mu);
    send_mode_json(conn, want);
}

/* ------------------------------------------------------------------------
 * POST /api/security (local only) {requireApproval?, lockAfterControl?}
 * ---------------------------------------------------------------------- */

void tr_host_handle_security_settings(tr_host_t *host, tailhttp_conn_t *conn,
                                      const tailhttp_req_t *req) {
    tr_jv_t *body = tr_json_parse(req->body ? req->body : "", req->body_len);
    if (!tr_jv_is_obj(body)) {
        tr_json_free(body);
        tailhttp_send_error(conn, 400, "Invalid JSON body", NULL, false);
        return;
    }
    const tr_jv_t *ra = tr_jv_get(body, "requireApproval");
    const tr_jv_t *lc = tr_jv_get(body, "lockAfterControl");
    if ((ra && !tr_jv_is_bool(ra)) || (lc && !tr_jv_is_bool(lc))) {
        tr_json_free(body);
        tailhttp_send_error(conn, 400, "Expected boolean requireApproval / lockAfterControl", NULL, false);
        return;
    }
    pthread_mutex_lock(&host->mu);
    tr_security_settings_t next = host->security;
    pthread_mutex_unlock(&host->mu);
    if (tr_jv_is_bool(ra)) next.require_approval = tr_jv_bool(ra, next.require_approval);
    if (tr_jv_is_bool(lc)) next.lock_after_control = tr_jv_bool(lc, next.lock_after_control);
    tr_json_free(body);

    if (!tr_settings_save_security(&next)) {
        tailhttp_send_error(conn, 500, "Failed to persist security settings.", NULL, false);
        return;
    }

    pthread_mutex_lock(&host->mu);
    host->security = next;
    if (!next.require_approval) {
        /* Approval switched off: nothing waits on the user any more. */
        for (int i = 0; i < TR_MAX_SESSIONS; ++i) {
            if (host->approvals[i].active && host->approvals[i].decision == 0) {
                host->approvals[i].decision = 1;
            }
        }
        wake_approval_waiters(host);
    }
    if (!next.lock_after_control) {
        host->lock_grace_until_ms = 0;
        host->control_ever_connected = false;
    }
    pthread_mutex_unlock(&host->mu);

    tr_jb_t jb;
    tr_jb_init(&jb, 96);
    tr_jb_obj_begin(&jb);
    tr_jb_kv_bool(&jb, "requireApproval", next.require_approval);
    tr_jb_kv_bool(&jb, "lockAfterControl", next.lock_after_control);
    tr_jb_obj_end(&jb);
    size_t jlen = 0;
    char *json = tr_jb_take(&jb, &jlen);
    tailhttp_send_json(conn, 200, json, jlen, NULL);
    free(json);
}

/* ------------------------------------------------------------------------
 * POST /api/approvals/<id>/approve | /deny (local only)
 * ---------------------------------------------------------------------- */

void tr_host_handle_approval_route(tr_host_t *host, tailhttp_conn_t *conn,
                                   const tailhttp_req_t *req) {
    const char *rest = req->path + strlen("/api/approvals/");
    const char *slash = strchr(rest, '/');
    char id_buf[32];
    if (!slash) {
        tailhttp_send_error(conn, 404, "Not found", NULL, false);
        return;
    }
    size_t ilen = (size_t)(slash - rest);
    if (ilen == 0 || ilen >= sizeof(id_buf)) {
        tailhttp_send_error(conn, 404, "Not found", NULL, false);
        return;
    }
    memcpy(id_buf, rest, ilen);
    id_buf[ilen] = '\0';
    char *end = NULL;
    errno = 0;
    unsigned long long id = strtoull(id_buf, &end, 10);
    if (errno != 0 || !end || *end != '\0' || id_buf[0] < '0' || id_buf[0] > '9' || id == 0) {
        tailhttp_send_error(conn, 404, "Not found", NULL, false);
        return;
    }
    const char *action = slash + 1;
    bool approve;
    if (strcmp(action, "approve") == 0) {
        approve = true;
    } else if (strcmp(action, "deny") == 0) {
        approve = false;
    } else {
        tailhttp_send_error(conn, 404, "Not found", NULL, false);
        return;
    }
    if (!tr_host_decide_approval(host, (uint64_t)id, approve)) {
        tailhttp_send_error(conn, 404, "That request is no longer pending.", NULL, false);
        return;
    }
    tailhttp_send_json(conn, 200, "{\"ok\":true}", 11, NULL);
}

/* ------------------------------------------------------------------------
 * Status exposure
 * ---------------------------------------------------------------------- */

void tr_host_write_security_status(tr_host_t *host, tr_jb_t *jb, const tailhttp_req_t *req,
                                   bool is_direct_req, bool local) {
    (void)req;
    uint64_t now = tr_host_now_ms();
    uint64_t wait_ms = tr_approval_wait_ms();
    tr_jb_kv_bool(jb, "sessionApprovalRequired",
                  tr_host_approval_required_locked(host, is_direct_req));
    if (!local) return;

    tr_jb_kv_obj_begin(jb, "security");
    tr_jb_kv_bool(jb, "requireApproval", host->security.require_approval);
    tr_jb_kv_bool(jb, "lockAfterControl", host->security.lock_after_control);
    tr_jb_obj_end(jb);

    tr_jb_kv_arr_begin(jb, "pendingApprovals");
    for (int i = 0; i < TR_MAX_SESSIONS; ++i) {
        const pending_approval_t *a = &host->approvals[i];
        if (!a->active) continue;
        uint64_t elapsed = (now >= a->created_ms) ? (now - a->created_ms) : 0;
        uint64_t remaining = (elapsed < wait_ms) ? (wait_ms - elapsed) : 0;
        tr_jb_obj_begin(jb);
        tr_jb_kv_uint(jb, "id", a->id);
        tr_jb_kv_str(jb, "clientIp", a->owner);
        tr_jb_kv_str(jb, "mode", tr_session_mode_str((tr_session_mode_t)a->mode));
        tr_jb_kv_int(jb, "createdAt", a->created_wall_ms);
        tr_jb_kv_uint(jb, "waitMs", wait_ms);
        tr_jb_kv_uint(jb, "remainingMs", remaining);
        tr_jb_obj_end(jb);
    }
    tr_jb_arr_end(jb);
}

/* ------------------------------------------------------------------------
 * Overlay glue
 * ---------------------------------------------------------------------- */

void tr_host_fill_overlay_snapshot(tr_host_t *host, tr_overlay_snapshot_t *out) {
    if (!host || !out) return;
    memset(out, 0, sizeof(*out));
    out->now_mono_ms = tr_host_now_ms();
    for (int i = 0; i < TR_MAX_SESSIONS && out->session_count < TR_OVERLAY_MAX_SESSIONS; ++i) {
        const tr_session_t *s = host->sessions[i];
        if (!s) continue;
        tr_overlay_session_t *d = &out->sessions[out->session_count++];
        snprintf(d->client_ip, sizeof(d->client_ip), "%s", s->owner);
        d->mode = atomic_load(&s->mode);
        d->connected = atomic_load(&s->connected);
        d->connected_wall_ms = atomic_load(&s->connected_wall_ms);
        d->connected_mono_ms = atomic_load(&s->connected_mono_ms);
    }
    uint64_t wait_ms = tr_approval_wait_ms();
    for (int i = 0; i < TR_MAX_SESSIONS && out->approval_count < TR_OVERLAY_MAX_APPROVALS; ++i) {
        const pending_approval_t *a = &host->approvals[i];
        if (!a->active) continue;
        tr_overlay_approval_t *d = &out->approvals[out->approval_count++];
        d->id = a->id;
        snprintf(d->client_ip, sizeof(d->client_ip), "%s", a->owner);
        d->mode = (tr_session_mode_t)a->mode;
        d->created_mono_ms = a->created_ms;
        d->wait_ms = wait_ms;
    }
}

/* ------------------------------------------------------------------------
 * Lock-after-control: 5s after the last connected viewer leaves, if any had control
 * ---------------------------------------------------------------------- */

void tr_host_note_viewers_changed_locked(tr_host_t *host) {
    if (!host) return;
    bool any_connected = false;
    bool any_control_connected = false;
    for (int i = 0; i < TR_MAX_SESSIONS; ++i) {
        const tr_session_t *s = host->sessions[i];
        if (!s || !atomic_load(&s->connected)) continue;
        any_connected = true;
        if (atomic_load(&s->mode) == TR_SESSION_MODE_CONTROL) any_control_connected = true;
    }
    if (any_control_connected) host->control_ever_connected = true;
    if (any_connected) {
        host->lock_grace_until_ms = 0;
        tr_sessions_overlay_kick();
        return;
    }
    if (!host->security.lock_after_control || !host->control_ever_connected) return;
    if (host->lock_grace_until_ms == 0) {
        host->lock_grace_until_ms = tr_host_now_ms() + TR_LOCK_GRACE_MS;
        /* Wake the reaper so it sleeps exactly until the grace deadline. */
        tr_host_wake_reaper(host);
    }
}

static bool lock_find_in_path(const char *cmd, void *ctx) {
    (void)ctx;
    return tr_proc_find_in_path(cmd);
}

void tr_host_maybe_lock(tr_host_t *host) {
    if (!host) return;
    uint64_t now = tr_host_now_ms();
    pthread_mutex_lock(&host->mu);
    if (host->lock_grace_until_ms == 0 || now < host->lock_grace_until_ms || host->stopping) {
        pthread_mutex_unlock(&host->mu);
        return;
    }
    host->lock_grace_until_ms = 0;
    host->control_ever_connected = false;
    bool omarchy = host->omarchy.detected;
    pthread_mutex_unlock(&host->mu);

    const char *argv[4];
    if (tr_lock_select_command(omarchy, lock_find_in_path, NULL, argv)) {
        if (tr_proc_spawn_detached(argv, NULL) == 0) {
            tr_omarchy_notify("TailRemote", "Screen locked after the last remote control session ended.");
        } else {
            tr_omarchy_notify("TailRemote", "Could not lock the screen after the remote session.");
        }
    } else {
        tr_omarchy_notify("TailRemote", "No screen locker found (install hyprlock or swaylock).");
    }
}
