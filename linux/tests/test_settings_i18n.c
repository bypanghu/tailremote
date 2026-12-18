/*
 * Unit tests for the native Hub settings/i18n layer:
 *   - tr_i18n: table integrity, locale detection, normalization, formatting, fallback
 *   - tr_settings_valid_fixed_key: Direct Network fixed key spec (new + legacy read)
 *   - tr_panel_update_direct_url_and_qr: share links never embed a fixed key
 *   - panel fixed-key switch draft/JSON payload helpers and US keycode mapping
 *
 * Links only portable sources so it also runs on non-Linux development hosts; the two
 * platform probes the panel state normally calls are stubbed below.
 */
#include "panel/tr_panel_keymap.h"
#include "panel/tr_panel_state.h"
#include "tr_i18n.h"
#include "tr_capture.h"
#include "tr_tailscale.h"
#include "tr_settings.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define CHECK(cond)                                                               \
    do {                                                                          \
        if (!(cond)) {                                                            \
            fprintf(stderr, "FAIL: %s:%d: %s\n", __FILE__, __LINE__, #cond);      \
            exit(1);                                                              \
        }                                                                         \
    } while (0)

/* --- stubs for platform probes used by tr_panel_state.c --------------------- */
size_t tr_tailscale_local_ipv4s(char out[][64], size_t max_out) {
    (void)out; (void)max_out;
    return 0;
}

int tr_capture_list_displays(tr_display_t *out, int max_out) {
    (void)out; (void)max_out;
    return 0;
}

int tr_tailscale_query(tr_ts_status_t *out, uint16_t https_port) {
    (void)https_port;
    memset(out, 0, sizeof(*out));
    return -1;
}

static void test_i18n_tables(void) {
    CHECK(tr_i18n_validate_tables() == 0);
    for (int i = 0; i < TR_I18N_LANG_COUNT; ++i) {
        const char *code = tr_i18n_language_code(i);
        CHECK(code && code[0]);
        CHECK(tr_i18n_is_supported_language(code));
        CHECK(tr_i18n_language_label(code) != NULL);
        /* Every key resolves to a non-empty string in every language */
        for (int k = 0; k < (int)TR_I18N_KEY_COUNT; ++k) {
            const char *s = tr_i18n_tr(code, (tr_i18n_key_t)k);
            CHECK(s && s[0]);
        }
    }
    /* Language codes are the nine project locales, in table order */
    CHECK(strcmp(tr_i18n_language_code(0), "en") == 0);
    CHECK(strcmp(tr_i18n_language_code(1), "zh-Hans") == 0);
    CHECK(strcmp(tr_i18n_language_code(8), "pt") == 0);
    CHECK(tr_i18n_language_code(9) == NULL);
    CHECK(tr_i18n_language_code(-1) == NULL);
    /* Out-of-range keys and unknown languages degrade gracefully */
    CHECK(strcmp(tr_i18n_tr("xx", TR_I18N_KEY_STATUS_READY), "Ready") == 0);
    CHECK(strcmp(tr_i18n_tr(NULL, TR_I18N_KEY_BTN_CONNECT), "Connect") == 0);
    CHECK(tr_i18n_tr("en", (tr_i18n_key_t)9999)[0] == '\0');
    /* Brand strings are intentionally identical across languages */
    CHECK(strcmp(tr_i18n_tr("ja", TR_I18N_KEY_TAB_TAILSCALE), "Tailscale") == 0);
    CHECK(strcmp(tr_i18n_tr("ko", TR_I18N_KEY_TAB_LAN_VPN), "LAN / VPN") == 0);
    /* Fixed-key switch copy and updated 6..32 key guidance are translated. */
    CHECK(strcmp(tr_i18n_tr("en", TR_I18N_KEY_ACCESS_KEY_RANDOM), "Random") == 0);
    CHECK(strcmp(tr_i18n_tr("en", TR_I18N_KEY_ACCESS_KEY_FIXED), "Fixed") == 0);
    CHECK(strstr(tr_i18n_tr("en", TR_I18N_KEY_ACCESS_KEY_INPUT_HINT), "6") != NULL);
    CHECK(strstr(tr_i18n_tr("en", TR_I18N_KEY_ACCESS_KEY_INVALID), "6") != NULL);
    for (int i = 0; i < TR_I18N_LANG_COUNT; ++i) {
        const char *code = tr_i18n_language_code(i);
        CHECK(tr_i18n_tr(code, TR_I18N_KEY_ACCESS_KEY_RANDOM)[0] != '\0');
        CHECK(tr_i18n_tr(code, TR_I18N_KEY_ACCESS_KEY_FIXED)[0] != '\0');
        if (i > 0) {
            CHECK(strcmp(tr_i18n_tr(code, TR_I18N_KEY_ACCESS_KEY_RANDOM), "Random") != 0);
            CHECK(strcmp(tr_i18n_tr(code, TR_I18N_KEY_ACCESS_KEY_FIXED), "Fixed") != 0);
            CHECK(strcmp(tr_i18n_tr(code, TR_I18N_KEY_ACCESS_KEY_INPUT_HINT),
                         tr_i18n_tr("en", TR_I18N_KEY_ACCESS_KEY_INPUT_HINT)) != 0);
        }
    }
}

static void test_locale_matching(void) {
    CHECK(strcmp(tr_i18n_match_locale("en_US.UTF-8"), "en") == 0);
    CHECK(strcmp(tr_i18n_match_locale("zh_CN.UTF-8"), "zh-Hans") == 0);
    CHECK(strcmp(tr_i18n_match_locale("zh_CN@pinyin"), "zh-Hans") == 0);
    CHECK(strcmp(tr_i18n_match_locale("zh_TW"), "zh-Hant") == 0);
    CHECK(strcmp(tr_i18n_match_locale("zh-HK"), "zh-Hant") == 0);
    CHECK(strcmp(tr_i18n_match_locale("zh_Hant"), "zh-Hant") == 0);
    CHECK(strcmp(tr_i18n_match_locale("ja_JP.UTF-8"), "ja") == 0);
    CHECK(strcmp(tr_i18n_match_locale("ko_KR"), "ko") == 0);
    CHECK(strcmp(tr_i18n_match_locale("de_DE@euro"), "de") == 0);
    CHECK(strcmp(tr_i18n_match_locale("pt_BR"), "pt") == 0);
    CHECK(strcmp(tr_i18n_match_locale("FR"), "fr") == 0);
    /* Unsupported, empty and prefix-only near-misses do not match */
    CHECK(tr_i18n_match_locale("kl") == NULL);
    CHECK(tr_i18n_match_locale("jax") == NULL);   /* "ja" must be followed by a separator */
    CHECK(tr_i18n_match_locale("") == NULL);
    CHECK(tr_i18n_match_locale(NULL) == NULL);
    CHECK(tr_i18n_match_locale("C") == NULL);
    CHECK(tr_i18n_match_locale("POSIX") == NULL);
}

static void test_preferences(void) {
    char out[TR_I18N_LANG_MAX];

    CHECK(tr_i18n_normalize_preference("system", out, sizeof(out)));
    CHECK(strcmp(out, "system") == 0);
    CHECK(tr_i18n_normalize_preference(NULL, out, sizeof(out)));
    CHECK(strcmp(out, "system") == 0);
    CHECK(tr_i18n_normalize_preference("", out, sizeof(out)));
    CHECK(strcmp(out, "system") == 0);
    CHECK(tr_i18n_normalize_preference("klingon", out, sizeof(out)));
    CHECK(strcmp(out, "system") == 0);
    CHECK(tr_i18n_normalize_preference("de", out, sizeof(out)));
    CHECK(strcmp(out, "de") == 0);
    /* Raw locale tags are folded onto the supported code */
    CHECK(tr_i18n_normalize_preference("zh_TW.UTF-8", out, sizeof(out)));
    CHECK(strcmp(out, "zh-Hant") == 0);
    CHECK(tr_i18n_normalize_preference("PT-br", out, sizeof(out)));
    CHECK(strcmp(out, "pt") == 0);
    /* Too small an output buffer is reported, never truncated silently */
    CHECK(!tr_i18n_normalize_preference("zh-Hans", out, 4));

    /* Resolve: concrete preferences pass through, "system" detects, junk falls back to en */
    CHECK(strcmp((tr_i18n_resolve_language("ko", out, sizeof(out)), out), "ko") == 0);
    CHECK(strcmp((tr_i18n_resolve_language("xx", out, sizeof(out)), out), "en") == 0);
}

static void test_system_detection_env(void) {
    char out[TR_I18N_LANG_MAX];
    struct { const char *vars[4]; const char *expect; } cases[] = {
        { { "zh_TW.UTF-8", NULL, NULL, NULL }, "zh-Hant" },
        { { NULL, "ja_JP.UTF-8", NULL, NULL }, "ja" },
        { { NULL, NULL, "pt_BR.UTF-8", NULL }, "pt" },
        { { NULL, NULL, NULL, "fr_FR.UTF-8" }, "fr" },
        { { "de_DE:en_US", NULL, NULL, NULL }, "de" },     /* LANGUAGE priority list */
        { { "kl_KL:es_ES", NULL, NULL, NULL }, "es" },     /* skip unsupported entries */
        { { NULL, NULL, NULL, "C" }, "en" },
        { { NULL, NULL, NULL, NULL }, "en" },
        /* Precedence: LANGUAGE > LC_ALL > LC_MESSAGES > LANG */
        { { "ko_KR", "de_DE", "fr_FR", "ja_JP" }, "ko" },
        { { NULL, "de_DE", "fr_FR", "ja_JP" }, "de" },
        { { NULL, NULL, "fr_FR", "ja_JP" }, "fr" },
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        unsetenv("LANGUAGE"); unsetenv("LC_ALL"); unsetenv("LC_MESSAGES"); unsetenv("LANG");
        if (cases[i].vars[0]) setenv("LANGUAGE", cases[i].vars[0], 1);
        if (cases[i].vars[1]) setenv("LC_ALL", cases[i].vars[1], 1);
        if (cases[i].vars[2]) setenv("LC_MESSAGES", cases[i].vars[2], 1);
        if (cases[i].vars[3]) setenv("LANG", cases[i].vars[3], 1);
        tr_i18n_detect_system_language(out, sizeof(out));
        if (strcmp(out, cases[i].expect) != 0) {
            fprintf(stderr, "case %zu: expected %s got %s\n", i, cases[i].expect, out);
            CHECK(false);
        }
        /* "system" preference must agree with direct detection */
        char resolved[TR_I18N_LANG_MAX];
        tr_i18n_resolve_language("system", resolved, sizeof(resolved));
        CHECK(strcmp(resolved, out) == 0);
    }
    unsetenv("LANGUAGE"); unsetenv("LC_ALL"); unsetenv("LC_MESSAGES"); unsetenv("LANG");
}

static void test_format(void) {
    char buf[64];
    CHECK(tr_i18n_trf(buf, sizeof(buf), "de", TR_I18N_KEY_STATUS_CONNECTED_FMT, "{n}", "3"));
    CHECK(strcmp(buf, "3 verbunden") == 0);
    CHECK(tr_i18n_trf(buf, sizeof(buf), "zh-Hans", TR_I18N_KEY_TIME_MIN_AGO_FMT, "{n}", "5"));
    CHECK(strcmp(buf, "5 \xe5\x88\x86\xe9\x92\x9f\xe5\x89\x8d") == 0);

    CHECK(tr_i18n_format(buf, sizeof(buf), "{a}-{a}-{b}", "{a}", "x"));
    CHECK(strcmp(buf, "x-x-{b}") == 0);
    CHECK(tr_i18n_format(buf, sizeof(buf), "plain", "{a}", "x"));
    CHECK(strcmp(buf, "plain") == 0);
    CHECK(tr_i18n_format(buf, sizeof(buf), "{a}", "{a}", NULL));
    CHECK(strcmp(buf, "{a}") == 0);
    /* Truncation is reported, and the result stays NUL-terminated */
    char small[6];
    CHECK(!tr_i18n_format(small, sizeof(small), "abcdefgh", "{x}", "y"));
    CHECK(strlen(small) < sizeof(small));
    CHECK(!tr_i18n_format(small, sizeof(small), "intentionally long template", "{x}", "y"));
}

static void test_fixed_key_validation(void) {
    /* New fixed keys: exactly 6..32 printable ASCII bytes (0x21..0x7e), no spaces. */
    CHECK(!tr_settings_valid_fixed_key(NULL));
    CHECK(!tr_settings_valid_fixed_key(""));
    CHECK(!tr_settings_valid_fixed_key("short"));                  /* 5 */
    CHECK(tr_settings_valid_fixed_key("sixchr"));                  /* 6 */
    CHECK(tr_settings_valid_fixed_key("aBcDeF"));
    CHECK(tr_settings_valid_fixed_key("with_underscore-and-dash"));
    CHECK(tr_settings_valid_fixed_key("MixedCase_Is_Preserved-01"));
    CHECK(tr_settings_valid_fixed_key("K3y\"with\\symbols;=,[]{}|:<>?/"));
    CHECK(tr_settings_valid_fixed_key("punct.uation!!"));
    CHECK(tr_settings_valid_fixed_key("slash/is1bad"));
    CHECK(tr_settings_valid_fixed_key("quote'and\"dquote"));
    CHECK(tr_settings_valid_fixed_key("semi;colon(1)"));
    CHECK(tr_settings_valid_fixed_key("nul\\0literal"));

    char longest[34];
    memset(longest, 'k', 32);
    longest[32] = '\0';
    CHECK(tr_settings_valid_fixed_key(longest));                   /* 32 */
    longest[31] = '\0';                                            /* 31 */
    CHECK(tr_settings_valid_fixed_key(longest));
    char too_long[34];
    memset(too_long, 'k', 33);
    too_long[33] = '\0';
    CHECK(!tr_settings_valid_fixed_key(too_long));                 /* 33 */

    CHECK(!tr_settings_valid_fixed_key("has space in it"));        /* spaces */
    CHECK(!tr_settings_valid_fixed_key("with trailing space "));
    CHECK(!tr_settings_valid_fixed_key("tab\tin1key"));
    CHECK(!tr_settings_valid_fixed_key("nl\nin1keyxx"));
    CHECK(!tr_settings_valid_fixed_key("del\x7f""charxx"));
    CHECK(!tr_settings_valid_fixed_key("unicode\xc3\xa9\xe2\x82\xac" "1"));   /* non-ASCII bytes */
    CHECK(!tr_settings_valid_fixed_key("nul\0hiddenxxx"));

    /* 6-char Crockford-shaped fixed keys are accepted and remain case-sensitive strings. */
    CHECK(tr_settings_valid_fixed_key("ABC234"));
    CHECK(tr_settings_valid_fixed_key("abc234"));
    CHECK(tr_settings_valid_fixed_key("AbC23l"));
    CHECK(strcmp("abc234", "ABC234") != 0);

    /* Legacy 12..64 [A-Za-z0-9_-] keys remain valid when reading stored settings. */
    char legacy_max[65];
    memset(legacy_max, 'L', 64);
    legacy_max[64] = '\0';
    char legacy_too_long[66];
    memset(legacy_too_long, 'L', 65);
    legacy_too_long[65] = '\0';
    CHECK(tr_settings_valid_legacy_fixed_key("12charssssss"));     /* 12 */
    CHECK(tr_settings_valid_legacy_fixed_key("Sample_Key-2026"));
    CHECK(tr_settings_valid_legacy_fixed_key(legacy_max));         /* 64 */
    CHECK(!tr_settings_valid_legacy_fixed_key("11charssss"));      /* 11 */
    CHECK(!tr_settings_valid_legacy_fixed_key(legacy_too_long));   /* 65 */
    CHECK(!tr_settings_valid_legacy_fixed_key("punct.uation!!"));
    CHECK(!tr_settings_valid_legacy_fixed_key("has space in it"));
    CHECK(!tr_settings_valid_fixed_key(legacy_max));               /* old 64-byte key is not a new key */
    CHECK(tr_settings_valid_stored_fixed_key(legacy_max));
    CHECK(tr_settings_valid_stored_fixed_key("K3y\"with\\symbols;=,"));
    CHECK(tr_settings_valid_stored_fixed_key("ABC234"));
    CHECK(!tr_settings_valid_stored_fixed_key("short"));
}

static void test_panel_key_helpers(void) {
    tr_panel_state_t st;
    memset(&st, 0, sizeof(st));
    CHECK(!tr_panel_key_switch_on(&st));

    /* Draft switch on changes only the draft flag; real mode stays Random. */
    st.key_fixed_draft = true;
    snprintf(st.key_buf, sizeof(st.key_buf), "%s", "K3y\"with\\symbols");
    st.key_err = true;
    CHECK(tr_panel_key_switch_on(&st));
    CHECK(!st.direct_fixed_key);
    tr_panel_key_discard_draft(&st);
    CHECK(!tr_panel_key_switch_on(&st));
    CHECK(!st.key_fixed_draft && !st.key_err && st.key_buf[0] == '\0');
    CHECK(!st.direct_fixed_key);

    /* Saved fixed mode keeps the switch on even after the editor input is discarded. */
    st.direct_fixed_key = true;
    CHECK(tr_panel_key_switch_on(&st));
    tr_panel_key_discard_draft(&st);
    CHECK(tr_panel_key_switch_on(&st));
    CHECK(st.key_buf[0] == '\0');

    /* JSON payload builder safely escapes quotes/backslashes and preserves exact bytes. */
    const char *key = "K3y\"with\\symbols;=,";
    size_t len = 0;
    char *json = tr_panel_build_fixed_key_payload(key, &len);
    CHECK(json != NULL);
    CHECK(len > 0 && strlen(json) == len);
    CHECK(strstr(json, "\\\"") != NULL);
    CHECK(strstr(json, "\\\\") != NULL);
    tr_jv_t *root = tr_json_parse(json, len);
    CHECK(root != NULL && tr_jv_is_obj(root));
    const tr_jv_t *v = tr_jv_get(root, "fixedKey");
    CHECK(v != NULL && tr_jv_is_str(v));
    CHECK(strcmp(tr_jv_str(v, ""), key) == 0);
    CHECK(strlen(tr_jv_str(v, "")) == tr_jv_len(v));
    tr_json_free(root);
    free(json);
}

static void test_keymap_symbols(void) {
    /* US layout letters, number-row symbols, punctuation and Shift/Caps semantics. */
    CHECK(tr_panel_keycode_to_key_char(30, false, false) == 'a');
    CHECK(tr_panel_keycode_to_key_char(30, true, false) == 'A');
    CHECK(tr_panel_keycode_to_key_char(30, false, true) == 'A');
    CHECK(tr_panel_keycode_to_key_char(30, true, true) == 'a');
    CHECK(tr_panel_keycode_to_key_char(2, false, false) == '1');
    CHECK(tr_panel_keycode_to_key_char(2, true, false) == '!');
    CHECK(tr_panel_keycode_to_key_char(2, false, true) == '1');
    CHECK(tr_panel_keycode_to_key_char(2, true, true) == '!');
    CHECK(tr_panel_keycode_to_key_char(3, true, false) == '@');
    CHECK(tr_panel_keycode_to_key_char(4, true, false) == '#');
    CHECK(tr_panel_keycode_to_key_char(5, true, false) == '$');
    CHECK(tr_panel_keycode_to_key_char(6, true, false) == '%');
    CHECK(tr_panel_keycode_to_key_char(7, true, false) == '^');
    CHECK(tr_panel_keycode_to_key_char(8, true, false) == '&');
    CHECK(tr_panel_keycode_to_key_char(9, true, false) == '*');
    CHECK(tr_panel_keycode_to_key_char(10, true, false) == '(');
    CHECK(tr_panel_keycode_to_key_char(11, true, false) == ')');
    CHECK(tr_panel_keycode_to_key_char(12, false, false) == '-');
    CHECK(tr_panel_keycode_to_key_char(12, true, false) == '_');
    CHECK(tr_panel_keycode_to_key_char(13, false, false) == '=');
    CHECK(tr_panel_keycode_to_key_char(13, true, false) == '+');
    CHECK(tr_panel_keycode_to_key_char(26, false, false) == '[');
    CHECK(tr_panel_keycode_to_key_char(26, true, false) == '{');
    CHECK(tr_panel_keycode_to_key_char(27, false, false) == ']');
    CHECK(tr_panel_keycode_to_key_char(27, true, false) == '}');
    CHECK(tr_panel_keycode_to_key_char(43, false, false) == '\\');
    CHECK(tr_panel_keycode_to_key_char(43, true, false) == '|');
    CHECK(tr_panel_keycode_to_key_char(39, false, false) == ';');
    CHECK(tr_panel_keycode_to_key_char(39, true, false) == ':');
    CHECK(tr_panel_keycode_to_key_char(40, false, false) == '\'');
    CHECK(tr_panel_keycode_to_key_char(40, true, false) == '"');
    CHECK(tr_panel_keycode_to_key_char(41, false, false) == '`');
    CHECK(tr_panel_keycode_to_key_char(41, true, false) == '~');
    CHECK(tr_panel_keycode_to_key_char(51, false, false) == ',');
    CHECK(tr_panel_keycode_to_key_char(51, true, false) == '<');
    CHECK(tr_panel_keycode_to_key_char(52, false, false) == '.');
    CHECK(tr_panel_keycode_to_key_char(52, true, false) == '>');
    CHECK(tr_panel_keycode_to_key_char(53, false, false) == '/');
    CHECK(tr_panel_keycode_to_key_char(53, true, false) == '?');
    /* Keypad symbols and digits do not depend on Shift/Caps. */
    CHECK(tr_panel_keycode_to_key_char(79, false, false) == '1');
    CHECK(tr_panel_keycode_to_key_char(82, true, true) == '0');
    CHECK(tr_panel_keycode_to_key_char(83, false, false) == '.');
    CHECK(tr_panel_keycode_to_key_char(98, false, false) == '/');
    CHECK(tr_panel_keycode_to_key_char(78, false, false) == '+');
    /* Space is excluded, along with non-character keys. */
    CHECK(tr_panel_keycode_to_key_char(57, false, false) == 0);
    CHECK(tr_panel_keycode_to_key_char(15, false, false) == 0);
    CHECK(tr_panel_keycode_to_key_char(14, false, false) == 0);
    CHECK(tr_panel_keycode_to_key_char(28, false, false) == 0);
}

static void test_direct_share_links(void) {
    tr_panel_state_t st;
    memset(&st, 0, sizeof(st));
    st.direct_enabled = true;
    st.direct_port = 7444;
    snprintf(st.direct_addrs[0], sizeof(st.direct_addrs[0]), "192.168.1.42");
    st.direct_addr_count = 1;

    /* Generated share code: short link keeps the code for easy typing/scanning */
    snprintf(st.direct_token, sizeof(st.direct_token), "ABC234");
    tr_panel_update_direct_url_and_qr(&st);
    CHECK(strcmp(st.direct_url, "http://192.168.1.42:7444/t/ABC234") == 0);
    CHECK(st.direct_qr_valid);
    CHECK(strcmp(st.direct_qr_url, "HTTP://192.168.1.42:7444/T/ABC234") == 0);

    /* Legacy long token: retained for existing links */
    snprintf(st.direct_token, sizeof(st.direct_token), "a8f3c92e1b4d7065");
    tr_panel_update_direct_url_and_qr(&st);
    CHECK(strcmp(st.direct_url, "http://192.168.1.42:7444/?token=a8f3c92e1b4d7065") == 0);
    CHECK(st.direct_qr_valid);
    CHECK(strcmp(st.direct_qr_url, st.direct_url) == 0);

    /* Fixed key: the credential never appears in the link or the QR payload */
    st.direct_fixed_key = true;
    st.direct_token[0] = '\0';
    tr_panel_update_direct_url_and_qr(&st);
    CHECK(strcmp(st.direct_url, "http://192.168.1.42:7444") == 0);
    CHECK(st.direct_qr_valid);
    CHECK(strcmp(st.direct_qr_url, "http://192.168.1.42:7444") == 0);
    CHECK(strstr(st.direct_url, "token") == NULL);
    CHECK(strstr(st.direct_qr_url, "/t/") == NULL);

    /* Even if a stale token were retained, fixed mode must still not embed it */
    snprintf(st.direct_token, sizeof(st.direct_token), "stale1234567");
    tr_panel_update_direct_url_and_qr(&st);
    CHECK(strcmp(st.direct_url, "http://192.168.1.42:7444") == 0);
    /* A 6-char Crockford-shaped fixed key is still never embedded in the link/QR. */
    snprintf(st.direct_token, sizeof(st.direct_token), "aBc234");
    tr_panel_update_direct_url_and_qr(&st);
    CHECK(strcmp(st.direct_url, "http://192.168.1.42:7444") == 0);
    CHECK(strcmp(st.direct_qr_url, "http://192.168.1.42:7444") == 0);

    /* Disabled or address-less: no link at all */
    st.direct_enabled = false;
    tr_panel_update_direct_url_and_qr(&st);
    CHECK(st.direct_url[0] == '\0');
    CHECK(!st.direct_qr_valid);
    st.direct_enabled = true;
    st.direct_addr_count = 0;
    tr_panel_update_direct_url_and_qr(&st);
    CHECK(st.direct_url[0] == '\0');
    CHECK(!st.direct_qr_valid);
}

static void test_panel_language_state(void) {
    tr_panel_state_t st;
    memset(&st, 0, sizeof(st));
    unsetenv("LANGUAGE"); unsetenv("LC_ALL"); unsetenv("LC_MESSAGES");
    setenv("LANG", "de_DE.UTF-8", 1);

    tr_panel_state_set_language(&st, "system");
    CHECK(strcmp(st.lang_pref, "system") == 0);
    CHECK(strcmp(st.lang, "de") == 0);           /* resolved from the desktop */

    tr_panel_state_set_language(&st, "ja");
    CHECK(strcmp(st.lang_pref, "ja") == 0);
    CHECK(strcmp(st.lang, "ja") == 0);

    tr_panel_state_set_language(&st, "zh_TW.UTF-8");
    CHECK(strcmp(st.lang_pref, "zh-Hant") == 0);
    CHECK(strcmp(st.lang, "zh-Hant") == 0);

    tr_panel_state_set_language(&st, NULL);
    CHECK(strcmp(st.lang_pref, "system") == 0);
    CHECK(strcmp(st.lang, "de") == 0);

    /* Without persistence the system language is detected directly */
    tr_panel_state_init_language(&st, false);
    CHECK(strcmp(st.lang, "de") == 0);
    unsetenv("LANG");
}

int main(void) {
    test_i18n_tables();
    test_locale_matching();
    test_preferences();
    test_system_detection_env();
    test_format();
    test_fixed_key_validation();
    test_panel_key_helpers();
    test_keymap_symbols();
    test_direct_share_links();
    test_panel_language_state();
    printf("test_settings_i18n: OK\n");
    return 0;
}
