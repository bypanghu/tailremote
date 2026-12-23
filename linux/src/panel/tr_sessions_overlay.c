#include "tr_panel_internal.h"
#include "host/tr_session_policy.h"
#include "tr_sessions_overlay.h"
#include "wlr-layer-shell-unstable-v1-client-protocol.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <poll.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/syscall.h>
#include <time.h>
#include <unistd.h>
#include <wayland-client.h>

#ifndef BTN_LEFT
#define BTN_LEFT 0x110
#endif

/*
 * Floating "remote sessions" card: wlr-layer-shell surface on the top layer, anchored
 * to the bottom-right corner, non-exclusive, no keyboard focus. It lists every incoming
 * session (peer IP, mode, established time, duration) and hosts the Approve / Deny
 * buttons for pending remote-control approvals. Rendering reuses the Hub's Omarchy
 * palette and dlopen'd cairo/pango stack so it tracks the live theme.
 */

#define OV_SHADOW         6.0
#define OV_WIDTH          320.0
#define OV_PAD            14.0
#define OV_HEADER_H       26.0
#define OV_ROW_H          28.0
#define OV_APPROVAL_H     68.0
#define OV_APPROVAL_GAP   10.0
#define OV_MARGIN_PX      16
#define OV_TICK_MS        1000
#define OV_THEME_CHECK_MS 5000
#define OV_NS             "tailremote-sessions"

enum { OV_BTN_NONE = -1, OV_BTN_APPROVE = 0, OV_BTN_DENY = 1, OV_BTN_TOGGLE = 2 };

typedef struct {
    struct wl_buffer *buffer;
    uint8_t *data;
    size_t size;
    int phys_w;
    int phys_h;
    bool busy;
} ov_buf_t;

typedef struct {
    tr_rect_t box;
    tr_rect_t approve;
    tr_rect_t deny;
    uint64_t id;
} ov_approval_rects_t;

typedef struct {
    tr_overlay_callbacks_t cb;
    tr_gfx_t gfx;

    struct wl_display *display;
    struct wl_registry *registry;
    struct wl_compositor *compositor;
    struct wl_shm *shm;
    struct zwlr_layer_shell_v1 *layer_shell;
    struct wl_seat *seat;
    uint32_t seat_version;
    struct wl_pointer *pointer;
    struct wl_surface *surface;
    struct zwlr_layer_surface_v1 *layer_surface;

    tr_output_info_t outputs[8];
    size_t output_count;
    int scale;

    ov_buf_t bufs[2];
    int width, height;         /* last configured size (logical) */
    int want_w, want_h;        /* size requested via set_size, awaiting configure */
    bool configured;
    bool mapped;
    bool size_pending;
    bool layer_closed;
    bool collapsed;            /* user preference; pending approvals always expand */
    bool dirty;
    tr_rect_t toggle;
    uint64_t pressed_approval_id;

    int event_fd;
    atomic_bool stop;
    pthread_t thread;
    bool thread_started;

    tr_omarchy_theme_t theme;
    tr_palette_t pal;
    char theme_path[PATH_MAX];
    int64_t theme_mtime;
    int64_t last_theme_check_ms;
    int64_t last_draw_ms;
    char lang[TR_I18N_LANG_MAX];

    tr_overlay_snapshot_t snap;
    ov_approval_rects_t approvals[TR_OVERLAY_MAX_APPROVALS];
    tr_rect_t rows[TR_OVERLAY_MAX_SESSIONS];

    double ptr_x, ptr_y;
    bool ptr_inside;
    int hovered_a, hovered_b;
    int pressed_a, pressed_b;
} tr_overlay_t;

static tr_overlay_t *g_ov = NULL;
static int g_ov_event_fd = -1;   /* read by tr_sessions_overlay_kick() from any thread */
static pthread_mutex_t g_ov_fd_mu = PTHREAD_MUTEX_INITIALIZER;

/* ------------------------------------------------------------------------
 * Shared memory buffers (same memfd approach as the Hub panel)
 * ---------------------------------------------------------------------- */

static int create_shm_fd(size_t size) {
    int fd = -1;
#ifdef SYS_memfd_create
    fd = (int)syscall(SYS_memfd_create, "tailremote-sessions", 1U /* MFD_CLOEXEC */);
#endif
    if (fd < 0) {
        char name[64];
        snprintf(name, sizeof(name), "/tailremote-sessions-%d-%ld", (int)getpid(),
                 (long)tr_panel_monotonic_ms());
        fd = shm_open(name, O_RDWR | O_CREAT | O_EXCL, 0600);
        if (fd >= 0) {
            shm_unlink(name);
            int flags = fcntl(fd, F_GETFD, 0);
            if (flags >= 0) (void)fcntl(fd, F_SETFD, flags | FD_CLOEXEC);
        }
    }
    if (fd < 0) return -1;
    if (ftruncate(fd, (off_t)size) != 0) {
        close(fd);
        return -1;
    }
    return fd;
}

static void on_buffer_release(void *data, struct wl_buffer *buffer) {
    (void)buffer;
    ov_buf_t *b = (ov_buf_t *)data;
    b->busy = false;
}

static const struct wl_buffer_listener g_buffer_listener = {
    .release = on_buffer_release,
};

static void ov_buf_destroy(ov_buf_t *b) {
    if (b->buffer) {
        wl_buffer_destroy(b->buffer);
        b->buffer = NULL;
    }
    if (b->data && b->size > 0) {
        munmap(b->data, b->size);
        b->data = NULL;
        b->size = 0;
    }
    b->phys_w = 0;
    b->phys_h = 0;
    b->busy = false;
}

static bool ov_buf_ensure(tr_overlay_t *ov, ov_buf_t *b, int phys_w, int phys_h) {
    if (b->buffer && b->phys_w == phys_w && b->phys_h == phys_h) return true;
    ov_buf_destroy(b);

    int stride = phys_w * 4;
    size_t size = (size_t)stride * (size_t)phys_h;
    int fd = create_shm_fd(size);
    if (fd < 0) return false;

    void *mem = mmap(NULL, size, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
    if (mem == MAP_FAILED) {
        close(fd);
        return false;
    }
    struct wl_shm_pool *pool = wl_shm_create_pool(ov->shm, fd, (int32_t)size);
    close(fd);
    if (!pool) {
        munmap(mem, size);
        return false;
    }
    b->buffer = wl_shm_pool_create_buffer(pool, 0, phys_w, phys_h, stride, WL_SHM_FORMAT_ARGB8888);
    wl_shm_pool_destroy(pool);
    if (!b->buffer) {
        munmap(mem, size);
        return false;
    }
    wl_buffer_add_listener(b->buffer, &g_buffer_listener, b);
    b->data = (uint8_t *)mem;
    b->size = size;
    b->phys_w = phys_w;
    b->phys_h = phys_h;
    b->busy = false;
    return true;
}

/* ------------------------------------------------------------------------
 * Theme + language
 * ---------------------------------------------------------------------- */

static void load_language(tr_overlay_t *ov) {
    char pref[TR_I18N_LANG_MAX] = "system";
    tr_settings_load_language(pref, sizeof(pref));
    tr_i18n_resolve_language(pref, ov->lang, sizeof(ov->lang));
}

static void resolve_theme_path(tr_overlay_t *ov) {
    char base[PATH_MAX];
    if (!tr_omarchy_resolve_base(base, sizeof(base))) {
        ov->theme_path[0] = '\0';
        return;
    }
    snprintf(ov->theme_path, sizeof(ov->theme_path), "%s/omarchy/current/theme/colors.toml", base);
}

static void load_theme(tr_overlay_t *ov) {
    tr_omarchy_theme_t theme;
    memset(&theme, 0, sizeof(theme));
    if (ov->theme_path[0]) {
        struct stat st;
        ov->theme_mtime = (stat(ov->theme_path, &st) == 0) ? (int64_t)st.st_mtime : 0;
    }
    (void)tr_omarchy_read_theme(&theme);
    ov->theme = theme;
    tr_panel_build_palette(&ov->theme, &ov->pal);
    ov->dirty = true;
}

static void maybe_refresh_theme(tr_overlay_t *ov, int64_t now) {
    if (now - ov->last_theme_check_ms < OV_THEME_CHECK_MS) return;
    ov->last_theme_check_ms = now;
    if (!ov->theme_path[0]) {
        resolve_theme_path(ov);
        if (!ov->theme_path[0]) return;
    }
    struct stat st;
    int64_t mtime = (stat(ov->theme_path, &st) == 0) ? (int64_t)st.st_mtime : 0;
    if (mtime != ov->theme_mtime) load_theme(ov);
}

/* ------------------------------------------------------------------------
 * Layout
 * ---------------------------------------------------------------------- */

static bool rect_contains(tr_rect_t r, double x, double y) {
    return x >= r.x && x <= (r.x + r.w) && y >= r.y && y <= (r.y + r.h);
}

static bool is_collapsed(const tr_overlay_t *ov) {
    return ov->collapsed && ov->snap.approval_count == 0;
}

static void compute_layout(tr_overlay_t *ov) {
    int n = ov->snap.session_count;
    int a = ov->snap.approval_count;
    if (is_collapsed(ov)) {
        ov->want_w = 58 + (int)(2 * OV_SHADOW);
        ov->want_h = 34 + (int)(2 * OV_SHADOW);
        ov->toggle = (tr_rect_t){OV_SHADOW, OV_SHADOW, 58, 34};
        return;
    }
    ov->toggle = a == 0
        ? (tr_rect_t){OV_SHADOW + OV_WIDTH - OV_PAD - 26, OV_SHADOW + OV_PAD, 26, OV_HEADER_H}
        : (tr_rect_t){0};
    double content_w = OV_WIDTH - 2.0 * OV_PAD;
    double h = 2.0 * OV_SHADOW + OV_PAD + OV_HEADER_H + (double)n * OV_ROW_H;
    if (a > 0) h += OV_APPROVAL_GAP + (double)a * OV_APPROVAL_H;
    h += OV_PAD - 4.0;
    ov->want_w = (int)(OV_WIDTH + 2.0 * OV_SHADOW);
    ov->want_h = (int)(h + 0.5);

    double x0 = OV_SHADOW + OV_PAD;
    double y = OV_SHADOW + OV_PAD + OV_HEADER_H;
    for (int i = 0; i < n && i < TR_OVERLAY_MAX_SESSIONS; ++i) {
        ov->rows[i] = (tr_rect_t){ x0, y, content_w, OV_ROW_H };
        y += OV_ROW_H;
    }
    if (a > 0) y += OV_APPROVAL_GAP;
    for (int j = 0; j < a && j < TR_OVERLAY_MAX_APPROVALS; ++j) {
        ov_approval_rects_t *r = &ov->approvals[j];
        r->id = ov->snap.approvals[j].id;
        r->box = (tr_rect_t){ x0, y, content_w, OV_APPROVAL_H };
        double bw = 68.0;
        double bh = 28.0;
        r->deny = (tr_rect_t){ x0 + content_w - OV_PAD * 0.5 - bw, y + OV_APPROVAL_H - bh - 10.0, bw, bh };
        r->approve = (tr_rect_t){ r->deny.x - 8.0 - bw - 8.0, r->deny.y, bw + 8.0, bh };
        y += OV_APPROVAL_H;
    }
}

/* ------------------------------------------------------------------------
 * Rendering
 * ---------------------------------------------------------------------- */

static const tr_text_style_t k_f_title = { "Inter, Sans", 12.0, TR_PANGO_WEIGHT_SEMIBOLD, TR_PANGO_ALIGN_LEFT, TR_PANGO_ELLIPSIZE_END };
static const tr_text_style_t k_f_ip    = { "JetBrains Mono, Monospace", 11.5, TR_PANGO_WEIGHT_MEDIUM, TR_PANGO_ALIGN_LEFT, TR_PANGO_ELLIPSIZE_END };
static const tr_text_style_t k_f_sub   = { "Inter, Sans", 11.5, TR_PANGO_WEIGHT_NORMAL, TR_PANGO_ALIGN_RIGHT, TR_PANGO_ELLIPSIZE_END };
static const tr_text_style_t k_f_row   = { "Inter, Sans", 13.0, TR_PANGO_WEIGHT_SEMIBOLD, TR_PANGO_ALIGN_LEFT, TR_PANGO_ELLIPSIZE_END };
static const tr_text_style_t k_f_hint  = { "Inter, Sans", 11.5, TR_PANGO_WEIGHT_NORMAL, TR_PANGO_ALIGN_LEFT, TR_PANGO_ELLIPSIZE_END };
static const tr_text_style_t k_f_btn   = { "Inter, Sans", 12.0, TR_PANGO_WEIGHT_SEMIBOLD, TR_PANGO_ALIGN_CENTER, TR_PANGO_ELLIPSIZE_END };

static void draw_overlay(tr_overlay_t *ov, cairo_t *cr) {
    const tr_gfx_t *g = &ov->gfx;
    const tr_palette_t *pal = &ov->pal;
    const char *lang = ov->lang;
    int64_t now = (int64_t)ov->snap.now_mono_ms;

    g->save(cr);
    g->scale(cr, (double)ov->scale, (double)ov->scale);

    tr_rect_t card = { OV_SHADOW, OV_SHADOW, (double)ov->want_w - 2.0 * OV_SHADOW,
                       (double)ov->want_h - 2.0 * OV_SHADOW };
    tr_panel_draw_card(g, cr, card, pal);

    if (is_collapsed(ov)) {
        char count[16];
        snprintf(count, sizeof(count), "%d", ov->snap.session_count);
        tr_panel_draw_circle_dot(g, cr, card.x + 13, card.y + card.h / 2, 4, pal->emerald);
        tr_panel_draw_text_box(g, cr, count, card.x + 20, card.y, 18, card.h, &k_f_btn, pal->fg);
        tr_panel_draw_text_box(g, cr, "‹", card.x + 40, card.y, 14, card.h, &k_f_btn, pal->fg_secondary);
        g->restore(cr);
        return;
    }
    tr_panel_draw_text_box(g, cr, tr_i18n_tr(lang, TR_I18N_KEY_OVERLAY_TITLE),
                           OV_SHADOW + OV_PAD, OV_SHADOW + OV_PAD, OV_WIDTH - 2.0 * OV_PAD - 30, OV_HEADER_H,
                           &k_f_title, pal->fg_secondary);
    if (ov->toggle.w > 0) {
        tr_panel_draw_secondary_btn(g, cr, ov->toggle, "›", false,
                                    ov->hovered_b == OV_BTN_TOGGLE, ov->pressed_b == OV_BTN_TOGGLE,
                                    &k_f_btn, pal);
    }

    for (int i = 0; i < ov->snap.session_count && i < TR_OVERLAY_MAX_SESSIONS; ++i) {
        const tr_overlay_session_t *s = &ov->snap.sessions[i];
        tr_rect_t row = ov->rows[i];
        if (i > 0) {
            tr_panel_draw_hline(g, cr, row.x + 18.0, row.x + row.w, row.y + 0.5, pal->divider);
        }
        tr_rgba_t dot = pal->fg_muted;
        if (s->connected) dot = (s->mode == TR_SESSION_MODE_CONTROL) ? pal->emerald : pal->accent_icon;
        tr_panel_draw_circle_dot(g, cr, row.x + 6.0, row.y + row.h * 0.5, 3.2, dot);

        double ip_w = row.w * 0.46;
        tr_panel_draw_text_box(g, cr, s->client_ip, row.x + 18.0, row.y, ip_w, row.h, &k_f_ip, pal->fg);

        char right[96];
        if (!s->connected) {
            snprintf(right, sizeof(right), "%s", tr_i18n_tr(lang, TR_I18N_KEY_OVERLAY_CONNECTING));
        } else {
            char clock[16];
            char dur[24];
            tr_format_clock_local(s->connected_wall_ms, clock, sizeof(clock));
            uint64_t elapsed = (now > (int64_t)s->connected_mono_ms)
                                   ? (uint64_t)(now - (int64_t)s->connected_mono_ms) : 0;
            tr_format_duration_ms(elapsed, dur, sizeof(dur));
            const char *mode = tr_i18n_tr(lang, (s->mode == TR_SESSION_MODE_CONTROL)
                                                   ? TR_I18N_KEY_OVERLAY_CONTROL
                                                   : TR_I18N_KEY_OVERLAY_VIEW);
            snprintf(right, sizeof(right), "%s · %s · %s", mode, clock, dur);
        }
        tr_panel_draw_text_box(g, cr, right, row.x + 18.0 + ip_w + 8.0, row.y,
                               row.w - 18.0 - ip_w - 8.0, row.h, &k_f_sub, pal->fg_secondary);
    }

    for (int j = 0; j < ov->snap.approval_count && j < TR_OVERLAY_MAX_APPROVALS; ++j) {
        const tr_overlay_approval_t *a = &ov->snap.approvals[j];
        const ov_approval_rects_t *r = &ov->approvals[j];
        tr_panel_fill_stroke_rounded_rect(g, cr, r->box.x, r->box.y, r->box.w, r->box.h, 10.0,
                                          pal->warning_bg, pal->warning_border, 1.0);

        char title[96];
        tr_i18n_trf(title, sizeof(title), lang, TR_I18N_KEY_SEC_REQUEST_FMT, "{ip}", a->client_ip);
        double text_w = r->deny.x - (r->box.x + 12.0) - 10.0;
        tr_panel_draw_text_box(g, cr, title, r->box.x + 12.0, r->box.y + 9.0, text_w, 20.0,
                               &k_f_row, pal->fg);

        uint64_t elapsed = (ov->snap.now_mono_ms > a->created_mono_ms)
                               ? ov->snap.now_mono_ms - a->created_mono_ms : 0;
        uint64_t remaining = (elapsed < a->wait_ms) ? (a->wait_ms - elapsed) / 1000ULL : 0;
        char secs[16];
        char hint[96];
        snprintf(secs, sizeof(secs), "%llu", (unsigned long long)remaining);
        tr_i18n_trf(hint, sizeof(hint), lang, TR_I18N_KEY_SEC_REQUEST_HINT, "{sec}", secs);
        tr_panel_draw_text_box(g, cr, hint, r->box.x + 12.0, r->box.y + 30.0, text_w, 18.0,
                               &k_f_hint, pal->warning);

        bool ap_hot = (ov->hovered_a == j && ov->hovered_b == OV_BTN_APPROVE);
        bool ap_prs = (ov->pressed_a == j && ov->pressed_b == OV_BTN_APPROVE);
        tr_rgba_t ap_bg = ap_prs ? pal->accent_press : ap_hot ? pal->accent_hover : pal->accent;
        tr_panel_fill_stroke_rounded_rect(g, cr, r->approve.x, r->approve.y, r->approve.w, r->approve.h,
                                          8.0, ap_bg, tr_panel_rgba_make(0, 0, 0, 0), 0.0);
        tr_panel_draw_text_box(g, cr, tr_i18n_tr(lang, TR_I18N_KEY_SEC_APPROVE),
                               r->approve.x, r->approve.y, r->approve.w, r->approve.h, &k_f_btn, pal->accent_fg);

        tr_panel_draw_secondary_btn(g, cr, r->deny, tr_i18n_tr(lang, TR_I18N_KEY_SEC_DENY), false,
                                    (ov->hovered_a == j && ov->hovered_b == OV_BTN_DENY),
                                    (ov->pressed_a == j && ov->pressed_b == OV_BTN_DENY), &k_f_btn, pal);
    }

    g->restore(cr);
}

static void apply_input_region(tr_overlay_t *ov, bool clickable);

static bool render_to_buffer(tr_overlay_t *ov) {
    int phys_w = ov->width * ov->scale;
    int phys_h = ov->height * ov->scale;
    if (phys_w <= 0 || phys_h <= 0) return false;

    ov_buf_t *slot = !ov->bufs[0].busy ? &ov->bufs[0] : (!ov->bufs[1].busy ? &ov->bufs[1] : NULL);
    if (!slot) return false;   /* both buffers still on screen; retry next tick */
    if (!ov_buf_ensure(ov, slot, phys_w, phys_h)) return false;
    memset(slot->data, 0, slot->size);   /* transparent: the card is drawn with rounded corners */

    cairo_surface_t *surf = ov->gfx.image_surface_create_for_data(
        slot->data, TR_CAIRO_FORMAT_ARGB32, phys_w, phys_h, phys_w * 4);
    if (!surf) return false;
    cairo_t *cr = ov->gfx.create(surf);
    if (!cr) {
        ov->gfx.surface_destroy(surf);
        return false;
    }
    draw_overlay(ov, cr);
    ov->gfx.surface_flush(surf);
    ov->gfx.destroy(cr);
    ov->gfx.surface_destroy(surf);

    slot->busy = true;
    wl_surface_set_buffer_scale(ov->surface, ov->scale);
    wl_surface_attach(ov->surface, slot->buffer, 0, 0);
    wl_surface_damage(ov->surface, 0, 0, ov->width, ov->height);
    apply_input_region(ov, true);
    wl_surface_commit(ov->surface);
    ov->mapped = true;
    return true;
}

static void apply_input_region(tr_overlay_t *ov, bool clickable) {
    struct wl_region *region = wl_compositor_create_region(ov->compositor);
    if (!region) return;
    if (clickable) {
        /* Only the toggle and approval buttons take input. */
        tr_rect_t *b = &ov->toggle;
        if (b->w > 0) wl_region_add(region, (int32_t)b->x, (int32_t)b->y, (int32_t)b->w, (int32_t)b->h);
        for (int j = 0; j < ov->snap.approval_count && j < TR_OVERLAY_MAX_APPROVALS; ++j) {
            b = &ov->approvals[j].approve;
            wl_region_add(region, (int32_t)b->x, (int32_t)b->y, (int32_t)b->w, (int32_t)b->h);
            b = &ov->approvals[j].deny;
            wl_region_add(region, (int32_t)b->x, (int32_t)b->y, (int32_t)b->w, (int32_t)b->h);
        }
    }
    wl_surface_set_input_region(ov->surface, region);
    wl_region_destroy(region);
}

static void hide_overlay(tr_overlay_t *ov) {
    if (!ov->surface) return;
    wl_surface_attach(ov->surface, NULL, 0, 0);
    wl_surface_commit(ov->surface);
    ov->mapped = false;
    ov->configured = false;   /* a fresh configure is required before the next buffer */
    ov->size_pending = false;
    ov->dirty = true;
    if (ov->pointer) {
        ov->ptr_inside = false;
        ov->hovered_a = OV_BTN_NONE;
        ov->hovered_b = OV_BTN_NONE;
        ov->pressed_a = OV_BTN_NONE;
        ov->pressed_b = OV_BTN_NONE;
    }
}

/* ------------------------------------------------------------------------
 * Wayland listeners
 * ---------------------------------------------------------------------- */

static void on_output_geometry(void *data, struct wl_output *o, int32_t x, int32_t y,
                               int32_t pw, int32_t ph, int32_t subpixel,
                               const char *make, const char *model, int32_t transform) {
    (void)data; (void)o; (void)x; (void)y; (void)pw; (void)ph; (void)subpixel;
    (void)make; (void)model; (void)transform;
}

static void on_output_mode(void *data, struct wl_output *o, uint32_t flags, int32_t w, int32_t h, int32_t r) {
    (void)data; (void)o; (void)flags; (void)w; (void)h; (void)r;
}

static void on_output_done(void *data, struct wl_output *o) {
    (void)data; (void)o;
}

static void on_output_scale(void *data, struct wl_output *o, int32_t factor) {
    (void)o;
    tr_overlay_t *ov = (tr_overlay_t *)data;
    if (factor < 1) factor = 1;
    if (factor > 4) factor = 4;
    for (size_t i = 0; i < ov->output_count; ++i) {
        if (ov->outputs[i].output == o) {
            ov->outputs[i].scale = factor;
            break;
        }
    }
    if (factor > ov->scale) {
        ov->scale = factor;
        ov->dirty = true;
    }
}

static const struct wl_output_listener g_output_listener = {
    .geometry = on_output_geometry,
    .mode = on_output_mode,
    .done = on_output_done,
    .scale = on_output_scale,
};

static void on_layer_configure(void *data, struct zwlr_layer_surface_v1 *ls, uint32_t serial,
                               uint32_t width, uint32_t height) {
    tr_overlay_t *ov = (tr_overlay_t *)data;
    zwlr_layer_surface_v1_ack_configure(ls, serial);
    if (width > 0 && height > 0) {
        ov->width = (int)width;
        ov->height = (int)height;
    } else {
        ov->width = ov->want_w;
        ov->height = ov->want_h;
    }
    ov->configured = true;
    ov->size_pending = false;
    ov->dirty = true;
}

static void on_layer_closed(void *data, struct zwlr_layer_surface_v1 *ls) {
    (void)ls;
    tr_overlay_t *ov = (tr_overlay_t *)data;
    ov->mapped = false;
    ov->configured = false;
    ov->size_pending = false;
    ov->layer_closed = true;
}

static const struct zwlr_layer_surface_v1_listener g_layer_listener = {
    .configure = on_layer_configure,
    .closed = on_layer_closed,
};

static void on_seat_capabilities(void *data, struct wl_seat *seat, uint32_t caps) {
    tr_overlay_t *ov = (tr_overlay_t *)data;
    if ((caps & WL_SEAT_CAPABILITY_POINTER) && !ov->pointer) {
        ov->pointer = wl_seat_get_pointer(seat);
    } else if (!(caps & WL_SEAT_CAPABILITY_POINTER) && ov->pointer) {
        wl_pointer_destroy(ov->pointer);
        ov->pointer = NULL;
    }
}

static void on_seat_name(void *data, struct wl_seat *seat, const char *name) {
    (void)data; (void)seat; (void)name;
}

static const struct wl_seat_listener g_seat_listener = {
    .capabilities = on_seat_capabilities,
    .name = on_seat_name,
};

/* Pointer hit-testing uses the same layout the renderer draws from. */
static void hit_test(tr_overlay_t *ov) {
    ov->hovered_a = OV_BTN_NONE;
    ov->hovered_b = OV_BTN_NONE;
    if (!ov->ptr_inside) return;
    if (ov->toggle.w > 0 && rect_contains(ov->toggle, ov->ptr_x, ov->ptr_y)) {
        ov->hovered_b = OV_BTN_TOGGLE;
        return;
    }
    for (int j = 0; j < ov->snap.approval_count && j < TR_OVERLAY_MAX_APPROVALS; ++j) {
        if (rect_contains(ov->approvals[j].approve, ov->ptr_x, ov->ptr_y)) {
            ov->hovered_a = j;
            ov->hovered_b = OV_BTN_APPROVE;
            return;
        }
        if (rect_contains(ov->approvals[j].deny, ov->ptr_x, ov->ptr_y)) {
            ov->hovered_a = j;
            ov->hovered_b = OV_BTN_DENY;
            return;
        }
    }
}

static void on_pointer_enter(void *data, struct wl_pointer *pointer, uint32_t serial,
                             struct wl_surface *surface, wl_fixed_t sx, wl_fixed_t sy) {
    (void)pointer; (void)serial; (void)surface;
    tr_overlay_t *ov = (tr_overlay_t *)data;
    ov->ptr_inside = true;
    ov->ptr_x = wl_fixed_to_double(sx);
    ov->ptr_y = wl_fixed_to_double(sy);
    hit_test(ov);
    ov->dirty = true;
}

static void on_pointer_leave(void *data, struct wl_pointer *pointer, uint32_t serial,
                             struct wl_surface *surface) {
    (void)pointer; (void)serial; (void)surface;
    tr_overlay_t *ov = (tr_overlay_t *)data;
    ov->ptr_inside = false;
    ov->pressed_a = OV_BTN_NONE;
    ov->pressed_b = OV_BTN_NONE;
    hit_test(ov);
    ov->dirty = true;
}

static void on_pointer_motion(void *data, struct wl_pointer *pointer, uint32_t time,
                              wl_fixed_t sx, wl_fixed_t sy) {
    (void)pointer; (void)time;
    tr_overlay_t *ov = (tr_overlay_t *)data;
    ov->ptr_x = wl_fixed_to_double(sx);
    ov->ptr_y = wl_fixed_to_double(sy);
    int ha = ov->hovered_a, hb = ov->hovered_b;
    hit_test(ov);
    if (ha != ov->hovered_a || hb != ov->hovered_b) ov->dirty = true;
}

static void on_pointer_button(void *data, struct wl_pointer *pointer, uint32_t serial,
                              uint32_t time, uint32_t button, uint32_t state) {
    (void)pointer; (void)serial; (void)time;
    tr_overlay_t *ov = (tr_overlay_t *)data;
    if (button != BTN_LEFT) return;
    if (state == WL_POINTER_BUTTON_STATE_PRESSED) {
        hit_test(ov);
        ov->pressed_a = ov->hovered_a;
        ov->pressed_b = ov->hovered_b;
        ov->pressed_approval_id = ov->pressed_a >= 0 ? ov->approvals[ov->pressed_a].id : 0;
        ov->dirty = true;
        return;
    }
    hit_test(ov);
    int a = ov->pressed_a;
    int b = ov->pressed_b;
    ov->pressed_a = OV_BTN_NONE;
    ov->pressed_b = OV_BTN_NONE;
    if (b == OV_BTN_TOGGLE && b == ov->hovered_b && ov->snap.approval_count == 0) {
        ov->collapsed = !ov->collapsed;
        ov->hovered_b = OV_BTN_NONE;
    } else if (a >= 0 && a == ov->hovered_a && b == ov->hovered_b && a < TR_OVERLAY_MAX_APPROVALS &&
        ov->cb.decide && ov->approvals[a].id != 0 && ov->approvals[a].id == ov->pressed_approval_id) {
        ov->cb.decide(ov->cb.ctx, ov->approvals[a].id, b == OV_BTN_APPROVE);
        /* Reflect the decision right away instead of waiting for the next poll. */
        ov->snap.approval_count = 0;
        apply_input_region(ov, false);
    }
    ov->pressed_approval_id = 0;
    ov->dirty = true;
}

static void on_pointer_frame(void *data, struct wl_pointer *pointer) {
    (void)data; (void)pointer;
}

static void on_pointer_axis(void *data, struct wl_pointer *pointer, uint32_t time, uint32_t axis,
                            wl_fixed_t value) {
    (void)data; (void)pointer; (void)time; (void)axis; (void)value;
}

static void on_pointer_axis_source(void *data, struct wl_pointer *pointer, uint32_t source) {
    (void)data; (void)pointer; (void)source;
}

static void on_pointer_axis_stop(void *data, struct wl_pointer *pointer, uint32_t time, uint32_t axis) {
    (void)data; (void)pointer; (void)time; (void)axis;
}

static void on_pointer_axis_discrete(void *data, struct wl_pointer *pointer, uint32_t axis, int32_t discrete) {
    (void)data; (void)pointer; (void)axis; (void)discrete;
}

static const struct wl_pointer_listener g_pointer_listener = {
    .enter = on_pointer_enter,
    .leave = on_pointer_leave,
    .motion = on_pointer_motion,
    .button = on_pointer_button,
    .frame = on_pointer_frame,
    .axis = on_pointer_axis,
    .axis_source = on_pointer_axis_source,
    .axis_stop = on_pointer_axis_stop,
    .axis_discrete = on_pointer_axis_discrete,
};

static void on_registry_global(void *data, struct wl_registry *reg, uint32_t name,
                               const char *iface, uint32_t version) {
    tr_overlay_t *ov = (tr_overlay_t *)data;
    if (strcmp(iface, wl_compositor_interface.name) == 0) {
        uint32_t v = (version < 4) ? version : 4;
        ov->compositor = (struct wl_compositor *)wl_registry_bind(reg, name, &wl_compositor_interface, v);
    } else if (strcmp(iface, wl_shm_interface.name) == 0) {
        ov->shm = (struct wl_shm *)wl_registry_bind(reg, name, &wl_shm_interface, 1);
    } else if (strcmp(iface, zwlr_layer_shell_v1_interface.name) == 0 && !ov->layer_shell) {
        uint32_t v = (version < 4) ? version : 4;
        ov->layer_shell = (struct zwlr_layer_shell_v1 *)wl_registry_bind(
            reg, name, &zwlr_layer_shell_v1_interface, v);
    } else if (strcmp(iface, wl_seat_interface.name) == 0 && !ov->seat) {
        uint32_t v = (version < 5) ? version : 5;
        ov->seat = (struct wl_seat *)wl_registry_bind(reg, name, &wl_seat_interface, v);
        ov->seat_version = v;
        wl_seat_add_listener(ov->seat, &g_seat_listener, ov);
    } else if (strcmp(iface, wl_output_interface.name) == 0 && ov->output_count < 8) {
        uint32_t v = (version < 2) ? version : 2;
        tr_output_info_t *o = &ov->outputs[ov->output_count++];
        o->output = (struct wl_output *)wl_registry_bind(reg, name, &wl_output_interface, v);
        o->name = name;
        o->scale = 1;
        wl_output_add_listener(o->output, &g_output_listener, ov);
    }
}

static void on_registry_remove(void *data, struct wl_registry *reg, uint32_t name) {
    (void)reg;
    tr_overlay_t *ov = (tr_overlay_t *)data;
    for (size_t i = 0; i < ov->output_count; ++i) {
        if (ov->outputs[i].name == name) {
            if (ov->outputs[i].output) {
                wl_output_destroy(ov->outputs[i].output);   /* bound at v<=2: no wl_output.release */
                ov->outputs[i].output = NULL;
            }
            break;
        }
    }
}

static const struct wl_registry_listener g_registry_listener = {
    .global = on_registry_global,
    .global_remove = on_registry_remove,
};

/* ------------------------------------------------------------------------
 * Surface lifecycle
 * ---------------------------------------------------------------------- */

static bool create_layer_surface(tr_overlay_t *ov) {
    if (!ov->surface) {
        ov->surface = wl_compositor_create_surface(ov->compositor);
        if (!ov->surface) return false;
    }
    ov->layer_surface = zwlr_layer_shell_v1_get_layer_surface(
        ov->layer_shell, ov->surface, NULL /* compositor picks the active output */,
        ZWLR_LAYER_SHELL_V1_LAYER_TOP, OV_NS);
    if (!ov->layer_surface) return false;
    zwlr_layer_surface_v1_add_listener(ov->layer_surface, &g_layer_listener, ov);
    zwlr_layer_surface_v1_set_anchor(ov->layer_surface,
        ZWLR_LAYER_SURFACE_V1_ANCHOR_BOTTOM | ZWLR_LAYER_SURFACE_V1_ANCHOR_RIGHT);
    zwlr_layer_surface_v1_set_exclusive_zone(ov->layer_surface, -1);
    zwlr_layer_surface_v1_set_margin(ov->layer_surface, 0, OV_MARGIN_PX, OV_MARGIN_PX, 0);
    zwlr_layer_surface_v1_set_keyboard_interactivity(
        ov->layer_surface, ZWLR_LAYER_SURFACE_V1_KEYBOARD_INTERACTIVITY_NONE);
    ov->layer_closed = false;
    ov->configured = false;
    ov->size_pending = false;
    ov->width = 0;
    ov->height = 0;
    return true;
}

static void destroy_layer_surface(tr_overlay_t *ov) {
    if (ov->layer_surface) {
        zwlr_layer_surface_v1_destroy(ov->layer_surface);
        ov->layer_surface = NULL;
    }
    if (ov->surface) {
        wl_surface_destroy(ov->surface);
        ov->surface = NULL;
    }
    ov->mapped = false;
    ov->configured = false;
}

static void overlay_teardown(tr_overlay_t *ov) {
    if (ov->pointer) wl_pointer_destroy(ov->pointer);
    if (ov->seat) {
        if (ov->seat_version >= 5) wl_seat_release(ov->seat);
        else wl_seat_destroy(ov->seat);
        ov->seat = NULL;
    }
    destroy_layer_surface(ov);
    ov_buf_destroy(&ov->bufs[0]);
    ov_buf_destroy(&ov->bufs[1]);
    for (size_t i = 0; i < ov->output_count; ++i) {
        if (ov->outputs[i].output) wl_output_destroy(ov->outputs[i].output);
    }
    if (ov->layer_shell) zwlr_layer_shell_v1_destroy(ov->layer_shell);
    if (ov->shm) wl_shm_destroy(ov->shm);
    if (ov->compositor) wl_compositor_destroy(ov->compositor);
    if (ov->registry) wl_registry_destroy(ov->registry);
    if (ov->display) {
        wl_display_flush(ov->display);
        wl_display_disconnect(ov->display);
        ov->display = NULL;
    }
    tr_panel_gfx_unload(&ov->gfx);
}

/* ------------------------------------------------------------------------
 * Thread
 * ---------------------------------------------------------------------- */

static void refresh_snapshot(tr_overlay_t *ov) {
    tr_overlay_snapshot_t snap;
    memset(&snap, 0, sizeof(snap));
    if (ov->cb.fill) ov->cb.fill(ov->cb.ctx, &snap);
    if (snap.session_count != ov->snap.session_count || snap.approval_count != ov->snap.approval_count) {
        ov->dirty = true;
    }
    ov->snap = snap;
    compute_layout(ov);
}

static void *overlay_thread_main(void *arg) {
    tr_overlay_t *ov = (tr_overlay_t *)arg;
    ov->display = wl_display_connect(NULL);
    if (!ov->display) goto out;

    if (!tr_panel_gfx_load(&ov->gfx)) goto out;

    ov->registry = wl_display_get_registry(ov->display);
    wl_registry_add_listener(ov->registry, &g_registry_listener, ov);
    wl_display_roundtrip(ov->display);
    wl_display_roundtrip(ov->display);
    if (!ov->compositor || !ov->shm || !ov->layer_shell) goto out;

    load_language(ov);
    resolve_theme_path(ov);
    load_theme(ov);

    if (!create_layer_surface(ov)) goto out;
    /* Bind the seat before mapping so the first approve/deny click is delivered. */
    wl_display_roundtrip(ov->display);
    if (ov->pointer) wl_pointer_add_listener(ov->pointer, &g_pointer_listener, ov);

    int wl_fd = wl_display_get_fd(ov->display);
    int64_t now = tr_panel_monotonic_ms();
    ov->last_theme_check_ms = now;
    ov->last_draw_ms = 0;

    while (!atomic_load(&ov->stop)) {
        while (wl_display_prepare_read(ov->display) != 0) {
            if (wl_display_dispatch_pending(ov->display) < 0) goto out;
        }
        if (wl_display_flush(ov->display) < 0 && errno != EAGAIN) {
            wl_display_cancel_read(ov->display);
            goto out;
        }

        struct pollfd pfds[2];
        pfds[0].fd = wl_fd;
        pfds[0].events = POLLIN;
        pfds[0].revents = 0;
        pfds[1].fd = ov->event_fd;
        pfds[1].events = POLLIN;
        pfds[1].revents = 0;

        int pr = poll(pfds, 2, OV_TICK_MS);
        if (pr < 0) {
            wl_display_cancel_read(ov->display);
            if (errno == EINTR) continue;
            goto out;
        }
        if (pr > 0 && (pfds[0].revents & POLLIN)) {
            if (wl_display_read_events(ov->display) < 0 || wl_display_dispatch_pending(ov->display) < 0) {
                goto out;
            }
        } else {
            wl_display_cancel_read(ov->display);
        }
        if (pr > 0 && (pfds[1].revents & POLLIN)) {
            uint64_t val = 0;
            ssize_t rr = read(ov->event_fd, &val, sizeof(val));
            (void)rr;
            ov->dirty = true;
        }

        now = tr_panel_monotonic_ms();
        maybe_refresh_theme(ov, now);

        refresh_snapshot(ov);
        bool visible = (ov->snap.session_count > 0 || ov->snap.approval_count > 0);
        if (!visible) {
            if (ov->mapped || ov->configured) hide_overlay(ov);
            continue;
        }
        if (ov->layer_closed) {
            destroy_layer_surface(ov);
            if (!create_layer_surface(ov)) goto out;
        }
        if (!ov->configured) {
            if (!ov->size_pending) {
                zwlr_layer_surface_v1_set_size(ov->layer_surface, (uint32_t)ov->want_w, (uint32_t)ov->want_h);
                wl_surface_commit(ov->surface);   /* no buffer: ask for a configure at the new size */
                ov->size_pending = true;
            }
            continue;   /* wait for configure */
        }
        if (ov->width != ov->want_w || ov->height != ov->want_h) {
            if (!ov->size_pending) {
                zwlr_layer_surface_v1_set_size(ov->layer_surface, (uint32_t)ov->want_w, (uint32_t)ov->want_h);
                wl_surface_commit(ov->surface);   /* keeps the current buffer until configure */
                ov->size_pending = true;
            }
            /* Keep the old buffer until configure, but never accept clicks against stale geometry. */
            apply_input_region(ov, false);
            wl_surface_commit(ov->surface);
            ov->ptr_inside = false;
            ov->pressed_a = ov->pressed_b = OV_BTN_NONE;
            ov->dirty = true;
            continue;
        }
        ov->size_pending = false;

        if (ov->dirty || (now - ov->last_draw_ms) >= OV_TICK_MS) {
            if (render_to_buffer(ov)) {
                ov->last_draw_ms = now;
                ov->dirty = false;
            }
        }
    }

out:
    overlay_teardown(ov);
    return NULL;
}

/* ------------------------------------------------------------------------
 * Public API
 * ---------------------------------------------------------------------- */

int tr_sessions_overlay_start(const tr_overlay_callbacks_t *cb) {
    if (!cb || !cb->fill) return -1;
    pthread_mutex_lock(&g_ov_fd_mu);
    if (g_ov) {
        pthread_mutex_unlock(&g_ov_fd_mu);
        return 0;   /* already running */
    }
    tr_overlay_t *ov = (tr_overlay_t *)calloc(1, sizeof(*ov));
    if (!ov) {
        pthread_mutex_unlock(&g_ov_fd_mu);
        return -1;
    }
    ov->cb = *cb;
    ov->scale = 1;
    ov->hovered_a = OV_BTN_NONE;
    ov->hovered_b = OV_BTN_NONE;
    ov->pressed_a = OV_BTN_NONE;
    ov->pressed_b = OV_BTN_NONE;
    atomic_init(&ov->stop, false);
    ov->event_fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    if (ov->event_fd < 0) {
        free(ov);
        pthread_mutex_unlock(&g_ov_fd_mu);
        return -1;
    }
    if (pthread_create(&ov->thread, NULL, overlay_thread_main, ov) != 0) {
        close(ov->event_fd);
        free(ov);
        pthread_mutex_unlock(&g_ov_fd_mu);
        return -1;
    }
    ov->thread_started = true;
    g_ov = ov;
    g_ov_event_fd = ov->event_fd;
    pthread_mutex_unlock(&g_ov_fd_mu);
    return 0;
}

void tr_sessions_overlay_kick(void) {
    pthread_mutex_lock(&g_ov_fd_mu);
    int fd = g_ov_event_fd;
    pthread_mutex_unlock(&g_ov_fd_mu);
    if (fd < 0) return;
    uint64_t one = 1;
    ssize_t wr = write(fd, &one, sizeof(one));
    (void)wr;
}

void tr_sessions_overlay_stop(void) {
    pthread_mutex_lock(&g_ov_fd_mu);
    tr_overlay_t *ov = g_ov;
    g_ov = NULL;
    g_ov_event_fd = -1;
    pthread_mutex_unlock(&g_ov_fd_mu);
    if (!ov) return;
    atomic_store(&ov->stop, true);
    if (ov->event_fd >= 0) {
        uint64_t one = 1;
        ssize_t wr = write(ov->event_fd, &one, sizeof(one));
        (void)wr;
    }
    if (ov->thread_started) pthread_join(ov->thread, NULL);
    if (ov->event_fd >= 0) close(ov->event_fd);
    free(ov);
}
