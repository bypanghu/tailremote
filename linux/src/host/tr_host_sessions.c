#include "tr_host_internal.h"
#include "capture/tr_capture_scale.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define TR_VDISP_CREATE_LEASE_MS      30000ULL
#define TR_VDISP_MIN_W                640
#define TR_VDISP_MAX_W                7680
#define TR_VDISP_MIN_H                480
#define TR_VDISP_MAX_H                4320
/* Headless output tr_capture_ensure_headless creates and reconfigures. */
#define TR_VDISP_OUTPUT_NAME          "TAILREMOTE"

bool tr_host_parse_valid_fps(const tr_jv_t *v, int *out) {
    if (!tr_jv_is_int(v)) return false;
    int64_t f = tr_jv_i64(v, 0);
    if (f == 30 || f == 60 || f == 90 || f == 120) {
        *out = (int)f;
        return true;
    }
    return false;
}

bool tr_host_parse_bitrate_limit(const tr_jv_t *obj, uint32_t *out) {
    const tr_jv_t *v = tr_jv_get(obj, "maxBitrateMbps");
    if (!v || v->type == TR_JV_NULL) {
        *out = 50000000u;
        return true;
    }
    if (!tr_jv_is_num(v)) return false;
    double mbps = tr_jv_num(v, 50.0);
    if (mbps < 1.0) mbps = 1.0;
    if (mbps > 50.0) mbps = 50.0;
    *out = (uint32_t)(mbps * 1000000.0);
    return true;
}

void tr_host_handle_control_state(tr_host_t *host, tailhttp_conn_t *conn,
                                  const tailhttp_req_t *req, bool is_direct_req) {
    char caller[64];
    tr_host_get_caller_ip(host, req, is_direct_req, caller, sizeof(caller));
    bool active = false;
    bool need_wake = false;
    tr_session_t *to_close[TR_MAX_SESSIONS];
    int close_count = 0;
    pthread_mutex_lock(&host->mu);
    for (int i = 0; i < TR_MAX_SESSIONS; ++i) {
        tr_session_t *s = host->sessions[i];
        if (s && strcmp(s->owner, caller) == 0) {
            if (strcmp(req->method, "POST") == 0) {
                if (s->rtc) tailrtc_send_datachannel(s->rtc, "direction-switched", 18);
                tr_host_detach_session_locked(host, s);
                to_close[close_count++] = s;
            } else {
                active = true;
            }
        }
        pending_offer_t *po = &host->pending_offers_list[i];
        if (po->active && !po->invalidated && strcmp(po->owner, caller) == 0) {
            if (strcmp(req->method, "POST") == 0) {
                po->invalidated = true;
            } else {
                active = true;
            }
        }
    }
    if (close_count > 0) {
        tr_host_refresh_idle_inhibit_locked(host);
        need_wake = tr_host_update_idle_state_locked(host);
    }
    pthread_mutex_unlock(&host->mu);
    for (int i = 0; i < close_count; ++i) {
        tr_host_teardown_session_resources(to_close[i]);
    }
    if (need_wake) tr_host_wake_reaper(host);
    tailhttp_send_json(conn, 200, active ? "{\"viewing\":true}" : "{\"viewing\":false}",
                      active ? 16 : 17, NULL);
}

tr_session_t *tr_host_find_session_locked(tr_host_t *host, const char *sid, const char *owner) {
    if (!host || !sid || !owner) return NULL;
    for (int i = 0; i < TR_MAX_SESSIONS; ++i) {
        tr_session_t *s = host->sessions[i];
        if (s && strcmp(s->id, sid) == 0 && strcmp(s->owner, owner) == 0) {
            return s;
        }
    }
    return NULL;
}

void tr_host_handle_session_routes(tr_host_t *host, tailhttp_conn_t *conn,
                                   const tailhttp_req_t *req, bool is_direct_req) {
    /* Path: /api/sessions/<id>[/stats|/audio|/stream|/display] */
    const char *rest = req->path + strlen("/api/sessions/");
    const char *slash = strchr(rest, '/');
    char sid[64];
    const char *sub = "";
    if (slash) {
        size_t slen = (size_t)(slash - rest);
        if (slen == 0 || slen >= sizeof(sid)) {
            tailhttp_send_error(conn, 404, "Session closed", NULL, false);
            return;
        }
        memcpy(sid, rest, slen);
        sid[slen] = '\0';
        sub = slash;
    } else {
        snprintf(sid, sizeof(sid), "%s", rest);
    }

    char owner[64];
    tr_host_get_caller_ip(host, req, is_direct_req, owner, sizeof(owner));

    if (strcmp(req->method, "DELETE") == 0 && sub[0] == '\0') {
        bool need_wake = false;
        pthread_mutex_lock(&host->mu);
        tr_session_t *s = tr_host_find_session_locked(host, sid, owner);
        if (!s) {
            pthread_mutex_unlock(&host->mu);
            tailhttp_send_error(conn, 404, "Session closed", NULL, false);
            return;
        }
        tr_host_detach_session_locked(host, s);
        tr_host_refresh_idle_inhibit_locked(host);
        need_wake = tr_host_update_idle_state_locked(host);
        pthread_mutex_unlock(&host->mu);
        tr_host_teardown_session_resources(s);
        if (need_wake) tr_host_wake_reaper(host);
        tailhttp_send_json(conn, 200, "{}", 2, NULL);
        return;
    }

    if (strcmp(req->method, "GET") == 0 && strcmp(sub, "/stats") == 0) {
        pthread_mutex_lock(&host->mu);
        tr_session_t *s = tr_host_find_session_locked(host, sid, owner);
        if (!s) {
            pthread_mutex_unlock(&host->mu);
            tailhttp_send_error(conn, 404, "Session closed", NULL, false);
            return;
        }
        tailrtc_stats_t rstats;
        memset(&rstats, 0, sizeof(rstats));
        if (s->rtc) tailrtc_get_stats(s->rtc, &rstats);
        char npath[96] = {0};
        if (!s->direct) {
            tr_tailscale_peer_network_path(&host->ts, s->owner, npath, sizeof(npath));
        }

        tr_jb_t jb;
        tr_jb_init(&jb, 512);
        tr_jb_obj_begin(&jb);
        tr_jb_kv_str(&jb, "encoderImplementation", s->backend[0] ? s->backend : "vaapi");
        tr_jb_kv_bool(&jb, "powerEfficientEncoder", true);
        tr_jb_kv_uint(&jb, "framesEncoded", atomic_load(&s->frames_encoded));
        tr_jb_kv_uint(&jb, "frameWidth", s->frame_width);
        tr_jb_kv_uint(&jb, "frameHeight", s->frame_height);
        tr_jb_kv_uint(&jb, "targetBitrate",
                      rstats.target_bitrate_bps ? rstats.target_bitrate_bps : s->target_bitrate_bps);
        tr_jb_kv_uint(&jb, "maxBitrate", s->max_bitrate_bps);
        tr_jb_kv_int(&jb, "captureFps", s->fps);
        tr_jb_kv_double(&jb, "totalEncodeTime", s->total_encode_sec);
        tr_jb_kv_str(&jb, "error", s->last_error);
        if (npath[0]) tr_jb_kv_str(&jb, "networkPath", npath);
        tr_jb_obj_end(&jb);
        pthread_mutex_unlock(&host->mu);

        size_t jlen = 0;
        char *json = tr_jb_take(&jb, &jlen);
        tailhttp_send_json(conn, 200, json, jlen, NULL);
        free(json);
        return;
    }

    if (strcmp(req->method, "POST") == 0 && strcmp(sub, "/audio") == 0) {
        tr_jv_t *body = tr_json_parse(req->body ? req->body : "", req->body_len);
        const char *offer_sdp = tr_jv_str(tr_jv_get(body, "sdp"), NULL);
        if (!offer_sdp || !offer_sdp[0]) {
            tr_json_free(body);
            tailhttp_send_error(conn, 400, "Missing sdp", NULL, false);
            return;
        }
        pthread_mutex_lock(&host->mu);
        tr_session_t *s = tr_host_find_session_locked(host, sid, owner);
        if (!s || !s->rtc) {
            pthread_mutex_unlock(&host->mu);
            tr_json_free(body);
            tailhttp_send_error(conn, 404, "Session closed", NULL, false);
            return;
        }
        const char *ips[1] = { s->host_ip };
        char answer_sdp[16384];
        int rc = tailrtc_renegotiate_offer(s->rtc, offer_sdp, ips, 1, answer_sdp, sizeof(answer_sdp));
        if (rc == 0 && !s->audio) {
            tr_host_start_audio(s);
            s->audio_enabled = true;
        }
        pthread_mutex_unlock(&host->mu);
        tr_json_free(body);

        if (rc != 0) {
            tailhttp_send_error(conn, 400, "Audio renegotiation failed", NULL, false);
            return;
        }
        tr_jb_t jb;
        tr_jb_init(&jb, strlen(answer_sdp) + 64);
        tr_jb_obj_begin(&jb);
        tr_jb_kv_str(&jb, "sdp", answer_sdp);
        tr_jb_obj_end(&jb);
        size_t jlen = 0;
        char *json = tr_jb_take(&jb, &jlen);
        tailhttp_send_json(conn, 200, json, jlen, NULL);
        free(json);
        return;
    }

    if (strcmp(req->method, "POST") == 0 && strcmp(sub, "/stream") == 0) {
        tr_jv_t *body = tr_json_parse(req->body ? req->body : "", req->body_len);
        if (!tr_jv_is_obj(body)) {
            tr_json_free(body);
            tailhttp_send_error(conn, 400, "Invalid JSON body", NULL, false);
            return;
        }
        pthread_mutex_lock(&host->mu);
        tr_session_t *s = tr_host_find_session_locked(host, sid, owner);
        if (!s) {
            pthread_mutex_unlock(&host->mu);
            tr_json_free(body);
            tailhttp_send_error(conn, 404, "Session closed", NULL, false);
            return;
        }
        int new_fps = s->fps;
        const tr_jv_t *fv = tr_jv_get(body, "fps");
        if (fv && tr_host_parse_valid_fps(fv, &new_fps)) s->fps = new_fps;
        if (tr_jv_bool(tr_jv_get(body, "updateBitrate"), false)) {
            uint32_t cap = s->max_bitrate_bps;
            if (tr_host_parse_bitrate_limit(body, &cap)) {
                s->max_bitrate_bps = cap;
                if (s->rtc) tailrtc_set_bitrate_limits(s->rtc, 300000u, cap);
                pthread_mutex_lock(&s->media_mu);
                if (s->enc) tr_encoder_set_bitrate(s->enc, cap);
                pthread_mutex_unlock(&s->media_mu);
            }
        }
        const tr_jv_t *sc = tr_jv_get(body, "showCursor");
        if (tr_jv_is_bool(sc)) {
            s->show_cursor = tr_jv_bool(sc, s->show_cursor);
            pthread_mutex_lock(&s->media_mu);
            if (s->cap) tr_capture_set_show_cursor(s->cap, s->show_cursor);
            pthread_mutex_unlock(&s->media_mu);
        }
        pthread_mutex_unlock(&host->mu);
        tr_json_free(body);
        tailhttp_send_json(conn, 200, "{}", 2, NULL);
        return;
    }

    if (strcmp(req->method, "POST") == 0 && strcmp(sub, "/display") == 0) {
        tr_jv_t *body = tr_json_parse(req->body ? req->body : "", req->body_len);
        if (!tr_jv_is_obj(body)) {
            tr_json_free(body);
            tailhttp_send_error(conn, 400, "Invalid JSON body", NULL, false);
            return;
        }
        const char *disp_id = tr_jv_str(tr_jv_get(body, "displayId"),
                                        tr_jv_str(tr_jv_get(body, "displayID"), ""));
        if (!disp_id[0]) {
            tr_json_free(body);
            tailhttp_send_error(conn, 400, "Missing displayId", NULL, false);
            return;
        }
        pthread_mutex_lock(&host->mu);
        tr_session_t *s = tr_host_find_session_locked(host, sid, owner);
        if (!s) {
            pthread_mutex_unlock(&host->mu);
            tr_json_free(body);
            tailhttp_send_error(conn, 404, "Session closed", NULL, false);
            return;
        }
        int new_fps = s->fps;
        const tr_jv_t *fv = tr_jv_get(body, "fps");
        if (fv && tr_host_parse_valid_fps(fv, &new_fps)) s->fps = new_fps;
        pthread_mutex_lock(&s->media_mu);
        tr_capture_t *old_cap = s->cap;
        s->cap = NULL;
        pthread_mutex_unlock(&s->media_mu);
        if (old_cap) {
            tr_capture_stop(old_cap);
            tr_capture_destroy(old_cap);
        }
        snprintf(s->display_id, sizeof(s->display_id), "%s", disp_id);
        if (s->input) {
            tr_input_set_output(s->input, s->display_id);
        }
        tr_capture_t *new_cap = tr_host_create_capture(s);
        int crc = new_cap ? tr_capture_start(new_cap) : -1;
        if (crc == 0) {
            pthread_mutex_lock(&s->media_mu);
            s->cap = new_cap;
            pthread_mutex_unlock(&s->media_mu);
        } else if (new_cap) {
            tr_capture_destroy(new_cap);
        }
        atomic_store(&s->force_idr, true);
        pthread_mutex_unlock(&host->mu);
        tr_json_free(body);
        if (crc != 0) {
            tailhttp_send_error(conn, 500, "Could not switch display", NULL, false);
            return;
        }
        tailhttp_send_json(conn, 200, "{}", 2, NULL);
        return;
    }

    tailhttp_send_error(conn, 404, "Not found", NULL, false);
}

static void compute_virtual_pixels(int logical_w, int logical_h, bool hidpi,
                                   int *pw_out, int *ph_out, float *scale_out) {
    int scale_int = hidpi ? 2 : 1;
    int pw = logical_w * scale_int;
    int ph = logical_h * scale_int;
    if (pw < TR_VDISP_MIN_W) pw = TR_VDISP_MIN_W;
    if (pw > TR_VDISP_MAX_W) pw = TR_VDISP_MAX_W;
    if (ph < TR_VDISP_MIN_H) ph = TR_VDISP_MIN_H;
    if (ph > TR_VDISP_MAX_H) ph = TR_VDISP_MAX_H;
    pw &= ~1;
    ph &= ~1;
    *pw_out = pw;
    *ph_out = ph;
    *scale_out = (float)scale_int;
}

static bool is_virtual_display_id(tr_host_t *host, const char *id) {
    if (!id || !id[0]) return false;
    if (strcmp(id, "virtual") == 0 || strcmp(id, "TAILREMOTE") == 0) return true;
    pthread_mutex_lock(&host->mu);
    bool match_headless = host->headless_name[0] && strcmp(id, host->headless_name) == 0;
    pthread_mutex_unlock(&host->mu);
    if (match_headless) return true;

    tr_display_t displays[TR_MAX_DISPLAYS];
    int n = tr_capture_list_displays(displays, TR_MAX_DISPLAYS);
    for (int i = 0; i < n; ++i) {
        if (displays[i].headless &&
            (strcmp(displays[i].id, id) == 0 || strcmp(displays[i].name, id) == 0)) {
            return true;
        }
    }
    return false;
}

/* Current compositor state of the managed virtual output (the one tr_capture_ensure_headless
 * drives); `id` may be any alias accepted by is_virtual_display_id. False when the output
 * does not exist right now. */
static bool find_managed_virtual_display(const char *id, tr_display_t *out) {
    tr_display_t displays[TR_MAX_DISPLAYS];
    int n = tr_capture_list_displays(displays, TR_MAX_DISPLAYS);
    for (int i = 0; i < n; ++i) {
        if (strcmp(displays[i].id, TR_VDISP_OUTPUT_NAME) != 0) continue;
        if (!id || !id[0] || strcmp(id, "virtual") == 0 ||
            strcmp(displays[i].id, id) == 0 || strcmp(displays[i].name, id) == 0) {
            *out = displays[i];
            return true;
        }
    }
    return false;
}

static void send_virtual_display_response(tailhttp_conn_t *conn, const char *out_name,
                                          int pw, int ph, float scale) {
    tr_display_t displays[TR_MAX_DISPLAYS];
    int n = tr_capture_list_displays(displays, TR_MAX_DISPLAYS);
    for (int i = 0; i < n; ++i) {
        if (strcmp(displays[i].id, out_name) == 0 || strcmp(displays[i].name, out_name) == 0) {
            tr_jb_t jb;
            tr_jb_init(&jb, 256);
            tr_host_write_display_json(&jb, &displays[i]);
            size_t jlen = 0;
            char *json = tr_jb_take(&jb, &jlen);
            tailhttp_send_json(conn, 200, json, jlen, NULL);
            free(json);
            return;
        }
    }
    tr_display_t synth;
    memset(&synth, 0, sizeof(synth));
    snprintf(synth.id, sizeof(synth.id), "%s", out_name[0] ? out_name : "TAILREMOTE");
    snprintf(synth.name, sizeof(synth.name), "%s", synth.id);
    synth.width = pw;
    synth.height = ph;
    synth.refresh_hz = 60;
    synth.scale = scale;
    synth.headless = true;
    tr_jb_t jb;
    tr_jb_init(&jb, 256);
    tr_host_write_display_json(&jb, &synth);
    size_t jlen = 0;
    char *json = tr_jb_take(&jb, &jlen);
    tailhttp_send_json(conn, 200, json, jlen, NULL);
    free(json);
}

/* Parsed POST /api/displays and /api/displays/{id}/mode body.
 * width/height are logical dimensions, exactly like the hiDPI form. Raw values stay 64-bit
 * until they have passed the range checks, so nothing is narrowed before validation. */
typedef struct {
    bool    has_size;       /* width or height present (otherwise defaults / standalone scale) */
    int64_t width;          /* logical */
    int64_t height;
    bool    has_scale;      /* scalePercent present */
    int     scale_percent;  /* validated standard candidate, 100..300 */
    bool    hidpi;          /* legacy 2x switch (ignored when has_scale) */
} vdisp_request_t;

#define TR_VDISP_SUPPORTED_SCALES_MSG "100, 125, 150, 175, 200, 225, 250, 300"
#define TR_VDISP_ERR_MSG_CAP 192

/* width/height member: absent or non-numeric values keep the legacy defaults; doubles are
 * range-checked before conversion so absurd magnitudes never narrow into a valid size. */
static bool vdisp_json_dim(const tr_jv_t *v, int64_t fallback, int64_t *out) {
    if (!v || v->type != TR_JV_NUMBER) {
        *out = fallback;
        return true;
    }
    if (v->u.num.is_int) {
        *out = v->u.num.i;
        return true;
    }
    const double d = v->u.num.d;
    if (!(d >= -2147483648.0 && d <= 2147483647.0)) return false;
    *out = (int64_t)d;
    return true;
}

/* Parses the request body. On failure sets *err (constant storage) and *status for the HTTP
 * response. scalePercent must be one of the standard integer candidates; the compositor fit
 * for the target pixel size is checked separately when resolving. */
static bool parse_virtual_display_request(const tr_jv_t *body, vdisp_request_t *out,
                                          const char **err, int *status) {
    memset(out, 0, sizeof(*out));
    const tr_jv_t *wv = tr_jv_get(body, "width");
    const tr_jv_t *hv = tr_jv_get(body, "height");
    const tr_jv_t *sv = tr_jv_get(body, "scalePercent");
    out->has_size = (wv != NULL || hv != NULL);
    if (!vdisp_json_dim(wv, 1920, &out->width) || !vdisp_json_dim(hv, 1080, &out->height)) {
        *err = "Invalid display dimensions";
        *status = 400;
        return false;
    }
    out->hidpi = tr_jv_bool(tr_jv_get(body, "hiDPI"), false);
    if (sv != NULL) {
        if (!tr_jv_is_int(sv)) {
            *err = "scalePercent must be an integer percentage.";
            *status = 400;
            return false;
        }
        const int64_t p = tr_jv_i64(sv, 0);
        bool supported = false;
        for (int i = 0; i < TR_SCALE_PERCENT_CANDIDATE_COUNT; ++i) {
            if ((int64_t)TR_SCALE_PERCENT_CANDIDATES[i] == p) {
                supported = true;
                break;
            }
        }
        if (!supported) {
            *err = "Unsupported scalePercent. Supported: " TR_VDISP_SUPPORTED_SCALES_MSG ".";
            *status = 400;
            return false;
        }
        out->has_scale = true;
        out->scale_percent = (int)p;
    }
    return true;
}

static void format_supported_scales(int pixel_w, int pixel_h, char *out, size_t cap) {
    int scales[TR_SCALE_PERCENT_CANDIDATE_COUNT];
    int n = tr_capture_supported_scale_percents(pixel_w, pixel_h, scales,
                                                TR_SCALE_PERCENT_CANDIDATE_COUNT);
    size_t len = 0;
    out[0] = '\0';
    for (int i = 0; i < n && len + 16 < cap; ++i) {
        int written = snprintf(out + len, cap - len, "%s%d", i ? ", " : "", scales[i]);
        if (written < 0 || (size_t)written >= cap - len) break;
        len += (size_t)written;
    }
}

/* Turns a parsed request into compositor pixel dimensions and scale. Dynamic error text is
 * written into the caller's msg buffer (no shared mutable state between requests).
 *
 *  - {scalePercent} alone keeps the virtual output's current pixel size (and refresh) and
 *    only changes its scale; rejected (422) when the compositor cannot honour the scale
 *    for that pixel size or when no virtual output exists.
 *  - {width, height, scalePercent} uses logical dimensions that must map to whole even
 *    pixels at that scale (otherwise 400, never a silently distorted size).
 *  - {width, height, hiDPI} keeps the legacy 1x/2x behaviour (clamped, rounded to even).
 */
static bool resolve_virtual_display_request(const vdisp_request_t *req, const tr_display_t *cur,
                                            int *pw_out, int *ph_out, float *scale_out,
                                            int *refresh_out, const char **err, int *status,
                                            char *msg, size_t msg_cap) {
    int pw = 0, ph = 0, refresh = 60;
    float scale = 1.0f;

    if (req->has_scale && !req->has_size) {
        if (!cur) {
            *err = "Virtual display not found.";
            *status = 422;
            return false;
        }
        if (!tr_capture_scale_percent_fits(req->scale_percent, cur->width, cur->height)) {
            char list[64];
            format_supported_scales(cur->width, cur->height, list, sizeof(list));
            snprintf(msg, msg_cap, "Scale %d%% is not supported at %dx%d. Supported: %s.",
                     req->scale_percent, cur->width, cur->height, list);
            *err = msg;
            *status = 422;
            return false;
        }
        pw = cur->width;
        ph = cur->height;
        refresh = (cur->refresh_hz > 0) ? cur->refresh_hz : 60;
        scale = (float)req->scale_percent / 100.0f;
    } else {
        const int64_t w = req->width;
        const int64_t h = req->height;
        if (w < TR_VDISP_MIN_W || w > TR_VDISP_MAX_W || h < TR_VDISP_MIN_H || h > TR_VDISP_MAX_H) {
            *err = "Invalid display dimensions";
            *status = 400;
            return false;
        }
        if (req->has_scale) {
            const int mult = tr_capture_scale_logical_multiple(req->scale_percent);
            pw = tr_capture_scale_pixel_size((int)w, req->scale_percent);
            ph = tr_capture_scale_pixel_size((int)h, req->scale_percent);
            if (pw <= 0 || ph <= 0) {
                snprintf(msg, msg_cap, "Width and height must be multiples of %d at %d%% scale.",
                         mult, req->scale_percent);
                *err = msg;
                *status = 400;
                return false;
            }
            if (pw > TR_VDISP_MAX_W || ph > TR_VDISP_MAX_H) {
                snprintf(msg, msg_cap, "Display dimensions exceed the %dx%d pixel limit at %d%% scale.",
                         TR_VDISP_MAX_W, TR_VDISP_MAX_H, req->scale_percent);
                *err = msg;
                *status = 400;
                return false;
            }
            scale = (float)req->scale_percent / 100.0f;
        } else {
            compute_virtual_pixels((int)w, (int)h, req->hidpi, &pw, &ph, &scale);
        }
    }

    *pw_out = pw;
    *ph_out = ph;
    *scale_out = scale;
    *refresh_out = refresh;
    return true;
}

/* Shared tail of every virtual display mutation (caller holds vdisp_mu): record the active
 * headless output, arm the idle lease and point input sessions at the output again. After a
 * mode or scale change the compositor re-emits output geometry, and the Wayland roundtrip
 * inside tr_input_set_output rebinds each virtual pointer to the current output so pointer
 * motion maps onto the new logical size. */
static void virtual_display_applied_locked(tr_host_t *host, const char *out_name) {
    pthread_mutex_lock(&host->mu);
    snprintf(host->headless_name, sizeof(host->headless_name), "%s", out_name);
    host->dynamic_headless = true;
    host->vdisp_lease_until_ms = tr_host_now_ms() + TR_VDISP_CREATE_LEASE_MS;
    for (int i = 0; i < TR_MAX_SESSIONS; ++i) {
        tr_session_t *s = host->sessions[i];
        if (s && s->input && strcmp(s->display_id, out_name) == 0) {
            tr_input_set_output(s->input, s->display_id);
        }
    }
    bool need_wake = tr_host_update_idle_state_locked(host);
    pthread_mutex_unlock(&host->mu);
    if (need_wake) tr_host_wake_reaper(host);
}

void tr_host_handle_displays(tr_host_t *host, tailhttp_conn_t *conn, const tailhttp_req_t *req) {
    if (strcmp(req->method, "POST") == 0 && strcmp(req->path, "/api/displays") == 0) {
        tr_jv_t *body = tr_json_parse(req->body ? req->body : "", req->body_len);
        vdisp_request_t vr;
        const char *err = NULL;
        int status = 400;
        char msg[TR_VDISP_ERR_MSG_CAP];
        bool ok = parse_virtual_display_request(body, &vr, &err, &status);
        tr_json_free(body);
        /* Creating always sizes the output: a bare {scalePercent} uses the default
         * 1920x1080 logical size at that scale. */
        if (ok && !vr.has_size) vr.has_size = true;
        int pw = 0, ph = 0, refresh = 60;
        float scale = 1.0f;
        if (ok) {
            ok = resolve_virtual_display_request(&vr, NULL, &pw, &ph, &scale, &refresh,
                                                 &err, &status, msg, sizeof(msg));
        }
        if (!ok) {
            tailhttp_send_error(conn, status, err, NULL, false);
            return;
        }

        char out_name[64] = {0};
        pthread_mutex_lock(&host->vdisp_mu);
        int ensure_rc = tr_capture_ensure_headless(pw, ph, refresh, scale, out_name, sizeof(out_name));
        if (ensure_rc != 0) {
            pthread_mutex_unlock(&host->vdisp_mu);
            tailhttp_send_error(conn, 500, "Could not create headless virtual display.", NULL, false);
            return;
        }
        virtual_display_applied_locked(host, out_name);
        pthread_mutex_unlock(&host->vdisp_mu);

        send_virtual_display_response(conn, out_name, pw, ph, scale);
        return;
    }

    if (strcmp(req->method, "DELETE") == 0 && strncmp(req->path, "/api/displays/", 14) == 0) {
        const char *id = req->path + 14;
        pthread_mutex_lock(&host->vdisp_mu);
        if (tr_capture_remove_headless(id) != 0) {
            pthread_mutex_unlock(&host->vdisp_mu);
            tailhttp_send_error(conn, 404, "Virtual display not found.", NULL, false);
            return;
        }
        pthread_mutex_lock(&host->mu);
        if (host->headless_name[0] &&
            (strcmp(host->headless_name, id) == 0 ||
             strcmp(id, "virtual") == 0 ||
             strcmp(id, "TAILREMOTE") == 0)) {
            host->headless_name[0] = '\0';
            host->dynamic_headless = false;
            host->idle_since_ms = 0;
            host->vdisp_lease_until_ms = 0;
        }
        pthread_mutex_unlock(&host->mu);
        pthread_mutex_unlock(&host->vdisp_mu);
        tailhttp_send_json(conn, 200, "{}", 2, NULL);
        return;
    }

    /* /api/displays/{id}/modes or /api/displays/{id}/mode */
    if (strncmp(req->path, "/api/displays/", 14) == 0) {
        const char *rest = req->path + 14;
        const char *slash = strchr(rest, '/');
        if (slash && strcmp(slash, "/modes") == 0 && strcmp(req->method, "GET") == 0) {
            tailhttp_send_json(conn, 200, "[]", 2, NULL);
            return;
        }
        if (slash && strcmp(slash, "/mode") == 0 && strcmp(req->method, "POST") == 0) {
            char disp_id[64] = {0};
            size_t id_len = (size_t)(slash - rest);
            if (id_len >= sizeof(disp_id)) id_len = sizeof(disp_id) - 1;
            memcpy(disp_id, rest, id_len);
            disp_id[id_len] = '\0';
            if (!is_virtual_display_id(host, disp_id)) {
                tailhttp_send_error(conn, 422, "Display mode changes are only supported on virtual displays.", NULL, false);
                return;
            }

            tr_jv_t *body = tr_json_parse(req->body ? req->body : "", req->body_len);
            vdisp_request_t vr;
            const char *err = NULL;
            int status = 400;
            char msg[TR_VDISP_ERR_MSG_CAP];
            bool ok = parse_virtual_display_request(body, &vr, &err, &status);
            tr_json_free(body);
            if (!ok) {
                tailhttp_send_error(conn, status, err, NULL, false);
                return;
            }
            const bool scale_only = (vr.has_scale && !vr.has_size);

            /* Lookup, resolution and the compositor update run under vdisp_mu so a
             * concurrent mode change cannot alter the pixel size a scale-only request
             * resolves against (it re-applies that size with the new scale). */
            int pw = 0, ph = 0, refresh = 60;
            float scale = 1.0f;
            int ensure_rc = -1;
            char out_name[64] = {0};
            pthread_mutex_lock(&host->vdisp_mu);
            tr_display_t cur;
            const tr_display_t *cur_p = find_managed_virtual_display(disp_id, &cur) ? &cur : NULL;
            ok = resolve_virtual_display_request(&vr, cur_p, &pw, &ph, &scale, &refresh,
                                                 &err, &status, msg, sizeof(msg));
            if (ok) {
                ensure_rc = tr_capture_ensure_headless(pw, ph, refresh, scale, out_name, sizeof(out_name));
                if (ensure_rc == 0) {
                    virtual_display_applied_locked(host, out_name);
                }
            }
            pthread_mutex_unlock(&host->vdisp_mu);

            if (!ok) {
                tailhttp_send_error(conn, status, err, NULL, false);
                return;
            }
            if (ensure_rc != 0) {
                tailhttp_send_error(conn, 422,
                                    scale_only ? "Could not apply display scale." : "Could not apply display mode.",
                                    NULL, false);
                return;
            }

            send_virtual_display_response(conn, out_name, pw, ph, scale);
            return;
        }
    }

    tailhttp_send_error(conn, 404, "Not found", NULL, false);
}
