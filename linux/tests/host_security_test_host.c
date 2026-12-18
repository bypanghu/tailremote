/*
 * Test host: the real Linux host HTTP + security stack (routing, approval wait,
 * view-only guard, lock-after-control) linked without main.c. It needs neither
 * Wayland nor Tailscale: a fake tailnet identity is injected so raw TCP requests can
 * pose as a tailnet peer, and a loopback "control" tailhttp server lets the Python
 * contract test inject fake sessions and observe internal state.
 *
 * Usage: host_security_test_host <web_dir> <http_port>
 * Prints "<http_port> <control_port>" once both listeners are up.
 */
#include "host/tr_host_internal.h"
#include "tailhttp/tailhttp.h"
#include "tr_json.h"

#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

#define TEST_TAILNET_AUTHORITY "testhost.tail9a2f.ts.net:7443"

static tr_host_t *g_host = NULL;
static volatile sig_atomic_t g_stop = 0;

static void on_signal(int sig) {
    (void)sig;
    g_stop = 1;
}

static void send_json(tailhttp_conn_t *conn, int status, const char *json) {
    tailhttp_send_json(conn, status, json, strlen(json), NULL);
}

static tr_session_t *fake_session_new(tr_host_t *host, const char *id, const char *owner,
                                      tr_session_mode_t mode, bool connected) {
    tr_session_t *s = (tr_session_t *)calloc(1, sizeof(*s));
    if (!s) return NULL;
    s->in_use = true;
    snprintf(s->id, sizeof(s->id), "%s", id);
    snprintf(s->owner, sizeof(s->owner), "%s", owner);
    s->host = host;
    s->direct = false;
    s->fps = 60;
    pthread_mutex_init(&s->media_mu, NULL);
    atomic_init(&s->force_idr, false);
    atomic_init(&s->connected, connected);
    atomic_init(&s->pacer_active, false);
    atomic_init(&s->tearing_down, false);
    atomic_init(&s->capture_dmabuf, false);
    atomic_init(&s->frames_encoded, 0);
    atomic_init(&s->disconnected_ms, 0);
    atomic_init(&s->mode, (int)mode);
    atomic_init(&s->ever_connected, connected);
    atomic_init(&s->connected_wall_ms, connected ? 1700000000000LL : 0);
    atomic_init(&s->connected_mono_ms, connected ? tr_host_now_ms() - 65000ULL : 0);
    return s;
}

static tr_session_t *find_fake(const char *id) {
    for (int i = 0; i < TR_MAX_SESSIONS; ++i) {
        tr_session_t *s = g_host->sessions[i];
        if (s && strcmp(s->id, id) == 0) return s;
    }
    return NULL;
}

static void query_flag(const tailhttp_req_t *req, const char *key, bool *out) {
    char v[16] = {0};
    if (tailhttp_query_param(req, key, v, sizeof(v))) {
        *out = (strcmp(v, "1") == 0 || strcmp(v, "true") == 0);
    }
}

static void overlay_fill_cb(void *ctx, tr_overlay_snapshot_t *out) {
    tr_host_t *host = (tr_host_t *)ctx;
    pthread_mutex_lock(&host->mu);
    tr_host_fill_overlay_snapshot(host, out);
    pthread_mutex_unlock(&host->mu);
}

static void overlay_decide_cb(void *ctx, uint64_t approval_id, bool approve) {
    tr_host_overlay_decide((tr_host_t *)ctx, approval_id, approve);
}

static void control_on_request(tailhttp_conn_t *conn, const tailhttp_req_t *req, void *userdata) {
    (void)userdata;
    tr_host_t *host = g_host;

    if (strcmp(req->path, "/control/state") == 0) {
        pthread_mutex_lock(&host->mu);
        uint64_t grace = host->lock_grace_until_ms;
        bool ever = host->control_ever_connected;
        int pending = host->pending_approvals;
        uint64_t now = tr_host_now_ms();
        int n_sessions = 0;
        for (int i = 0; i < TR_MAX_SESSIONS; ++i) {
            if (host->sessions[i]) n_sessions++;
        }
        bool require_approval = host->security.require_approval;
        bool lock_after = host->security.lock_after_control;
        bool direct_fixed = host->direct_fixed_key;
        pthread_mutex_unlock(&host->mu);
        char json[512];
        snprintf(json, sizeof(json),
                 "{\"now\":%llu,\"lockGraceUntil\":%llu,\"graceRemaining\":%lld,"
                 "\"controlEver\":%s,\"pendingApprovals\":%d,\"pause\":%s,\"sessions\":%d,"
                 "\"requireApproval\":%s,\"lockAfterControl\":%s,\"directFixed\":%s}",
                 (unsigned long long)now, (unsigned long long)grace,
                 (long long)((int64_t)grace - (int64_t)now), ever ? "true" : "false", pending,
                 atomic_load(&host->approval_pause) ? "true" : "false", n_sessions,
                 require_approval ? "true" : "false",
                 lock_after ? "true" : "false",
                 direct_fixed ? "true" : "false");
        send_json(conn, 200, json);
        return;
    }

    if (strcmp(req->path, "/control/inject") == 0) {
        char id[64] = {0}, owner[64] = {0}, mode_s[16] = {0};
        tailhttp_query_param(req, "id", id, sizeof(id));
        tailhttp_query_param(req, "owner", owner, sizeof(owner));
        tailhttp_query_param(req, "mode", mode_s, sizeof(mode_s));
        bool connected = true;
        query_flag(req, "connected", &connected);
        bool direct = false;   /* session authenticated through the Direct Network listener */
        query_flag(req, "direct", &direct);
        tr_session_mode_t mode = TR_SESSION_MODE_VIEW;
        if (strcmp(mode_s, "control") == 0) mode = TR_SESSION_MODE_CONTROL;
        if (!id[0] || !owner[0] || strlen(id) >= sizeof(((tr_session_t *)0)->id)) {
            send_json(conn, 400, "{\"error\":\"bad id/owner\"}");
            return;
        }
        pthread_mutex_lock(&host->mu);
        if (find_fake(id)) {
            pthread_mutex_unlock(&host->mu);
            send_json(conn, 409, "{\"error\":\"exists\"}");
            return;
        }
        int slot = -1;
        for (int i = 0; i < TR_MAX_SESSIONS && slot < 0; ++i) {
            if (!host->sessions[i]) slot = i;
        }
        if (slot < 0) {
            pthread_mutex_unlock(&host->mu);
            send_json(conn, 429, "{\"error\":\"full\"}");
            return;
        }
        tr_session_t *s = fake_session_new(host, id, owner, mode, connected);
        if (!s) {
            pthread_mutex_unlock(&host->mu);
            send_json(conn, 500, "{\"error\":\"oom\"}");
            return;
        }
        s->direct = direct;
        host->sessions[slot] = s;
        tr_host_refresh_idle_inhibit_locked(host);
        pthread_mutex_unlock(&host->mu);
        send_json(conn, 200, "{\"ok\":true}");
        return;
    }

    if (strcmp(req->path, "/control/connected") == 0) {
        char id[64] = {0};
        tailhttp_query_param(req, "id", id, sizeof(id));
        bool connected = false;
        query_flag(req, "connected", &connected);
        pthread_mutex_lock(&host->mu);
        tr_session_t *s = find_fake(id);
        if (!s) {
            pthread_mutex_unlock(&host->mu);
            send_json(conn, 404, "{\"error\":\"no session\"}");
            return;
        }
        atomic_store(&s->connected, connected);
        if (connected && !atomic_load(&s->ever_connected)) {
            atomic_store(&s->ever_connected, true);
            atomic_store(&s->connected_wall_ms, tr_host_wall_ms());
            atomic_store(&s->connected_mono_ms, tr_host_now_ms());
        }
        tr_host_refresh_idle_inhibit_locked(host);
        pthread_mutex_unlock(&host->mu);
        send_json(conn, 200, "{\"ok\":true}");
        return;
    }

    if (strcmp(req->path, "/control/tick") == 0) {
        /* Stands in for the reaper thread (not started in this harness). */
        tr_host_maybe_lock(host);
        send_json(conn, 200, "{\"ok\":true}");
        return;
    }

    if (strcmp(req->path, "/control/security") == 0) {
        bool ra = false, lc = false;
        query_flag(req, "requireApproval", &ra);
        query_flag(req, "lockAfterControl", &lc);
        pthread_mutex_lock(&host->mu);
        host->security.require_approval = ra;
        host->security.lock_after_control = lc;
        if (!lc) {
            host->lock_grace_until_ms = 0;
            host->control_ever_connected = false;
        }
        pthread_mutex_unlock(&host->mu);
        send_json(conn, 200, "{\"ok\":true}");
        return;
    }

    if (strcmp(req->path, "/control/direct") == 0) {
        /* Start (once) a Direct Network listener on an ephemeral port and switch the
         * active credential between fixed key and rotating code. */
        bool fixed = false;
        query_flag(req, "fixed", &fixed);
        pthread_mutex_lock(&host->direct_ctrl_mu);
        pthread_mutex_lock(&host->mu);
        if (!host->direct_http) {
            host->direct_want_enabled = true;
            snprintf(host->direct_token, sizeof(host->direct_token), "FixedKey123");
            pthread_mutex_unlock(&host->mu);
            tailhttp_server_t *srv = tr_host_start_direct_listener(host, 0);
            pthread_mutex_lock(&host->mu);
            if (srv) {
                host->direct_http = srv;
                host->direct_port = tailhttp_port(srv);
            }
        }
        host->direct_fixed_key = fixed;
        unsigned port = host->direct_port;
        pthread_mutex_unlock(&host->mu);
        pthread_mutex_unlock(&host->direct_ctrl_mu);
        char json[128];
        snprintf(json, sizeof(json), "{\"port\":%u,\"token\":\"FixedKey123\",\"fixed\":%s}",
                 port, fixed ? "true" : "false");
        send_json(conn, port ? 200 : 500, json);
        return;
    }

    if (strcmp(req->path, "/control/reset") == 0) {
        /* Fresh state between contract tests: drop fake sessions, pending approvals,
         * the lock grace window and the in-memory security settings. */
        pthread_mutex_lock(&host->mu);
        for (int i = 0; i < TR_MAX_SESSIONS; ++i) {
            tr_session_t *s = host->sessions[i];
            if (s) {
                host->sessions[i] = NULL;
                pthread_mutex_destroy(&s->media_mu);
                free(s);
            }
        }
        bool any_approval = false;
        for (int i = 0; i < TR_MAX_SESSIONS; ++i) {
            if (host->approvals[i].active) any_approval = true;
        }
        memset(host->approvals, 0, sizeof(host->approvals));
        host->pending_approvals = 0;
        atomic_store(&host->approval_pause, false);
        if (any_approval && host->approval_cv_init) pthread_cond_broadcast(&host->approval_cv);
        host->security.require_approval = false;
        host->security.lock_after_control = false;
        host->lock_grace_until_ms = 0;
        host->control_ever_connected = false;
        tr_host_refresh_idle_inhibit_locked(host);
        pthread_mutex_unlock(&host->mu);
        send_json(conn, 200, "{\"ok\":true}");
        return;
    }

    if (strcmp(req->path, "/control/overlay") == 0) {
        /* Smoke the floating sessions overlay on a real compositor (needs WAYLAND_DISPLAY). */
        bool start = true;
        query_flag(req, "start", &start);
        if (!start) {
            tr_sessions_overlay_stop();
            send_json(conn, 200, "{\"running\":false}");
            return;
        }
        static tr_overlay_callbacks_t cb;
        cb.ctx = host;
        cb.fill = overlay_fill_cb;
        cb.decide = overlay_decide_cb;
        int rc = tr_sessions_overlay_start(&cb);
        char json[96];
        snprintf(json, sizeof(json), "{\"rc\":%d,\"wayland\":%s}", rc,
                 getenv("WAYLAND_DISPLAY") ? "true" : "false");
        send_json(conn, rc == 0 ? 200 : 500, json);
        return;
    }

    if (strcmp(req->path, "/control/stop") == 0) {
        send_json(conn, 200, "{\"ok\":true}");
        g_stop = 1;
        return;
    }

    send_json(conn, 404, "{\"error\":\"not found\"}");
}

int main(int argc, char **argv) {
    if (argc != 3) {
        fprintf(stderr, "Usage: %s <web_dir> <http_port>\n", argv[0]);
        return 2;
    }
    signal(SIGPIPE, SIG_IGN);
    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = on_signal;
    sigaction(SIGINT, &sa, NULL);
    sigaction(SIGTERM, &sa, NULL);

    tr_host_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.port = (uint16_t)atoi(argv[2]);
    cfg.https_port = 7443;
    cfg.web_dir = argv[1];
    cfg.no_serve = true;

    g_host = tr_host_create(&cfg);
    if (!g_host) {
        fprintf(stderr, "host create failed\n");
        return 1;
    }
    /* Pose as a reachable tailnet node so raw TCP can impersonate remote peers. */
    snprintf(g_host->ts.url, sizeof(g_host->ts.url), "https://%s", TEST_TAILNET_AUTHORITY);
    g_host->ts.running = true;
    snprintf(g_host->ts.ipv4, sizeof(g_host->ts.ipv4), "100.64.0.1");

    if (tr_host_start_http(g_host) != 0) {
        fprintf(stderr, "http start failed\n");
        return 1;
    }

    tailhttp_config_t ccfg;
    memset(&ccfg, 0, sizeof(ccfg));
    ccfg.bind_addr = "127.0.0.1";
    ccfg.port = 0;
    ccfg.on_request = control_on_request;
    tailhttp_server_t *control = tailhttp_create(&ccfg);
    if (!control || tailhttp_start(control) != 0) {
        fprintf(stderr, "control server failed\n");
        return 1;
    }

    printf("%u %u\n", (unsigned)tailhttp_port(g_host->http), (unsigned)tailhttp_port(control));
    fflush(stdout);

    while (!g_stop) {
        struct timespec ts = { 0, 200 * 1000 * 1000L };
        nanosleep(&ts, NULL);
    }

    tailhttp_stop(control);
    tailhttp_destroy(control);
    if (g_host->direct_http) {
        tailhttp_stop(g_host->direct_http);
        tailhttp_destroy(g_host->direct_http);
        g_host->direct_http = NULL;
    }
    tr_host_destroy(g_host);
    return 0;
}
