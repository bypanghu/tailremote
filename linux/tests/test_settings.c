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
    CHECK(!tr_settings_valid_fixed_key("too-short"));
    CHECK(!tr_settings_valid_fixed_key("invalid whitespace"));
    CHECK(tr_settings_valid_fixed_key("Sample_Key-2026"));

    cfg.enabled = false;
    cfg.fixed_key = true;
    snprintf(cfg.token, sizeof(cfg.token), "%s", "Sample_Key-2026");
    CHECK(tr_settings_save_direct(&cfg));
    CHECK(tr_settings_save_language("zh-Hans"));
    CHECK(!tr_settings_save_language("invalid"));
    char lang[16];
    tr_settings_load_language(lang, sizeof(lang));
    CHECK(strcmp(lang, "zh-Hans") == 0);
    CHECK(tr_settings_save_share_tab_is_direct(false));
    tr_settings_load_direct(&cfg);
    CHECK(!cfg.enabled && cfg.fixed_key && strcmp(cfg.token, "Sample_Key-2026") == 0);
    CHECK(!tr_settings_load_share_tab_is_direct());
    tr_settings_load_language(lang, sizeof(lang));
    CHECK(strcmp(lang, "zh-Hans") == 0);
    struct stat st;
    CHECK(stat(path, &st) == 0 && (st.st_mode & 0777) == 0600);

    const char corrupt[] = "{";
    CHECK(tr_settings_write_atomic_0600(path, corrupt, sizeof(corrupt) - 1));
    tr_settings_load_direct(&cfg);
    CHECK(!cfg.enabled && !cfg.fixed_key);
    CHECK(unlink(path) == 0);
    CHECK(unlink(lock_path) == 0);
    CHECK(rmdir(dir) == 0);
    return 0;
}
