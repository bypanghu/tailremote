#include "tr_settings.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#define CHECK(expr) do { if (!(expr)) { fprintf(stderr, "Failed: %s\n", #expr); return 1; } } while (0)

int main(void) {
    char dir[] = "/tmp/tailremote-settings-XXXXXX";
    CHECK(mkdtemp(dir) != NULL);
    char path[256], lock_path[256];
    CHECK(snprintf(path, sizeof(path), "%s/settings.json", dir) > 0);
    CHECK(snprintf(lock_path, sizeof(lock_path), "%s.lock", path) > 0);
    CHECK(setenv("TAILREMOTE_SETTINGS_PATH", path, 1) == 0);

    tr_direct_settings_t cfg;
    tr_settings_load_direct(&cfg);
    CHECK(cfg.enabled && cfg.port == TR_DIRECT_DEFAULT_PORT && !cfg.fixed_key);
    CHECK(tr_settings_load_share_tab_is_direct());
    /* New fixed-key rule: 6..32 printable ASCII characters, no spaces. */
    CHECK(!tr_settings_valid_fixed_key("short"));
    CHECK(tr_settings_valid_fixed_key("sixchr"));
    CHECK(tr_settings_valid_fixed_key("Sample_Key-2026"));
    CHECK(tr_settings_valid_fixed_key("K3y\"with\\symbols;=,"));
    CHECK(tr_settings_valid_fixed_key("abcDEF"));
    CHECK(tr_settings_valid_fixed_key("ABC234"));  /* 6-char Crockford shape is still a fixed key */
    CHECK(!tr_settings_valid_fixed_key("has space"));
    CHECK(!tr_settings_valid_fixed_key("tab\tkey"));
    CHECK(!tr_settings_valid_fixed_key("nonascii\xc3\xa9"));
    CHECK(!tr_settings_valid_fixed_key("123456789012345678901234567890123"));  /* 33 */
    /* Older 12..64 [A-Za-z0-9_-] keys remain readable by the stored-key validator. */
    char legacy[65];
    memset(legacy, 'L', 64);
    legacy[64] = '\0';
    CHECK(tr_settings_valid_legacy_fixed_key("Sample_Key-2026"));
    CHECK(tr_settings_valid_legacy_fixed_key(legacy));
    CHECK(tr_settings_valid_stored_fixed_key(legacy));
    CHECK(tr_settings_valid_stored_fixed_key("K3y\"with\\symbols;=,"));
    CHECK(!tr_settings_valid_stored_fixed_key("short"));
    CHECK(!tr_settings_valid_stored_fixed_key("has space"));

    cfg.enabled = false;
    cfg.fixed_key = true;
    const char *symbol_key = "K3y\"with\\symbols;=,";
    snprintf(cfg.token, sizeof(cfg.token), "%s", symbol_key);
    CHECK(tr_settings_save_direct(&cfg));
    CHECK(tr_settings_save_language("zh-Hans"));
    CHECK(!tr_settings_save_language("invalid"));
    char lang[16];
    tr_settings_load_language(lang, sizeof(lang));
    CHECK(strcmp(lang, "zh-Hans") == 0);
    CHECK(tr_settings_save_share_tab_is_direct(false));
    tr_settings_load_direct(&cfg);
    CHECK(!cfg.enabled && cfg.fixed_key && strcmp(cfg.token, symbol_key) == 0);
    CHECK(!tr_settings_load_share_tab_is_direct());
    tr_settings_load_language(lang, sizeof(lang));
    CHECK(strcmp(lang, "zh-Hans") == 0);
    struct stat st;
    CHECK(stat(path, &st) == 0 && (st.st_mode & 0777) == 0600);

    /* Saved legacy 64-byte keys (and 6-char Crockford-shaped keys) survive a reload. */
    char legacy_doc[1024];
    int ln = snprintf(legacy_doc, sizeof(legacy_doc),
                      "{\"directNetwork\":{\"enabled\":true,\"port\":7444,"
                      "\"token\":\"%s\",\"fixedKey\":true}}",
                      legacy);
    CHECK(ln > 0 && (size_t)ln < sizeof(legacy_doc));
    CHECK(tr_settings_write_atomic_0600(path, legacy_doc, (size_t)ln));
    tr_settings_load_direct(&cfg);
    CHECK(cfg.enabled && cfg.fixed_key && strcmp(cfg.token, legacy) == 0);

    const char *crooked_doc =
        "{\"directNetwork\":{\"enabled\":true,\"port\":7444,"
        "\"token\":\"aBc234\",\"fixedKey\":true}}";
    CHECK(tr_settings_write_atomic_0600(path, crooked_doc, strlen(crooked_doc)));
    tr_settings_load_direct(&cfg);
    CHECK(cfg.enabled && cfg.fixed_key && strcmp(cfg.token, "aBc234") == 0);

    /* A stored fixed-key flag with an invalid token disables Direct Network safely. */
    const char *bad_doc =
        "{\"directNetwork\":{\"enabled\":true,\"port\":7444,"
        "\"token\":\"has space\",\"fixedKey\":true}}";
    CHECK(tr_settings_write_atomic_0600(path, bad_doc, strlen(bad_doc)));
    tr_settings_load_direct(&cfg);
    CHECK(!cfg.enabled && !cfg.fixed_key);

    const char corrupt[] = "{";
    CHECK(tr_settings_write_atomic_0600(path, corrupt, sizeof(corrupt) - 1));
    tr_settings_load_direct(&cfg);
    CHECK(!cfg.enabled && !cfg.fixed_key);
    CHECK(unlink(path) == 0);
    CHECK(unlink(lock_path) == 0);
    CHECK(rmdir(dir) == 0);
    return 0;
}
