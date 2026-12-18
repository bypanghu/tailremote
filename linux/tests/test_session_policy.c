#ifndef _GNU_SOURCE
#define _GNU_SOURCE
#endif
#include "host/tr_session_policy.h"
#include "tr_settings.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static int g_checks = 0;

#define CHECK(cond)                                                              \
    do {                                                                         \
        ++g_checks;                                                              \
        if (!(cond)) {                                                           \
            fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);      \
            exit(1);                                                             \
        }                                                                        \
    } while (0)

static void test_mode_parsing(void) {
    tr_session_mode_t mode = TR_SESSION_MODE_CONTROL;
    CHECK(tr_session_mode_parse_str("view", &mode) && mode == TR_SESSION_MODE_VIEW);
    CHECK(tr_session_mode_parse_str("control", &mode) && mode == TR_SESSION_MODE_CONTROL);
    CHECK(tr_session_mode_parse_str("VIEW", &mode) && mode == TR_SESSION_MODE_VIEW);
    CHECK(tr_session_mode_parse_str("Control", &mode) && mode == TR_SESSION_MODE_CONTROL);
    CHECK(!tr_session_mode_parse_str("", &mode));
    CHECK(!tr_session_mode_parse_str("root", &mode));
    CHECK(!tr_session_mode_parse_str("viewonly", &mode));
    CHECK(!tr_session_mode_parse_str(NULL, &mode));
    CHECK(strcmp(tr_session_mode_str(TR_SESSION_MODE_VIEW), "view") == 0);
    CHECK(strcmp(tr_session_mode_str(TR_SESSION_MODE_CONTROL), "control") == 0);

    const char *doc = "{\"mode\":\"view\",\"n\":1}";
    tr_jv_t *obj = tr_json_parse(doc, strlen(doc));
    CHECK(tr_jv_is_obj(obj));
    CHECK(tr_session_mode_parse_jv(tr_jv_get(obj, "mode"), &mode) && mode == TR_SESSION_MODE_VIEW);
    CHECK(!tr_session_mode_parse_jv(tr_jv_get(obj, "n"), &mode));
    CHECK(!tr_session_mode_parse_jv(NULL, &mode));
    tr_json_free(obj);
}

static void test_mutation_policy(void) {
    tr_mutation_ctx_t c;

    /* Local requests are always allowed. */
    memset(&c, 0, sizeof(c));
    c.local = true;
    c.caller_has_view = true;
    c.approval_required = true;
    CHECK(tr_session_mutation_decide(&c) == TR_MUTATION_ALLOW);
    CHECK(tr_session_mutation_decide(NULL) == TR_MUTATION_DENY_NO_CONTROL);

    /* Header matched a session: its mode decides. */
    memset(&c, 0, sizeof(c));
    c.header_session_found = true;
    c.header_session_mode = TR_SESSION_MODE_CONTROL;
    c.approval_required = true;
    c.caller_has_view = true;
    CHECK(tr_session_mutation_decide(&c) == TR_MUTATION_ALLOW);
    c.header_session_mode = TR_SESSION_MODE_VIEW;
    CHECK(tr_session_mutation_decide(&c) == TR_MUTATION_DENY_VIEW_ONLY);
    CHECK(strcmp(tr_session_mutation_code(TR_MUTATION_DENY_VIEW_ONLY), "view_only") == 0);

    /* Legacy headerless client, approval off: allowed unless the caller holds a view
     * session (and no approved control session). */
    memset(&c, 0, sizeof(c));
    CHECK(tr_session_mutation_decide(&c) == TR_MUTATION_ALLOW);
    c.caller_has_control = true;
    CHECK(tr_session_mutation_decide(&c) == TR_MUTATION_ALLOW);
    c.caller_has_control = false;
    c.caller_has_view = true;
    CHECK(tr_session_mutation_decide(&c) == TR_MUTATION_DENY_VIEW_ONLY);

    /* Headerless with approval required: needs an approved control session. */
    memset(&c, 0, sizeof(c));
    c.approval_required = true;
    CHECK(tr_session_mutation_decide(&c) == TR_MUTATION_DENY_NO_CONTROL);
    /* A caller that only holds a view session is told so (view_only), like the
     * header-matched path; only a control session lets a legacy caller through. */
    c.caller_has_view = true;
    CHECK(tr_session_mutation_decide(&c) == TR_MUTATION_DENY_VIEW_ONLY);
    CHECK(strcmp(tr_session_mutation_code(TR_MUTATION_DENY_NO_CONTROL), "approval_required") == 0);
    c.caller_has_control = true;
    CHECK(tr_session_mutation_decide(&c) == TR_MUTATION_ALLOW);
    CHECK(tr_session_mutation_message(TR_MUTATION_ALLOW)[0] == '\0');
}

static void test_approval_wait_env(void) {
    CHECK(tr_approval_wait_ms() == TR_APPROVAL_WAIT_MS);
    CHECK(TR_APPROVAL_WAIT_MS == 45000ULL);
    setenv("TAILREMOTE_APPROVAL_WAIT_MS", "1500", 1);
    CHECK(tr_approval_wait_ms() == 1500ULL);
    setenv("TAILREMOTE_APPROVAL_WAIT_MS", "10", 1);          /* clamped up */
    CHECK(tr_approval_wait_ms() == 500ULL);
    setenv("TAILREMOTE_APPROVAL_WAIT_MS", "999999", 1);      /* clamped down */
    CHECK(tr_approval_wait_ms() == 60000ULL);
    setenv("TAILREMOTE_APPROVAL_WAIT_MS", "abc", 1);         /* invalid -> default */
    CHECK(tr_approval_wait_ms() == TR_APPROVAL_WAIT_MS);
    unsetenv("TAILREMOTE_APPROVAL_WAIT_MS");
}

static void test_formatting(void) {
    char buf[32];
    tr_format_duration_ms(0, buf, sizeof(buf));
    CHECK(strcmp(buf, "0s") == 0);
    tr_format_duration_ms(45 * 1000ULL, buf, sizeof(buf));
    CHECK(strcmp(buf, "45s") == 0);
    tr_format_duration_ms((5 * 60ULL + 12ULL) * 1000ULL, buf, sizeof(buf));
    CHECK(strcmp(buf, "5m 12s") == 0);
    tr_format_duration_ms((63 * 60ULL) * 1000ULL, buf, sizeof(buf));
    CHECK(strcmp(buf, "1h 03m") == 0);
    tr_format_duration_ms((2 * 86400ULL + 5 * 3600ULL) * 1000ULL, buf, sizeof(buf));
    CHECK(strcmp(buf, "2d 5h") == 0);

    /* Local clock of 2024-01-02 03:04:05 UTC depends on TZ; just shape-check. */
    setenv("TZ", "UTC", 1);
    tzset();
    tr_format_clock_local((int64_t)1704164645LL * 1000LL, buf, sizeof(buf));
    CHECK(strcmp(buf, "03:04") == 0);
    tr_format_clock_local(0, buf, sizeof(buf));
    CHECK(buf[0] == '\0');
    unsetenv("TZ");
}

static bool fake_find_none(const char *cmd, void *ctx) {
    (void)cmd; (void)ctx;
    return false;
}

static bool fake_find_only(const char *cmd, void *ctx) {
    return strcmp(cmd, (const char *)ctx) == 0;
}

static bool fake_find_set(const char *cmd, void *ctx) {
    static const char *const generic[] = { "hyprlock", "swaylock", NULL };
    (void)ctx;
    for (int i = 0; generic[i]; ++i) {
        if (strcmp(cmd, generic[i]) == 0) return true;
    }
    return false;
}

static void test_lock_selection(void) {
    const char *argv[4];
    CHECK(!tr_lock_select_command(false, fake_find_none, NULL, argv));
    CHECK(argv[0] == NULL);
    CHECK(!tr_lock_select_command(false, NULL, NULL, argv));

    /* Omarchy prefers the themed `lock` script. */
    CHECK(tr_lock_select_command(true, fake_find_only, (void *)"lock", argv));
    CHECK(argv[0] && strcmp(argv[0], "lock") == 0 && argv[1] == NULL);

    /* Without Omarchy: hyprlock, then swaylock. */
    CHECK(tr_lock_select_command(false, fake_find_set, NULL, argv));
    CHECK(argv[0] && strcmp(argv[0], "hyprlock") == 0 && argv[1] == NULL);

    /* logind fallback carries its subcommand. */
    CHECK(tr_lock_select_command(false, fake_find_only, (void *)"loginctl", argv));
    CHECK(argv[0] && strcmp(argv[0], "loginctl") == 0 && argv[1] &&
          strcmp(argv[1], "lock-session") == 0 && argv[2] == NULL);

    /* Omarchy detected but no `lock` script: falls through to hyprlock. */
    CHECK(tr_lock_select_command(true, fake_find_set, NULL, argv));
    CHECK(argv[0] && strcmp(argv[0], "hyprlock") == 0);
}

static void test_security_settings_roundtrip(void) {
    char dir[] = "/tmp/tr-sec-settings-XXXXXX";
    CHECK(mkdtemp(dir) != NULL);
    char path[1024];
    snprintf(path, sizeof(path), "%s/settings.json", dir);
    setenv("TAILREMOTE_SETTINGS_PATH", path, 1);

    tr_security_settings_t sec;
    tr_settings_load_security(&sec);
    CHECK(!sec.require_approval && !sec.lock_after_control);

    /* Persisting security keeps the other sections intact. */
    tr_direct_settings_t dn;
    memset(&dn, 0, sizeof(dn));
    dn.enabled = true;
    dn.fixed_key = true;
    dn.port = 7455;
    snprintf(dn.token, sizeof(dn.token), "FixedKey123");
    CHECK(tr_settings_save_direct(&dn));
    CHECK(tr_settings_save_language("ja"));
    CHECK(tr_settings_save_share_tab_is_direct(true));

    sec.require_approval = true;
    sec.lock_after_control = true;
    CHECK(tr_settings_save_security(&sec));
    struct stat st;
    CHECK(stat(path, &st) == 0 && (st.st_mode & 0777) == 0600);
    FILE *fp = fopen(path, "r");
    CHECK(fp != NULL);
    char doc[2048] = {0};
    size_t n = fread(doc, 1, sizeof(doc) - 1, fp);
    fclose(fp);
    CHECK(n > 0);
    CHECK(strstr(doc, "\"security\":{\"requireApproval\":true,\"lockAfterControl\":true}") != NULL);

    tr_security_settings_t back;
    tr_settings_load_security(&back);
    CHECK(back.require_approval && back.lock_after_control);
    tr_direct_settings_t dn_back;
    tr_settings_load_direct(&dn_back);
    CHECK(dn_back.enabled && dn_back.fixed_key && dn_back.port == 7455 &&
          strcmp(dn_back.token, "FixedKey123") == 0);
    char lang[16];
    tr_settings_load_language(lang, sizeof(lang));
    CHECK(strcmp(lang, "ja") == 0);
    CHECK(tr_settings_load_share_tab_is_direct());

    /* Saving another section afterwards preserves security. */
    CHECK(tr_settings_save_share_tab_is_direct(false));
    tr_settings_load_security(&back);
    CHECK(back.require_approval && back.lock_after_control);

    /* Only one flag changes when the other is omitted by the caller. */
    back.lock_after_control = false;
    CHECK(tr_settings_save_security(&back));
    tr_settings_load_security(&back);
    CHECK(back.require_approval && !back.lock_after_control);

    CHECK(unlink(path) == 0);
    char lock_path[1100];
    snprintf(lock_path, sizeof(lock_path), "%s.lock", path);
    unlink(lock_path);
    CHECK(rmdir(dir) == 0);
    unsetenv("TAILREMOTE_SETTINGS_PATH");
}

int main(void) {
    test_mode_parsing();
    test_mutation_policy();
    test_approval_wait_env();
    test_formatting();
    test_lock_selection();
    test_security_settings_roundtrip();
    printf("test_session_policy: OK (%d checks)\n", g_checks);
    return 0;
}
