#include "tr_panel_view.h"

#include <math.h>
#include <stdio.h>
#include <string.h>
#include <time.h>

static tr_i18n_key_t friendly_ts_subtitle_key(const tr_panel_state_t *st) {
    const char *e = st->network_error;
    if (e[0]) {
        if (strstr(e, "NeedsLogin") || strstr(e, "login")) return TR_I18N_KEY_HINT_TS_SIGNIN;
        if (strstr(e, "not found")) return TR_I18N_KEY_HINT_TS_NOT_INSTALLED;
        if (strstr(e, "not running") || strstr(e, "stopped") || strstr(e, "Stopped"))
            return TR_I18N_KEY_HINT_TS_NOT_RUNNING;
        return TR_I18N_KEY_HINT_TS_ATTENTION;
    }
    return st->url[0] ? TR_I18N_KEY_HINT_TS_SCAN_OR_COPY : TR_I18N_KEY_HINT_TS_NOT_CONNECTED;
}

/* Fonts shared by both content views; kept identical to the Hub's established type ramp. */
static const tr_text_style_t k_f_tab_sel = { "Inter, Sans", 11.5, TR_PANGO_WEIGHT_SEMIBOLD, TR_PANGO_ALIGN_LEFT, TR_PANGO_ELLIPSIZE_END };
static const tr_text_style_t k_f_tab     = { "Inter, Sans", 11.5, TR_PANGO_WEIGHT_MEDIUM, TR_PANGO_ALIGN_LEFT, TR_PANGO_ELLIPSIZE_END };
static const tr_text_style_t k_f_section = { "Inter, Sans", 12.0, TR_PANGO_WEIGHT_SEMIBOLD, TR_PANGO_ALIGN_LEFT, TR_PANGO_ELLIPSIZE_END };
static const tr_text_style_t k_f_host    = { "Inter, Sans", 15.0, TR_PANGO_WEIGHT_SEMIBOLD, TR_PANGO_ALIGN_LEFT, TR_PANGO_ELLIPSIZE_END };
static const tr_text_style_t k_f_hint    = { "Inter, Sans", 12.0, TR_PANGO_WEIGHT_NORMAL, TR_PANGO_ALIGN_LEFT, TR_PANGO_ELLIPSIZE_END };
static const tr_text_style_t k_f_mono    = { "JetBrains Mono, Monospace", 11.5, TR_PANGO_WEIGHT_MEDIUM, TR_PANGO_ALIGN_LEFT, TR_PANGO_ELLIPSIZE_MIDDLE };
static const tr_text_style_t k_f_port    = { "JetBrains Mono, Monospace", 10.5, TR_PANGO_WEIGHT_MEDIUM, TR_PANGO_ALIGN_CENTER, TR_PANGO_ELLIPSIZE_END };
static const tr_text_style_t k_f_btn     = { "Inter, Sans", 12.5, TR_PANGO_WEIGHT_SEMIBOLD, TR_PANGO_ALIGN_LEFT, TR_PANGO_ELLIPSIZE_END };
static const tr_text_style_t k_f_pill    = { "Inter, Sans", 11.5, TR_PANGO_WEIGHT_SEMIBOLD, TR_PANGO_ALIGN_LEFT, TR_PANGO_ELLIPSIZE_END };
static const tr_text_style_t k_f_peer    = { "Inter, Sans", 13.5, TR_PANGO_WEIGHT_SEMIBOLD, TR_PANGO_ALIGN_LEFT, TR_PANGO_ELLIPSIZE_END };
static const tr_text_style_t k_f_sub     = { "Inter, Sans", 11.5, TR_PANGO_WEIGHT_NORMAL, TR_PANGO_ALIGN_LEFT, TR_PANGO_ELLIPSIZE_END };
static const tr_text_style_t k_f_pbtn    = { "Inter, Sans", 11.5, TR_PANGO_WEIGHT_SEMIBOLD, TR_PANGO_ALIGN_CENTER, TR_PANGO_ELLIPSIZE_END };
static const tr_text_style_t k_f_ver     = { "JetBrains Mono, Monospace", 11.0, TR_PANGO_WEIGHT_MEDIUM, TR_PANGO_ALIGN_LEFT, TR_PANGO_ELLIPSIZE_END };
static const tr_text_style_t k_f_footer  = { "Inter, Sans", 12.0, TR_PANGO_WEIGHT_NORMAL, TR_PANGO_ALIGN_LEFT, TR_PANGO_ELLIPSIZE_END };
/* Settings view */
static const tr_text_style_t k_f_row     = { "Inter, Sans", 13.0, TR_PANGO_WEIGHT_SEMIBOLD, TR_PANGO_ALIGN_LEFT, TR_PANGO_ELLIPSIZE_END };
static const tr_text_style_t k_f_value   = { "Inter, Sans", 12.5, TR_PANGO_WEIGHT_NORMAL, TR_PANGO_ALIGN_RIGHT, TR_PANGO_ELLIPSIZE_END };
static const tr_text_style_t k_f_opt     = { "Inter, Sans", 12.5, TR_PANGO_WEIGHT_NORMAL, TR_PANGO_ALIGN_LEFT, TR_PANGO_ELLIPSIZE_END };
static const tr_text_style_t k_f_input   = { "JetBrains Mono, Monospace", 12.5, TR_PANGO_WEIGHT_MEDIUM, TR_PANGO_ALIGN_LEFT, TR_PANGO_ELLIPSIZE_END };
static const tr_text_style_t k_f_sbtn    = { "Inter, Sans", 12.0, TR_PANGO_WEIGHT_SEMIBOLD, TR_PANGO_ALIGN_CENTER, TR_PANGO_ELLIPSIZE_END };

/* ============================================================================
 * Settings disclosure: Language picker + Direct Network key management.
 * The fixed key itself is never shown; while editing, input is masked.
 * ============================================================================ */
static void render_settings(const tr_gfx_t *g, cairo_t *cr, const tr_layout_t *l,
                            const tr_palette_t *pal, const tr_panel_state_t *st,
                            tr_hit_t hovered, tr_hit_t pressed) {
    const char *lang = st->lang;
    const double pad = (double)TR_CARD_PAD;

    tr_panel_draw_text_box(g, cr, tr_i18n_tr(lang, TR_I18N_KEY_SETTINGS_TITLE),
                           (double)TR_OUTER_MARGIN + 2.0, l->settings_title_y,
                           220.0, 20.0, &k_f_section, pal->fg_secondary);
    tr_panel_draw_card(g, cr, l->settings_card, pal);

    /* --- Language row -------------------------------------------------- */
    bool lang_hot = (hovered.kind == TR_HIT_LANG_ROW || st->lang_open);
    if (lang_hot) {
        tr_panel_fill_stroke_rounded_rect(g, cr, l->lang_row.x, l->lang_row.y, l->lang_row.w, l->lang_row.h, 8.0,
                                          st->lang_open ? tr_panel_rgba_with_alpha(pal->fg, 0.03) : pal->hover,
                                          tr_panel_rgba_make(0, 0, 0, 0), 0.0);
    }
    tr_panel_draw_text_box(g, cr, tr_i18n_tr(lang, TR_I18N_KEY_LANGUAGE),
                           l->lang_row.x + 10.0, l->lang_row.y, 160.0, l->lang_row.h, &k_f_row, pal->fg);

    {
        /* Current choice as a right-aligned pill with a chevron */
        const char *cur = strcmp(st->lang_pref, "system") == 0
                              ? tr_i18n_tr(lang, TR_I18N_KEY_LANG_FOLLOW_SYSTEM)
                              : tr_i18n_language_label(st->lang_pref);
        if (!cur) cur = tr_i18n_language_label(lang);
        double vw = 0.0, vh = 0.0;
        double max_vw = l->lang_row.w - 200.0 - 40.0;
        if (max_vw < 80.0) max_vw = 80.0;
        tr_panel_measure_text(g, cr, cur, &k_f_value, max_vw, &vw, &vh);
        double pill_w = vw + 34.0;
        if (pill_w > max_vw + 34.0) pill_w = max_vw + 34.0;
        double pill_x = l->lang_row.x + l->lang_row.w - 10.0 - pill_w;
        tr_rect_t pill = { pill_x, l->lang_row.y + 7.0, pill_w, 26.0 };
        tr_panel_fill_stroke_rounded_rect(g, cr, pill.x, pill.y, pill.w, pill.h, 13.0,
                                          st->lang_open ? pal->accent_bg : pal->seg_track,
                                          st->lang_open ? pal->accent : pal->border, 1.0);
        tr_panel_draw_text_box(g, cr, cur, pill.x + 12.0, pill.y, pill.w - 30.0, pill.h, &k_f_value,
                               st->lang_open ? pal->fg : pal->fg_secondary);
        tr_panel_draw_icon_chevron_down(g, cr, pill.x + pill.w - 12.0, pill.y + pill.h * 0.5,
                                        st->lang_open ? pal->fg : pal->fg_secondary);
    }

    if (st->lang_open) {
        /* Option list: Follow System + the nine project languages, each in its native name */
        for (int i = 0; i < TR_LANG_OPTION_COUNT; ++i) {
            tr_rect_t r = l->lang_options[i];
            if (r.w <= 0.0) continue;
            bool selected = (i == 0) ? (strcmp(st->lang_pref, "system") == 0)
                                     : (strcmp(st->lang_pref, tr_i18n_language_code(i - 1)) == 0);
            bool opt_hot = (hovered.kind == TR_HIT_LANG_OPTION && hovered.peer_index == i);
            if (opt_hot) {
                tr_panel_fill_stroke_rounded_rect(g, cr, r.x, r.y, r.w, r.h, 6.0,
                                                  pal->hover, tr_panel_rgba_make(0, 0, 0, 0), 0.0);
            }
            const char *label = (i == 0) ? tr_i18n_tr(lang, TR_I18N_KEY_LANG_FOLLOW_SYSTEM)
                                         : tr_i18n_language_label(tr_i18n_language_code(i - 1));
            tr_panel_draw_text_box(g, cr, label, r.x + 10.0, r.y, r.w - 44.0, r.h, &k_f_opt,
                                   selected ? pal->fg : pal->fg_secondary);
            if (selected) {
                tr_panel_draw_icon_check(g, cr, r.x + r.w - 18.0, r.y + r.h * 0.5, pal->accent_icon);
            }
        }
    } else {
        tr_panel_draw_hline(g, cr, l->settings_card.x + pad, l->settings_card.x + l->settings_card.w - pad,
                            l->key_row.y - 6.5, pal->divider);

        /* --- Direct Network key row: label | Random/Fixed switch ----------- */
        const bool switch_on = tr_panel_key_switch_on(st);
        const double mode_w = 72.0;
        const double mode_x = l->key_toggle.x - 8.0 - mode_w;
        double label_w = mode_x - (l->key_row.x + 10.0) - 8.0;
        if (label_w < 60.0) label_w = 60.0;
        tr_panel_draw_text_box(g, cr, tr_i18n_tr(lang, TR_I18N_KEY_ACCESS_KEY),
                               l->key_row.x + 10.0, l->key_row.y, label_w, l->key_row.h, &k_f_row, pal->fg);

        const char *mode_label = tr_i18n_tr(lang, switch_on ? TR_I18N_KEY_ACCESS_KEY_FIXED
                                                            : TR_I18N_KEY_ACCESS_KEY_RANDOM);
        tr_panel_draw_text_box(g, cr, mode_label, mode_x, l->key_row.y, mode_w, l->key_row.h,
                               &k_f_value, switch_on ? pal->fg : pal->fg_secondary);
        tr_panel_draw_toggle_switch(g, cr, l->key_toggle, switch_on,
                                    hovered.kind == TR_HIT_KEY_TOGGLE, pal);

        if (switch_on) {
            /* Key editor and Save are visible only while the switch is on. */
            char masked[TR_PANEL_KEY_BUF_MAX * 3 + 4];
            size_t n = strlen(st->key_buf);
            size_t o = 0;
            for (size_t i = 0; i < n && o + 4 < sizeof(masked); ++i) {
                masked[o++] = (char)0xE2; masked[o++] = (char)0x80; masked[o++] = (char)0xA2; /* U+2022 */
            }
            masked[o++] = '|';
            masked[o] = '\0';
            const char *shown = n ? masked : tr_i18n_tr(lang, TR_I18N_KEY_ACCESS_KEY_PLACEHOLDER);
            bool in_hot = (hovered.kind == TR_HIT_KEY_INPUT);
            tr_rgba_t ibd = st->key_err ? pal->warning : (in_hot ? pal->border_strong : pal->accent);
            tr_rgba_t ibg = pal->bg;
            tr_panel_fill_stroke_rounded_rect(g, cr, l->key_input.x, l->key_input.y, l->key_input.w, l->key_input.h, 8.0,
                                              ibg, ibd, 1.5);
            tr_panel_draw_text_box(g, cr, shown, l->key_input.x + 12.0, l->key_input.y, l->key_input.w - 24.0,
                                   l->key_input.h, &k_f_input, n ? pal->fg : pal->fg_muted);

            const char *hint;
            tr_rgba_t hint_col = pal->fg_secondary;
            if (st->key_err) {
                hint = tr_i18n_tr(lang, TR_I18N_KEY_ACCESS_KEY_INVALID);
                hint_col = pal->warning;
            } else if (!st->host_running || st->host_port == 0) {
                hint = tr_i18n_tr(lang, TR_I18N_KEY_ACCESS_KEY_HOST_OFFLINE);
                hint_col = pal->warning;
            } else if (st->direct_fixed_key && n == 0) {
                hint = tr_i18n_tr(lang, TR_I18N_KEY_ACCESS_KEY_SHARE_HINT);
            } else {
                hint = tr_i18n_tr(lang, TR_I18N_KEY_ACCESS_KEY_INPUT_HINT);
            }
            tr_panel_draw_text_box(g, cr, hint, l->key_input.x, l->key_input.y + l->key_input.h + 6.0,
                                   l->key_input.w, 18.0, &k_f_hint, hint_col);

            /* Save (primary) */
            {
                bool sv_hot = (hovered.kind == TR_HIT_KEY_SAVE);
                bool sv_prs = (pressed.kind == TR_HIT_KEY_SAVE);
                bool can_save = n > 0 && tr_settings_valid_fixed_key(st->key_buf) && !st->key_err;
                tr_rgba_t bg = sv_prs ? pal->accent_press : sv_hot ? pal->accent_hover : pal->accent;
                tr_rgba_t fg = pal->accent_fg;
                if (!can_save) { bg = pal->surface_alt; fg = pal->fg_secondary; }
                tr_panel_fill_stroke_rounded_rect(g, cr, l->key_save.x, l->key_save.y, l->key_save.w, l->key_save.h,
                                                  8.0, bg, tr_panel_rgba_make(0, 0, 0, 0), 0.0);
                tr_panel_draw_text_box(g, cr, tr_i18n_tr(lang, TR_I18N_KEY_ACCESS_KEY_SAVE),
                                       l->key_save.x, l->key_save.y, l->key_save.w, l->key_save.h, &k_f_sbtn, fg);
            }
        } else {
            /* Random code readout under the switch row */
            if (st->direct_token[0]) {
                char val[96];
                tr_i18n_trf(val, sizeof(val), lang, TR_I18N_KEY_ACCESS_CODE_FMT, "{code}", st->direct_token);
                tr_panel_draw_text_box(g, cr, val, l->key_row.x + 10.0, l->key_row.y + l->key_row.h + 2.0,
                                       l->key_row.w - 20.0, 18.0, &k_f_hint, pal->fg_muted);
            }
        }
    }

    /* --- Security section: approval + lock-after-control switches ----------- */
    if (l->sec_approval_row.w > 0.0) {
        tr_panel_draw_hline(g, cr, l->settings_card.x + pad, l->settings_card.x + l->settings_card.w - pad,
                            l->sec_title_y - 7.5, pal->divider);
        tr_panel_draw_text_box(g, cr, tr_i18n_tr(lang, TR_I18N_KEY_SECURITY),
                               l->sec_approval_row.x + 10.0, l->sec_title_y, 220.0, 20.0,
                               &k_f_section, pal->fg_secondary);

        const struct { tr_rect_t row; tr_rect_t toggle; tr_i18n_key_t label; tr_i18n_key_t hint; bool on; tr_hit_kind_t hk; } sec_rows[2] = {
            { l->sec_approval_row, l->sec_approval_toggle, TR_I18N_KEY_SEC_APPROVE_CONTROL,
              TR_I18N_KEY_SEC_APPROVE_HINT, st->sec_require_approval, TR_HIT_SEC_APPROVAL_TOGGLE },
            { l->sec_lock_row, l->sec_lock_toggle, TR_I18N_KEY_SEC_LOCK_AFTER,
              TR_I18N_KEY_SEC_LOCK_HINT, st->sec_lock_after_control, TR_HIT_SEC_LOCK_TOGGLE },
        };
        for (int i = 0; i < 2; ++i) {
            tr_rect_t row = sec_rows[i].row;
            double label_w = sec_rows[i].toggle.x - (row.x + 10.0) - 12.0;
            if (label_w < 60.0) label_w = 60.0;
            tr_panel_draw_text_box(g, cr, tr_i18n_tr(lang, sec_rows[i].label),
                                   row.x + 10.0, row.y + 3.0, label_w, 21.0, &k_f_row, pal->fg);
            tr_panel_draw_text_box(g, cr, tr_i18n_tr(lang, sec_rows[i].hint),
                                   row.x + 10.0, row.y + 25.0, label_w, 20.0, &k_f_hint, pal->fg_muted);
            tr_panel_draw_toggle_switch(g, cr, sec_rows[i].toggle, sec_rows[i].on,
                                        hovered.kind == sec_rows[i].hk, pal);
        }
    }

    /* Done */
    tr_panel_draw_secondary_btn(g, cr, l->settings_done, tr_i18n_tr(lang, TR_I18N_KEY_SETTINGS_DONE),
                                false, hovered.kind == TR_HIT_SETTINGS_DONE,
                                pressed.kind == TR_HIT_SETTINGS_DONE, &k_f_sbtn, pal);
}

/* ============================================================================
 * Share This Device + My Devices (the default Hub content)
 * ============================================================================ */
static void render_share_and_devices(const tr_gfx_t *g, cairo_t *cr, tr_layout_t *l,
                                     const tr_palette_t *pal, const tr_panel_state_t *st,
                                     tr_hit_t hovered, tr_hit_t pressed, double scroll_y,
                                     int64_t now_ms) {
    const char *lang = st->lang;

    /* 3. Share section header */
    tr_panel_draw_text_box(g, cr, tr_i18n_tr(lang, TR_I18N_KEY_SHARE_THIS_DEVICE),
                           (double)TR_OUTER_MARGIN + 2.0, l->share_title_y,
                           220.0, 20.0, &k_f_section, pal->fg_secondary);

    /* 4. Share Card */
    tr_panel_draw_card(g, cr, l->share_card, pal);

    if (st->share_tab == TR_TAB_TAILSCALE) {
        /* 40x40 accent-tinted device icon badge */
        double badge_x = l->share_card.x + (double)TR_CARD_PAD;
        double badge_y = l->share_card.y + (double)TR_CARD_PAD;
        tr_panel_fill_stroke_rounded_rect(g, cr, badge_x, badge_y, 40.0, 40.0, 10.0,
                                          pal->accent_bg, tr_panel_rgba_make(0, 0, 0, 0), 0.0);
        tr_panel_draw_icon_device(g, cr, badge_x + 20.0, badge_y + 20.0, true, pal->accent_icon);

        double text_x = badge_x + 52.0;
        double text_w = l->qr_badge.x - text_x - 14.0;
        tr_panel_draw_text_box(g, cr, st->hostname, text_x, l->share_card.y + 15.0,
                               text_w, 22.0, &k_f_host, pal->fg);

        bool ts_ready = (st->url[0] != '\0' && st->network_error[0] == '\0');
        const char *hint_txt = tr_i18n_tr(lang, friendly_ts_subtitle_key(st));
        tr_rgba_t hint_col = ts_ready ? pal->fg_secondary : pal->warning;
        tr_panel_draw_text_box(g, cr, hint_txt, text_x, l->share_card.y + 37.0,
                               text_w, 18.0, &k_f_hint, hint_col);

        /* Primary Copy Link button (or One-Click Fix with AI when Tailscale isn't ready) */
        tr_hit_kind_t btn_hit = ts_ready ? TR_HIT_COPY_BTN : TR_HIT_AI_FIX;
        tr_panel_draw_share_action_btn(g, cr, l->copy_btn, &k_f_btn, pal, ts_ready,
                                       ts_ready && (now_ms < st->copied_until_ms),
                                       st->has_ai_cli, hovered.kind == btn_hit, pressed.kind == btn_hit, lang);

        /* QR Code Badge */
        if (st->qr_valid) {
            tr_panel_draw_qr_badge(g, cr, l->qr_badge, st->qr_buf, st->qr_valid,
                                   hovered.kind == TR_HIT_QR_BADGE, pal);
        }
    } else {
        /* Direct Network (LAN / VPN) Share Card */
        double badge_x = l->share_card.x + (double)TR_CARD_PAD;
        double badge_y = l->share_card.y + (double)TR_CARD_PAD;
        tr_panel_fill_stroke_rounded_rect(g, cr, badge_x, badge_y, 40.0, 40.0, 10.0,
                                          st->direct_enabled ? pal->accent_bg : tr_panel_rgba_with_alpha(pal->fg, 0.06),
                                          tr_panel_rgba_make(0, 0, 0, 0), 0.0);
        tr_panel_draw_icon_network(g, cr, badge_x + 20.0, badge_y + 20.0,
                                   st->direct_enabled ? pal->accent_icon : pal->fg_muted);

        double text_x = badge_x + 52.0;
        const char *dtitle = tr_i18n_tr(lang, TR_I18N_KEY_DIRECT_NETWORK);
        double title_tw = 0.0, title_th = 0.0;
        tr_panel_measure_text(g, cr, dtitle, &k_f_host, 180.0, &title_tw, &title_th);
        tr_panel_draw_text_box(g, cr, dtitle, text_x, l->share_card.y + 15.0,
                               title_tw + 4.0, 22.0, &k_f_host, pal->fg);

        {
            char port_txt[20];
            if (st->port_editing) {
                snprintf(port_txt, sizeof(port_txt), ":%s|", st->port_buf);
            } else {
                snprintf(port_txt, sizeof(port_txt), ":%u",
                         (unsigned)(st->direct_port ? st->direct_port : TR_DIRECT_DEFAULT_PORT));
            }
            double ptw = 0.0, pth = 0.0;
            tr_panel_measure_text(g, cr, port_txt, &k_f_port, 72.0, &ptw, &pth);
            double pw = ptw + 14.0;
            if (st->port_editing && pw < 62.0) pw = 62.0;
            double px = text_x + title_tw + 8.0;
            double py = l->share_card.y + 16.0;
            double max_pw = l->direct_toggle.x - px - 8.0;
            if (max_pw > 36.0 && pw > max_pw) pw = max_pw;
            l->direct_port_pill = (tr_rect_t){ px, py, pw, 20.0 };

            bool port_hot = (hovered.kind == TR_HIT_DIRECT_PORT);
            tr_rgba_t pbg = st->port_editing ? pal->bg
                          : port_hot         ? pal->hover
                                             : pal->seg_track;
            tr_rgba_t pbd = st->port_editing ? (st->port_err ? pal->warning : pal->accent)
                          : port_hot         ? pal->border_strong
                                             : pal->border;
            tr_rgba_t pfg = st->port_editing ? pal->fg
                          : port_hot         ? pal->fg
                                             : pal->fg_secondary;
            tr_panel_fill_stroke_rounded_rect(g, cr, px, py, pw, 20.0, 10.0,
                                              pbg, pbd, st->port_editing ? 1.5 : 1.0);
            tr_panel_draw_text_box(g, cr, port_txt, px, py, pw, 20.0, &k_f_port, pfg);
        }

        const char *dsub = st->direct_error[0] ? tr_i18n_tr(lang, TR_I18N_KEY_DIRECT_NEEDS_ATTENTION)
            : st->direct_enabled
            ? tr_i18n_tr(lang, TR_I18N_KEY_DIRECT_SUB_ACTIVE)
            : tr_i18n_tr(lang, TR_I18N_KEY_DIRECT_SUB_INACTIVE);
        double sub_w = l->direct_toggle.x - text_x - 12.0;
        tr_panel_draw_text_box(g, cr, dsub, text_x, l->share_card.y + 37.0,
                               sub_w, 18.0, &k_f_hint, st->direct_error[0] ? pal->warning : pal->fg_secondary);

        tr_panel_draw_toggle_switch(g, cr, l->direct_toggle, st->direct_enabled,
                                    hovered.kind == TR_HIT_DIRECT_TOGGLE, pal);

        if (st->direct_enabled) {
            /* Crisp 1px hairline divider */
            tr_panel_draw_hline(g, cr, l->share_card.x + (double)TR_CARD_PAD,
                                l->share_card.x + l->share_card.w - (double)TR_CARD_PAD,
                                l->share_card.y + 66.5, pal->divider);

            /* Interface selector pill */
            if (st->direct_addr_count > 0) {
                bool addr_hot = (st->direct_addr_count > 1 && hovered.kind == TR_HIT_DIRECT_ADDR);
                tr_panel_fill_stroke_rounded_rect(g, cr, l->direct_addr.x, l->direct_addr.y,
                                                  l->direct_addr.w, l->direct_addr.h, 8.0,
                                                  addr_hot ? pal->hover : tr_panel_rgba_with_alpha(pal->fg, 0.05),
                                                  addr_hot ? pal->border_strong : pal->border, 1.0);
                const char *ip = st->direct_addrs[st->direct_addr_index];
                tr_panel_draw_text_box(g, cr, ip, l->direct_addr.x + 10.0, l->direct_addr.y,
                                       l->direct_addr.w - 28.0, l->direct_addr.h, &k_f_mono, pal->fg);
                if (st->direct_addr_count > 1) {
                    tr_panel_draw_icon_chevron_down(g, cr, l->direct_addr.x + l->direct_addr.w - 13.0,
                                                    l->direct_addr.y + l->direct_addr.h * 0.5, pal->fg_secondary);
                }
            } else {
                tr_panel_draw_text_box(g, cr, tr_i18n_tr(lang, TR_I18N_KEY_DIRECT_NO_NETWORK),
                                       l->direct_addr.x, l->direct_addr.y,
                                       l->direct_addr.w, l->direct_addr.h, &k_f_hint, pal->fg_muted);
            }

            /* Direct Copy Link button (or Fix with AI when Direct Network has an error / no URL) */
            bool has_durl = (st->direct_url[0] != '\0' && st->direct_error[0] == '\0');
            tr_hit_kind_t dhit = has_durl ? TR_HIT_DIRECT_COPY : TR_HIT_AI_FIX;
            tr_panel_draw_share_action_btn(g, cr, l->direct_copy, &k_f_btn, pal, has_durl,
                                           has_durl && (now_ms < st->direct_copied_until_ms),
                                           st->has_ai_cli, hovered.kind == dhit, pressed.kind == dhit, lang);

            /* Rotate / reset icon button */
            bool rot_hot = (hovered.kind == TR_HIT_DIRECT_ROTATE);
            bool rot_prs = (pressed.kind == TR_HIT_DIRECT_ROTATE);
            tr_panel_fill_stroke_rounded_rect(g, cr, l->direct_rotate.x, l->direct_rotate.y,
                                              l->direct_rotate.w, l->direct_rotate.h, 8.0,
                                              rot_prs ? pal->press : rot_hot ? pal->hover : tr_panel_rgba_with_alpha(pal->fg, 0.05),
                                              rot_hot ? pal->border_strong : pal->border, 1.0);
            tr_panel_draw_icon_refresh(g, cr, l->direct_rotate.x + l->direct_rotate.w * 0.5,
                                       l->direct_rotate.y + l->direct_rotate.h * 0.5,
                                       rot_hot ? pal->fg : pal->fg_secondary);

            /* Direct QR Code Badge */
            if (st->direct_qr_valid) {
                tr_panel_draw_qr_badge(g, cr, l->direct_qr, st->direct_qr_buf, st->direct_qr_valid,
                                       hovered.kind == TR_HIT_DIRECT_QR, pal);
            }
        }
    }

    /* 5. My Devices section header */
    tr_panel_draw_text_box(g, cr, tr_i18n_tr(lang, TR_I18N_KEY_MY_DEVICES),
                           (double)TR_OUTER_MARGIN + 2.0, l->peers_title_y,
                           180.0, 20.0, &k_f_section, pal->fg_secondary);

    /* 6. Peers Card */
    tr_panel_draw_card(g, cr, l->peers_card, pal);

    g->save(cr);
    tr_panel_path_rounded_rect(g, cr, l->peers_card.x + 1.0, l->peers_card.y + (double)TR_PEERS_PAD_Y,
                               l->peers_card.w - 2.0, l->peers_card.h - 2.0 * (double)TR_PEERS_PAD_Y,
                               (double)TR_CARD_RADIUS - 3.0);
    g->clip(cr);

    if (st->peer_count == 0) {
        tr_text_style_t f_empty = k_f_hint;
        f_empty.align = TR_PANGO_ALIGN_CENTER;
        tr_panel_draw_text_box(g, cr,
                               tr_i18n_tr(lang, st->peers_scanning ? TR_I18N_KEY_DEVICES_SCANNING
                                                                  : TR_I18N_KEY_DEVICES_EMPTY),
                               l->peers_card.x + 16.0, l->peers_card.y + l->peers_card.h * 0.5 - 12.0,
                               l->peers_card.w - 32.0, 24.0, &f_empty, pal->fg_muted);
    } else {
        for (size_t i = 0; i < st->peer_count; ++i) {
            const tr_panel_peer_t *peer = &st->peers[i];
            tr_rect_t row = tr_panel_peer_row_rect(l, i, scroll_y);
            if (row.y + row.h < l->peers_card.y || row.y > l->peers_card.y + l->peers_card.h) {
                continue;
            }

            bool row_hot = ((hovered.kind == TR_HIT_PEER_ROW ||
                             hovered.kind == TR_HIT_PEER_NAME ||
                             hovered.kind == TR_HIT_PEER_ACTION) &&
                            hovered.peer_index == (int)i);
            if (row_hot) {
                tr_panel_set_color(g, cr, pal->hover);
                g->rectangle(cr, row.x, row.y, row.w, row.h);
                g->fill(cr);
            }

            if (i > 0) {
                tr_panel_draw_hline(g, cr, row.x + 60.0,
                                    row.x + row.w - ((double)TR_CARD_PAD - 1.0),
                                    row.y + 0.5, pal->divider);
            }

            /* 34x34 device icon tile */
            double tile_x = row.x + ((double)TR_CARD_PAD - 1.0);
            double tile_y = row.y + (row.h - 34.0) * 0.5;
            tr_panel_fill_stroke_rounded_rect(g, cr, tile_x, tile_y, 34.0, 34.0, 9.0,
                                              peer->online ? pal->accent_bg : tr_panel_rgba_with_alpha(pal->fg, 0.05),
                                              tr_panel_rgba_make(0, 0, 0, 0), 0.0);
            tr_panel_draw_icon_device(g, cr, tile_x + 17.0, tile_y + 17.0, peer->is_desktop,
                                      peer->online ? pal->accent_icon : pal->fg_muted);

            bool has_action = peer->online || peer->can_wake;
            tr_rect_t btn = tr_panel_peer_action_btn_rect(&row);
            bool btn_hot = (has_action && hovered.kind == TR_HIT_PEER_ACTION && hovered.peer_index == (int)i);
            bool btn_prs = (has_action && pressed.kind == TR_HIT_PEER_ACTION && pressed.peer_index == (int)i);

            double text_x = row.x + 60.0;
            double text_w = has_action
                ? (btn.x - text_x - 12.0)
                : ((row.x + row.w - ((double)TR_CARD_PAD - 1.0)) - text_x);
            tr_panel_draw_text_box(g, cr, peer->hostname, text_x, row.y + 9.0, text_w, 21.0,
                                   &k_f_peer, peer->online ? pal->fg : pal->fg_secondary);

            bool peer_copied = (now_ms < peer->copied_until_ms);
            bool has_wake_fb = (!peer->online && peer->wake_feedback[0] && now_ms < peer->wake_feedback_until_ms);

            if (peer_copied) {
                tr_panel_draw_dot_label(g, cr, text_x, row.y + 29.0, text_w,
                                        pal->emerald, pal->emerald_fg,
                                        tr_i18n_tr(lang, TR_I18N_KEY_BTN_COPIED), &k_f_sub);
            } else if (has_wake_fb) {
                tr_rgba_t fb_col = peer->wake_feedback_is_err ? pal->warning : pal->emerald_fg;
                tr_panel_draw_dot_label(g, cr, text_x, row.y + 29.0, text_w,
                                        fb_col, fb_col, peer->wake_feedback, &k_f_sub);
            } else if (peer->incoming) {
                tr_panel_draw_dot_label(g, cr, text_x, row.y + 29.0, text_w,
                                        pal->accent, pal->accent_icon,
                                        tr_i18n_tr(lang, TR_I18N_KEY_PEER_CONTROLLING), &k_f_sub);
            } else if (peer->online) {
                int bars = 3;
                if (peer->latency_ms >= 0) {
                    bars = (peer->latency_ms < 60) ? 3 : (peer->latency_ms < 150 ? 2 : 1);
                } else if (peer->is_relayed) {
                    bars = 2;
                }
                tr_rgba_t bar_col = peer->is_relayed ? pal->warning : pal->emerald;
                tr_panel_draw_signal_bars(g, cr, text_x, row.y + 42.5, bars,
                                          bar_col, tr_panel_rgba_with_alpha(pal->fg, 0.18));

                char ms[16];
                snprintf(ms, sizeof(ms), "%d", peer->latency_ms);
                char sub[96];
                if (peer->latency_ms >= 0 && peer->is_relayed && peer->relay[0]) {
                    tr_i18n_trf(sub, sizeof(sub), lang, TR_I18N_KEY_PEER_MS_DERP_FMT, "{n}", ms);
                    tr_i18n_format(sub, sizeof(sub), sub, "{relay}", peer->relay);
                } else if (peer->latency_ms >= 0) {
                    tr_i18n_trf(sub, sizeof(sub), lang, TR_I18N_KEY_PEER_MS_FMT, "{n}", ms);
                } else if (peer->is_relayed && peer->relay[0]) {
                    tr_i18n_trf(sub, sizeof(sub), lang, TR_I18N_KEY_PEER_DERP_FMT, "{relay}", peer->relay);
                } else {
                    snprintf(sub, sizeof(sub), "%s", tr_i18n_tr(lang, TR_I18N_KEY_PEER_ONLINE));
                }
                double sub_x = text_x + 15.0;
                double sub_avail = text_w - 15.0;
                if (peer->is_relayed) {
                    double stw = 0.0, sth = 0.0;
                    double max_sw = sub_avail - 16.0;
                    if (max_sw < 30.0) max_sw = 30.0;
                    tr_panel_measure_text(g, cr, sub, &k_f_sub, max_sw, &stw, &sth);
                    tr_panel_draw_text_box(g, cr, sub, sub_x, row.y + 29.0, max_sw, 18.0, &k_f_sub, pal->warning);
                    tr_panel_draw_icon_question_circle(g, cr, sub_x + stw + 9.0, row.y + 38.0, pal->warning);
                } else {
                    tr_panel_draw_text_box(g, cr, sub, sub_x, row.y + 29.0, sub_avail, 18.0,
                                           &k_f_sub, pal->fg_secondary);
                }
            } else {
                char off_sub[96];
                if (peer->last_seen_epoch > 0) {
                    int64_t now_sec = (int64_t)time(NULL);
                    int64_t elapsed = now_sec > peer->last_seen_epoch ? (now_sec - peer->last_seen_epoch) : 0;
                    char rel[48];
                    tr_i18n_key_t rel_key = TR_I18N_KEY_TIME_JUST_NOW;
                    char nbuf[24] = "";
                    const char *tok = NULL;
                    if (elapsed < 60) {
                        rel_key = TR_I18N_KEY_TIME_JUST_NOW;
                    } else if (elapsed < 3600) {
                        rel_key = TR_I18N_KEY_TIME_MIN_AGO_FMT;
                        snprintf(nbuf, sizeof(nbuf), "%lld", (long long)(elapsed / 60));
                        tok = "{n}";
                    } else if (elapsed < 86400) {
                        rel_key = TR_I18N_KEY_TIME_HOUR_AGO_FMT;
                        snprintf(nbuf, sizeof(nbuf), "%lld", (long long)(elapsed / 3600));
                        tok = "{n}";
                    } else {
                        rel_key = TR_I18N_KEY_TIME_DAY_AGO_FMT;
                        snprintf(nbuf, sizeof(nbuf), "%lld", (long long)(elapsed / 86400));
                        tok = "{n}";
                    }
                    tr_i18n_trf(rel, sizeof(rel), lang, rel_key, tok, nbuf);
                    tr_i18n_trf(off_sub, sizeof(off_sub), lang, TR_I18N_KEY_PEER_OFFLINE_AT_FMT, "{time}", rel);
                } else {
                    snprintf(off_sub, sizeof(off_sub), "%s", tr_i18n_tr(lang, TR_I18N_KEY_PEER_OFFLINE));
                }
                tr_panel_draw_dot_label(g, cr, text_x, row.y + 29.0, text_w,
                                        pal->fg_muted, pal->fg_muted, off_sub, &k_f_sub);
            }

            if (peer->online) {
                bool connecting = (now_ms < peer->connecting_until_ms);
                const char *plabel = connecting ? tr_i18n_tr(lang, TR_I18N_KEY_BTN_CONNECTING)
                                                 : tr_i18n_tr(lang, peer->viewing ? TR_I18N_KEY_BTN_SHOW
                                                                                  : TR_I18N_KEY_BTN_CONNECT);
                tr_panel_draw_secondary_btn(g, cr, btn, plabel, connecting, btn_hot, btn_prs, &k_f_pbtn, pal);
            } else if (peer->can_wake) {
                bool waking = (now_ms < peer->waking_until_ms);
                tr_panel_draw_secondary_btn(g, cr, btn,
                                            tr_i18n_tr(lang, waking ? TR_I18N_KEY_BTN_WAKING : TR_I18N_KEY_BTN_WAKE),
                                            waking, btn_hot, btn_prs, &k_f_pbtn, pal);
            }
        }

        /* Subtle overlay scroll indicator if list overflows */
        double max_sc = tr_panel_max_peers_scroll(l, st->peer_count);
        if (max_sc > 0.5) {
            double total_h = (double)st->peer_count * (double)TR_PEER_ROW_H;
            double thumb_h = (l->peers_card.h / total_h) * (l->peers_card.h - 12.0);
            if (thumb_h < 24.0) thumb_h = 24.0;
            double frac = scroll_y / max_sc;
            double thumb_y = l->peers_card.y + 6.0 + frac * (l->peers_card.h - 12.0 - thumb_h);
            tr_panel_path_rounded_rect(g, cr, l->peers_card.x + l->peers_card.w - 5.5, thumb_y, 3.5, thumb_h, 1.75);
            tr_panel_set_color(g, cr, tr_panel_rgba_with_alpha(pal->fg, 0.24));
            g->fill(cr);
        }
    }
    g->restore(cr);
}

void tr_panel_render(const tr_gfx_t *g, cairo_t *cr, int scale,
                     tr_layout_t *l, const tr_palette_t *pal,
                     const tr_panel_state_t *st, double scroll_y,
                     tr_hit_t hovered, tr_hit_t pressed, int64_t now_ms) {
    g->save(cr);
    g->scale(cr, (double)scale, (double)scale);

    const char *lang = st->lang;

    /* 1. Window background */
    tr_panel_set_color(g, cr, pal->bg);
    g->rectangle(cr, 0, 0, (double)l->width, (double)l->height);
    g->fill(cr);

    /* 2. Header bar: Left status pill | Center [Tailscale | LAN / VPN] tabs | Right settings + close */
    bool ts_active = (st->url[0] != '\0' && st->network_error[0] == '\0');
    bool dn_active = st->direct_enabled;
    bool online = ts_active || dn_active;
    bool has_display = (st->host_running || st->display_count > 0);
    bool is_ready = online && has_display;

    char status_txt[48];
    if (!online) {
        snprintf(status_txt, sizeof(status_txt), "%s", tr_i18n_tr(lang, TR_I18N_KEY_STATUS_OFFLINE));
    } else if (!has_display) {
        snprintf(status_txt, sizeof(status_txt), "%s", tr_i18n_tr(lang, TR_I18N_KEY_STATUS_NO_DISPLAY));
    } else if (st->active_sessions > 0) {
        char n[12];
        snprintf(n, sizeof(n), "%d", st->active_sessions);
        tr_i18n_trf(status_txt, sizeof(status_txt), lang, TR_I18N_KEY_STATUS_CONNECTED_FMT, "{n}", n);
    } else {
        snprintf(status_txt, sizeof(status_txt), "%s", tr_i18n_tr(lang, TR_I18N_KEY_STATUS_READY));
    }

    double st_tw = 0.0, st_th = 0.0;
    tr_panel_measure_text(g, cr, status_txt, &k_f_pill, 110.0, &st_tw, &st_th);
    double max_pill_w = l->seg_track.x - (double)TR_OUTER_MARGIN - 10.0;
    double pill_w = st_tw + 28.0;
    if (pill_w < 68.0) pill_w = 68.0;
    if (pill_w > max_pill_w) pill_w = max_pill_w;
    double pill_h = 24.0;
    double pill_x = (double)TR_OUTER_MARGIN;
    double pill_y = 11.0;

    tr_rgba_t pill_bg = is_ready ? pal->emerald_bg : pal->warning_bg;
    tr_rgba_t pill_bd = is_ready ? pal->emerald_border : pal->warning_border;
    tr_rgba_t pill_fg = is_ready ? pal->emerald_fg : pal->warning;
    tr_rgba_t dot_col = is_ready ? pal->emerald : pal->warning;

    tr_panel_fill_stroke_rounded_rect(g, cr, pill_x, pill_y, pill_w, pill_h, pill_h * 0.5,
                                      pill_bg, pill_bd, 1.0);
    tr_panel_draw_circle_dot(g, cr, pill_x + 11.5, pill_y + pill_h * 0.5, 3.2, dot_col);
    tr_panel_draw_text_box(g, cr, status_txt, pill_x + 19.0, pill_y, pill_w - 24.0, pill_h,
                           &k_f_pill, pill_fg);

    /* Centered Segmented Tab Control: Tailscale | LAN / VPN */
    tr_panel_fill_stroke_rounded_rect(g, cr, l->seg_track.x, l->seg_track.y,
                                      l->seg_track.w, l->seg_track.h, 8.0,
                                      pal->seg_track, pal->border, 1.0);
    for (int t = 0; t < 2; ++t) {
        bool is_ts = (t == 0);
        bool selected = (is_ts ? (st->share_tab == TR_TAB_TAILSCALE)
                               : (st->share_tab == TR_TAB_DIRECT));
        bool active = is_ts ? ts_active : dn_active;
        tr_rect_t tr = is_ts ? l->tab_tailscale : l->tab_direct;
        tr_hit_kind_t hk = is_ts ? TR_HIT_TAB_TAILSCALE : TR_HIT_TAB_DIRECT;
        bool hot = (hovered.kind == hk);

        if (selected) {
            tr_panel_fill_stroke_rounded_rect(g, cr, tr.x, tr.y, tr.w, tr.h, 6.0,
                                              pal->seg_active, pal->border, 1.0);
        } else if (hot) {
            tr_panel_fill_stroke_rounded_rect(g, cr, tr.x, tr.y, tr.w, tr.h, 6.0,
                                              tr_panel_rgba_with_alpha(pal->fg, 0.05), tr_panel_rgba_make(0, 0, 0, 0), 0.0);
        }

        const char *tlabel = is_ts ? tr_i18n_tr(lang, TR_I18N_KEY_TAB_TAILSCALE)
                                   : tr_i18n_tr(lang, TR_I18N_KEY_TAB_LAN_VPN);
        const tr_text_style_t *tf = selected ? &k_f_tab_sel : &k_f_tab;
        double ltw = 0.0, lth = 0.0;
        tr_panel_measure_text(g, cr, tlabel, tf, tr.w - 16.0, &ltw, &lth);
        double dot_d = 6.0;
        double gap = 5.0;
        double content_w = dot_d + gap + ltw;
        double sx = tr.x + (tr.w - content_w) * 0.5;
        if (sx < tr.x + 5.0) sx = tr.x + 5.0;

        tr_panel_draw_circle_dot(g, cr, sx + dot_d * 0.5, tr.y + tr.h * 0.5, dot_d * 0.5,
                                 active ? pal->emerald : tr_panel_rgba_with_alpha(pal->fg, 0.28));

        tr_panel_draw_text_box(g, cr, tlabel, sx + dot_d + gap, tr.y, tr.w - (sx - tr.x) - dot_d - gap, tr.h,
                               tf, selected ? pal->fg : pal->fg_secondary);
    }

    /* Header right: Settings (sliders) + Close buttons */
    {
        bool set_hot = (hovered.kind == TR_HIT_SETTINGS_BTN);
        bool set_prs = (pressed.kind == TR_HIT_SETTINGS_BTN);
        if (set_hot || set_prs || st->settings_open) {
            tr_panel_fill_stroke_rounded_rect(g, cr, l->settings_btn.x, l->settings_btn.y,
                                              l->settings_btn.w, l->settings_btn.h, 13.0,
                                              set_prs ? pal->press : (set_hot ? pal->hover : pal->accent_bg),
                                              tr_panel_rgba_make(0, 0, 0, 0), 0.0);
        }
        tr_panel_draw_icon_sliders(g, cr, l->settings_btn.x + l->settings_btn.w * 0.5,
                                   l->settings_btn.y + l->settings_btn.h * 0.5,
                                   (set_hot || set_prs || st->settings_open) ? pal->fg : pal->fg_muted);

        bool close_hot = (hovered.kind == TR_HIT_CLOSE_BTN);
        bool close_prs = (pressed.kind == TR_HIT_CLOSE_BTN);
        if (close_hot || close_prs) {
            tr_panel_fill_stroke_rounded_rect(g, cr, l->close_btn.x, l->close_btn.y,
                                              l->close_btn.w, l->close_btn.h, 13.0,
                                              close_prs ? pal->press : pal->hover,
                                              tr_panel_rgba_make(0, 0, 0, 0), 0.0);
        }
        tr_panel_draw_icon_close(g, cr, l->close_btn.x + l->close_btn.w * 0.5,
                                 l->close_btn.y + l->close_btn.h * 0.5,
                                 (close_hot || close_prs) ? pal->fg : pal->fg_muted);
    }

    /* 3-6. Content: settings disclosure or the share + devices views */
    if (st->settings_open) {
        render_settings(g, cr, l, pal, st, hovered, pressed);
    } else {
        render_share_and_devices(g, cr, l, pal, st, hovered, pressed, scroll_y, now_ms);
    }

    /* 6b. Floating approval banner: a remote control request needs a local decision now. */
    if (st->pending_approval_count > 0 && l->sec_banner.w > 0.0) {
        const tr_panel_pending_approval_t *pa = &st->pending_approvals[0];
        tr_rect_t b = l->sec_banner;
        tr_panel_fill_stroke_rounded_rect(g, cr, b.x, b.y, b.w, b.h, (double)TR_CARD_RADIUS,
                                          pal->warning_bg, pal->warning_border, 1.0);
        char title[96];
        tr_i18n_trf(title, sizeof(title), lang, TR_I18N_KEY_SEC_REQUEST_FMT, "{ip}", pa->client_ip);
        double text_w = l->sec_approve_btn.x - (b.x + 14.0) - 10.0;
        if (text_w < 80.0) text_w = 80.0;
        tr_panel_draw_text_box(g, cr, title, b.x + 14.0, b.y + 11.0, text_w, 21.0, &k_f_row, pal->fg);

        int64_t since = now_ms - st->pending_approval_at_ms;
        int64_t remaining_ms = pa->remaining_ms - (since > 0 ? since : 0);
        if (remaining_ms < 0) remaining_ms = 0;
        char secs[16];
        char hint[96];
        snprintf(secs, sizeof(secs), "%lld", (long long)((remaining_ms + 999) / 1000));
        tr_i18n_trf(hint, sizeof(hint), lang, TR_I18N_KEY_SEC_REQUEST_HINT, "{sec}", secs);
        tr_panel_draw_text_box(g, cr, hint, b.x + 14.0, b.y + 33.0, text_w, 18.0, &k_f_hint, pal->warning);

        bool ap_hot = (hovered.kind == TR_HIT_SEC_APPROVE);
        bool ap_prs = (pressed.kind == TR_HIT_SEC_APPROVE);
        tr_rgba_t ap_bg = ap_prs ? pal->accent_press : ap_hot ? pal->accent_hover : pal->accent;
        tr_panel_fill_stroke_rounded_rect(g, cr, l->sec_approve_btn.x, l->sec_approve_btn.y,
                                          l->sec_approve_btn.w, l->sec_approve_btn.h, 8.0,
                                          ap_bg, tr_panel_rgba_make(0, 0, 0, 0), 0.0);
        tr_panel_draw_text_box(g, cr, tr_i18n_tr(lang, TR_I18N_KEY_SEC_APPROVE),
                               l->sec_approve_btn.x, l->sec_approve_btn.y,
                               l->sec_approve_btn.w, l->sec_approve_btn.h, &k_f_sbtn, pal->accent_fg);
        tr_panel_draw_secondary_btn(g, cr, l->sec_deny_btn, tr_i18n_tr(lang, TR_I18N_KEY_SEC_DENY), false,
                                    hovered.kind == TR_HIT_SEC_DENY, pressed.kind == TR_HIT_SEC_DENY,
                                    &k_f_sbtn, pal);
    }

    /* 7. Refined Subtle Footer Bar: Left muted version | Right Launch at Login */
    tr_panel_draw_hline(g, cr, (double)TR_OUTER_MARGIN, (double)l->width - (double)TR_OUTER_MARGIN,
                        l->footer.y + 0.5, tr_panel_rgba_with_alpha(pal->fg, pal->is_light ? 0.08 : 0.06));

    {
        bool login_hot = (hovered.kind == TR_HIT_LAUNCH_LOGIN);
        double login_tw = 0.0, login_th = 0.0;
        const char *login_label = tr_i18n_tr(lang, TR_I18N_KEY_LAUNCH_AT_LOGIN);
        tr_panel_measure_text(g, cr, login_label, &k_f_footer, 200.0, &login_tw, &login_th);
        double right_edge = (double)l->width - (double)TR_OUTER_MARGIN;
        double label_x = right_edge - login_tw;
        l->launch_login_box.x = floor(label_x - 8.0 - l->launch_login_box.w);
        l->launch_login_hit.x = l->launch_login_box.x;
        l->launch_login_hit.w = right_edge - l->launch_login_hit.x;
        tr_panel_draw_checkbox(g, cr, l->launch_login_box, st->launch_at_login, login_hot, pal);
        tr_panel_draw_text_box(g, cr, login_label,
                               label_x, l->footer.y,
                               login_tw + 2.0, l->footer.h,
                               &k_f_footer, login_hot ? pal->fg : pal->fg_secondary);

        if (st->update_available && st->update_latest[0]) {
            bool upd_hot = (hovered.kind == TR_HIT_FOOTER_UPDATE);
            bool upd_prs = (pressed.kind == TR_HIT_FOOTER_UPDATE);
            char ulabel[80];
            tr_i18n_trf(ulabel, sizeof(ulabel), lang, TR_I18N_KEY_UPDATE_FMT, "{version}", st->update_latest);
            double utw = 0.0, uth = 0.0;
            double max_uw = l->launch_login_box.x - (double)TR_OUTER_MARGIN - 12.0;
            if (max_uw < 80.0) max_uw = 80.0;
            tr_panel_measure_text(g, cr, ulabel, &k_f_pill, max_uw - 28.0, &utw, &uth);
            double up_w = utw + 28.0;
            if (up_w > max_uw) up_w = max_uw;
            double up_h = 24.0;
            double up_x = (double)TR_OUTER_MARGIN;
            double up_y = l->footer.y + ((double)TR_FOOTER_H - up_h) * 0.5;
            l->footer_version = (tr_rect_t){ up_x, up_y, up_w, up_h };

            double bg_a = upd_prs ? (pal->is_light ? 0.22 : 0.28)
                        : upd_hot ? (pal->is_light ? 0.17 : 0.22)
                                  : (pal->is_light ? 0.11 : 0.15);
            double bd_a = upd_hot || upd_prs ? 0.48 : 0.30;
            tr_panel_fill_stroke_rounded_rect(g, cr, up_x, up_y, up_w, up_h, up_h * 0.5,
                                              tr_panel_rgba_with_alpha(pal->accent, bg_a),
                                              tr_panel_rgba_with_alpha(pal->accent, bd_a), 1.0);
            tr_panel_draw_circle_dot(g, cr, up_x + 11.5, up_y + up_h * 0.5, 3.0, pal->accent_icon);
            tr_panel_draw_text_box(g, cr, ulabel, up_x + 19.0, up_y, up_w - 24.0, up_h,
                                   &k_f_pill, pal->fg);
        } else {
            bool ver_hot = (hovered.kind == TR_HIT_FOOTER_VERSION);
            bool ver_prs = (pressed.kind == TR_HIT_FOOTER_VERSION);
            if (ver_hot || ver_prs) {
                tr_panel_fill_stroke_rounded_rect(g, cr, l->footer_version.x, l->footer_version.y,
                                                  l->footer_version.w, l->footer_version.h, 6.0,
                                                  ver_prs ? pal->press : pal->hover,
                                                  tr_panel_rgba_make(0, 0, 0, 0), 0.0);
            }
            char ver_str[72];
            snprintf(ver_str, sizeof(ver_str), "v%s", st->version[0] ? st->version : TAILREMOTE_VERSION);
            tr_panel_draw_text_box(g, cr, ver_str, (double)TR_OUTER_MARGIN, l->footer_version.y,
                                   l->footer_version.w, l->footer_version.h,
                                   &k_f_ver, ver_hot ? pal->fg_secondary : pal->fg_muted);
        }
    }

    /* 8. Subtle toast overlay if active */
    if (st->toast_text[0] && now_ms < st->toast_until_ms) {
        double tw = 0.0, th = 0.0;
        tr_panel_measure_text(g, cr, st->toast_text, &k_f_pill, 280.0, &tw, &th);
        double box_w = tw + 24.0;
        double box_h = 28.0;
        double box_x = ((double)l->width - box_w) * 0.5;
        double box_y = l->footer.y - box_h - 10.0;
        tr_panel_fill_stroke_rounded_rect(g, cr, box_x, box_y, box_w, box_h, 14.0,
                                          pal->fg, tr_panel_rgba_make(0, 0, 0, 0), 0.0);
        tr_text_style_t f_toast = k_f_pill;
        f_toast.align = TR_PANGO_ALIGN_CENTER;
        tr_panel_draw_text_box(g, cr, st->toast_text, box_x, box_y, box_w, box_h, &f_toast, pal->bg);
    }

    /* Crisp 1px outer frame hairline */
    tr_panel_set_color(g, cr, tr_panel_rgba_with_alpha(pal->fg, pal->is_light ? 0.14 : 0.12));
    g->set_line_width(cr, 1.0);
    g->rectangle(cr, 0.5, 0.5, (double)l->width - 1.0, (double)l->height - 1.0);
    g->stroke(cr);

    g->restore(cr);
}
