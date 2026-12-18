#include "tr_session_policy.h"

#include <ctype.h>
#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

static bool ascii_ieq(const char *a, const char *b) {
    if (!a || !b) return false;
    while (*a && *b) {
        if (tolower((unsigned char)*a) != tolower((unsigned char)*b)) return false;
        ++a;
        ++b;
    }
    return *a == '\0' && *b == '\0';
}

bool tr_session_mode_parse_str(const char *s, tr_session_mode_t *out) {
    if (!s || !s[0]) return false;
    tr_session_mode_t mode;
    if (ascii_ieq(s, TR_SESSION_MODE_VIEW_STR)) {
        mode = TR_SESSION_MODE_VIEW;
    } else if (ascii_ieq(s, TR_SESSION_MODE_CONTROL_STR)) {
        mode = TR_SESSION_MODE_CONTROL;
    } else {
        return false;
    }
    if (out) *out = mode;
    return true;
}

bool tr_session_mode_parse_jv(const tr_jv_t *v, tr_session_mode_t *out) {
    if (!tr_jv_is_str(v)) return false;
    const char *s = tr_jv_str(v, NULL);
    if (!s) return false;
    return tr_session_mode_parse_str(s, out);
}

const char *tr_session_mode_str(tr_session_mode_t mode) {
    return (mode == TR_SESSION_MODE_CONTROL) ? TR_SESSION_MODE_CONTROL_STR : TR_SESSION_MODE_VIEW_STR;
}

tr_mutation_verdict_t tr_session_mutation_decide(const tr_mutation_ctx_t *ctx) {
    if (!ctx) return TR_MUTATION_DENY_NO_CONTROL;
    if (ctx->local) return TR_MUTATION_ALLOW;
    if (ctx->header_session_found) {
        return (ctx->header_session_mode == TR_SESSION_MODE_CONTROL)
                   ? TR_MUTATION_ALLOW
                   : TR_MUTATION_DENY_VIEW_ONLY;
    }
    /* Legacy callers (no or unknown session header) are matched by peer address:
     * an approved control session allows the request, a view session reports
     * view-only, and otherwise (when approval is required) the caller needs a
     * control session it does not have. Without approval the legacy caller is
     * allowed only while it holds no view session. */
    if (ctx->caller_has_control) return TR_MUTATION_ALLOW;
    if (ctx->caller_has_view) return TR_MUTATION_DENY_VIEW_ONLY;
    return ctx->approval_required ? TR_MUTATION_DENY_NO_CONTROL : TR_MUTATION_ALLOW;
}

const char *tr_session_mutation_code(tr_mutation_verdict_t v) {
    switch (v) {
    case TR_MUTATION_DENY_VIEW_ONLY: return "view_only";
    case TR_MUTATION_DENY_NO_CONTROL: return "approval_required";
    default: return "";
    }
}

const char *tr_session_mutation_message(tr_mutation_verdict_t v) {
    switch (v) {
    case TR_MUTATION_DENY_VIEW_ONLY:
        return "This session is view-only. Remote control is disabled for it.";
    case TR_MUTATION_DENY_NO_CONTROL:
        return "Remote control requires approval on this device.";
    default:
        return "";
    }
}

uint64_t tr_approval_wait_ms(void) {
    const char *env = getenv("TAILREMOTE_APPROVAL_WAIT_MS");
    if (!env || !env[0]) return TR_APPROVAL_WAIT_MS;
    char *end = NULL;
    errno = 0;
    unsigned long long v = strtoull(env, &end, 10);
    if (errno != 0 || !end || *end != '\0' || env[0] < '0' || env[0] > '9') {
        return TR_APPROVAL_WAIT_MS;
    }
    if (v < 500ULL) v = 500ULL;
    if (v > 60000ULL) v = 60000ULL;
    return (uint64_t)v;
}

void tr_format_duration_ms(uint64_t ms, char *out, size_t cap) {
    if (!out || cap == 0) return;
    uint64_t total_sec = ms / 1000ULL;
    uint64_t days = total_sec / 86400ULL;
    uint64_t hours = (total_sec % 86400ULL) / 3600ULL;
    uint64_t minutes = (total_sec % 3600ULL) / 60ULL;
    uint64_t seconds = total_sec % 60ULL;
    if (days > 0) {
        snprintf(out, cap, "%llud %lluh", (unsigned long long)days, (unsigned long long)hours);
    } else if (hours > 0) {
        snprintf(out, cap, "%lluh %02llum", (unsigned long long)hours, (unsigned long long)minutes);
    } else if (minutes > 0) {
        snprintf(out, cap, "%llum %02llus", (unsigned long long)minutes, (unsigned long long)seconds);
    } else {
        snprintf(out, cap, "%llus", (unsigned long long)seconds);
    }
}

void tr_format_clock_local(int64_t wall_ms, char *out, size_t cap) {
    if (!out || cap == 0) return;
    out[0] = '\0';
    if (wall_ms <= 0) return;
    time_t secs = (time_t)(wall_ms / 1000);
    struct tm tm_buf;
    if (localtime_r(&secs, &tm_buf) == NULL) return;
    snprintf(out, cap, "%02d:%02d", tm_buf.tm_hour, tm_buf.tm_min);
}

static const char *const k_lock_omarchy[] = { "lock", "hyprlock", "swaylock", NULL };
static const char *const k_lock_generic[] = { "hyprlock", "swaylock", "loginctl", NULL };

bool tr_lock_select_command(bool omarchy_detected, tr_lock_find_fn find, void *ctx,
                            const char *argv_out[4]) {
    if (!argv_out) return false;
    for (int i = 0; i < 4; ++i) argv_out[i] = NULL;
    if (!find) return false;
    const char *const *candidates = omarchy_detected ? k_lock_omarchy : k_lock_generic;
    for (size_t i = 0; candidates[i]; ++i) {
        const char *cmd = candidates[i];
        if (!find(cmd, ctx)) continue;
        if (strcmp(cmd, "loginctl") == 0) {
            /* Locks every logind session when no session id is given; GNOME/KDE listen for it. */
            argv_out[0] = "loginctl";
            argv_out[1] = "lock-session";
        } else {
            argv_out[0] = cmd;
        }
        return true;
    }
    return false;
}
