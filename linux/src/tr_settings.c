#include "tr_settings.h"

#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

static void ensure_parent_dirs(const char *path) {
    char dir[PATH_MAX];
    snprintf(dir, sizeof(dir), "%s", path);
    char *slash = strrchr(dir, '/');
    if (!slash || slash == dir) return;
    *slash = '\0';

    for (char *p = dir + 1; *p; ++p) {
        if (*p == '/') {
            *p = '\0';
            (void)mkdir(dir, 0755);
            *p = '/';
        }
    }
    (void)mkdir(dir, 0700);
}

bool tr_settings_config_dir(char *out, size_t cap) {
    if (!out || cap == 0) return false;
    const char *xdg = getenv("XDG_CONFIG_HOME");
    if (xdg && xdg[0]) {
        int n = snprintf(out, cap, "%s/tailremote", xdg);
        return n > 0 && (size_t)n < cap;
    }
    const char *home = getenv("HOME");
    if (!home || !home[0]) return false;
    int n = snprintf(out, cap, "%s/.config/tailremote", home);
    return n > 0 && (size_t)n < cap;
}

bool tr_settings_path(char *out, size_t cap) {
    if (!out || cap == 0) return false;
    const char *override = getenv("TAILREMOTE_SETTINGS_PATH");
    if (override && override[0]) {
        int n = snprintf(out, cap, "%s", override);
        return n > 0 && (size_t)n < cap;
    }
    char dir[PATH_MAX];
    if (!tr_settings_config_dir(dir, sizeof(dir))) return false;
    int n = snprintf(out, cap, "%s/settings.json", dir);
    return n > 0 && (size_t)n < cap;
}

int tr_settings_lock_acquire(const char *path) {
    if (!path || !path[0]) return -1;
    ensure_parent_dirs(path);

    char lock_path[PATH_MAX];
    int n = snprintf(lock_path, sizeof(lock_path), "%s.lock", path);
    if (n <= 0 || (size_t)n >= sizeof(lock_path)) return -1;

    int fd = open(lock_path, O_CREAT | O_RDWR | O_CLOEXEC | O_NOFOLLOW, 0600);
    if (fd < 0) return -1;
    (void)fchmod(fd, 0600);

    while (flock(fd, LOCK_EX) != 0) {
        if (errno == EINTR) continue;
        close(fd);
        return -1;
    }
    return fd;
}

void tr_settings_lock_release(int lock_fd) {
    if (lock_fd < 0) return;
    (void)flock(lock_fd, LOCK_UN);
    close(lock_fd);
}

bool tr_settings_write_atomic_0600(const char *path, const char *data, size_t len) {
    if (!path || !path[0] || (!data && len > 0)) return false;
    ensure_parent_dirs(path);

    char tmp[PATH_MAX];
    int tn = snprintf(tmp, sizeof(tmp), "%s.XXXXXX", path);
    if (tn <= 0 || (size_t)tn >= sizeof(tmp)) return false;

    int fd = mkstemp(tmp);
    if (fd < 0) return false;
    (void)fcntl(fd, F_SETFD, FD_CLOEXEC);
    if (fchmod(fd, 0600) != 0) {
        close(fd);
        (void)unlink(tmp);
        return false;
    }

    size_t written = 0;
    while (written < len) {
        ssize_t n = write(fd, data + written, len - written);
        if (n < 0) {
            if (errno == EINTR) continue;
            close(fd);
            (void)unlink(tmp);
            return false;
        }
        written += (size_t)n;
    }

    if (fsync(fd) != 0) {
        close(fd);
        (void)unlink(tmp);
        return false;
    }
    if (close(fd) != 0) {
        (void)unlink(tmp);
        return false;
    }
    if (rename(tmp, path) != 0) {
        (void)unlink(tmp);
        return false;
    }
    return true;
}

bool tr_settings_is_valid_direct_port(int port, uint16_t host_port) {
    if (port < 1024 || port > 65535) return false;
    if (port == 7443 || port == 17581) return false;
    if (host_port != 0 && port == (int)host_port) return false;
    return true;
}

bool tr_settings_parse_direct_port_jv(const tr_jv_t *v, uint16_t host_port, uint16_t *port_out) {
    if (!v || v->type != TR_JV_NUMBER) return false;
    int64_t p = 0;
    if (v->u.num.is_int) {
        p = v->u.num.i;
    } else {
        double d = v->u.num.d;
        if (!(d >= 1024.0 && d <= 65535.0)) return false;
        int64_t di = (int64_t)d;
        if ((double)di != d) return false;
        p = di;
    }
    if (p < 1024 || p > 65535) return false;
    if (!tr_settings_is_valid_direct_port((int)p, host_port)) return false;
    if (port_out) *port_out = (uint16_t)p;
    return true;
}

static tr_jv_t *read_settings_doc(void) {
    char path[PATH_MAX];
    if (!tr_settings_path(path, sizeof(path))) return NULL;
    FILE *fp = fopen(path, "rb");
    if (!fp) return NULL;
    enum { kMaxBytes = 65536 };
    char *buf = (char *)malloc(kMaxBytes);
    if (!buf) {
        fclose(fp);
        return NULL;
    }
    size_t n = fread(buf, 1, kMaxBytes - 1, fp);
    fclose(fp);
    if (n == 0) {
        free(buf);
        return NULL;
    }
    buf[n] = '\0';
    tr_jv_t *root = tr_json_parse(buf, n);
    free(buf);
    if (!tr_jv_is_obj(root)) {
        tr_json_free(root);
        return NULL;
    }
    return root;
}

bool tr_settings_valid_fixed_key(const char *key) {
    if (!key) return false;
    size_t len = strlen(key);
    if (len < 6 || len > 32) return false;
    for (size_t i = 0; i < len; ++i) {
        unsigned char c = (unsigned char)key[i];
        if (c < 0x21 || c > 0x7e) return false;
    }
    return true;
}

bool tr_settings_valid_legacy_fixed_key(const char *key) {
    if (!key) return false;
    size_t len = strlen(key);
    if (len < 12 || len > 64) return false;
    for (size_t i = 0; i < len; ++i) {
        unsigned char c = (unsigned char)key[i];
        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '_' || c == '-')) return false;
    }
    return true;
}

bool tr_settings_valid_stored_fixed_key(const char *key) {
    return tr_settings_valid_fixed_key(key) || tr_settings_valid_legacy_fixed_key(key);
}

static bool is_fresh_settings(void) {
    char path[PATH_MAX];
    struct stat st;
    return tr_settings_path(path, sizeof(path)) && lstat(path, &st) != 0 && errno == ENOENT;
}

static bool valid_language(const char *code) {
    const char *const codes[] = {"system", "en", "zh-Hans", "zh-Hant", "ja", "ko", "de", "fr", "es", "pt"};
    if (!code) return false;
    for (size_t i = 0; i < sizeof(codes) / sizeof(*codes); ++i) {
        if (strcmp(code, codes[i]) == 0) return true;
    }
    return false;
}

static const char *parse_language(const tr_jv_t *root) {
    const char *code = tr_jv_str(tr_jv_get(root, "language"), "system");
    return valid_language(code) ? code : "system";
}

static void parse_direct_from_doc(const tr_jv_t *root, tr_direct_settings_t *out) {
    memset(out, 0, sizeof(*out));
    out->enabled = false;
    out->port = TR_DIRECT_DEFAULT_PORT;
    if (!root) {
        out->enabled = is_fresh_settings();
        return;
    }

    const tr_jv_t *dn = tr_jv_get(root, "directNetwork");
    if (!tr_jv_is_obj(dn)) return;
    out->enabled = tr_jv_bool(tr_jv_get(dn, "enabled"), false);
    uint16_t p = TR_DIRECT_DEFAULT_PORT;
    if (tr_settings_parse_direct_port_jv(tr_jv_get(dn, "port"), 0, &p)) {
        out->port = p;
    }
    const tr_jv_t *token_val = tr_jv_get(dn, "token");
    const char *tok = tr_jv_str(token_val, NULL);
    const tr_jv_t *fixed_val = tr_jv_get(dn, "fixedKey");
    out->fixed_key = tr_jv_bool(fixed_val, false);
    if ((fixed_val && !tr_jv_is_bool(fixed_val)) ||
        (out->fixed_key &&
         (!tr_settings_valid_stored_fixed_key(tok) || strlen(tok) != tr_jv_len(token_val)))) {
        out->enabled = false;
        out->fixed_key = false;
        return;
    }
    if (tok && tok[0]) {
        snprintf(out->token, sizeof(out->token), "%s", tok);
    }
}

static bool parse_share_tab_from_doc(const tr_jv_t *root) {
    if (!root) return is_fresh_settings();
    const char *tab = tr_jv_str(tr_jv_get(root, "shareTab"), NULL);
    return (tab && strcmp(tab, "direct") == 0);
}

static void parse_security_from_doc(const tr_jv_t *root, tr_security_settings_t *out) {
    memset(out, 0, sizeof(*out));
    if (!root) return;
    const tr_jv_t *sec = tr_jv_get(root, "security");
    if (!tr_jv_is_obj(sec)) return;
    out->require_approval = tr_jv_bool(tr_jv_get(sec, "requireApproval"), false);
    out->lock_after_control = tr_jv_bool(tr_jv_get(sec, "lockAfterControl"), false);
}

/* Whole persisted document so saving one section never drops another. */
typedef struct {
    tr_direct_settings_t direct;
    bool share_tab_direct;
    char language[16];
    tr_security_settings_t security;
} tr_settings_doc_t;

static void parse_settings_doc(const tr_jv_t *root, tr_settings_doc_t *out) {
    memset(out, 0, sizeof(*out));
    parse_direct_from_doc(root, &out->direct);
    out->share_tab_direct = parse_share_tab_from_doc(root);
    snprintf(out->language, sizeof(out->language), "%s", parse_language(root));
    parse_security_from_doc(root, &out->security);
}

static bool write_settings_state_locked(const char *path, const tr_settings_doc_t *doc) {
    const tr_direct_settings_t *dn = &doc->direct;
    tr_jb_t jb;
    tr_jb_init(&jb, 384);
    tr_jb_obj_begin(&jb);
    tr_jb_kv_obj_begin(&jb, "directNetwork");
    tr_jb_kv_bool(&jb, "enabled", dn->enabled);
    tr_jb_kv_uint(&jb, "port", dn->port ? dn->port : TR_DIRECT_DEFAULT_PORT);
    tr_jb_kv_str(&jb, "token", dn->token);
    tr_jb_kv_bool(&jb, "fixedKey", dn->fixed_key);
    tr_jb_obj_end(&jb);
    tr_jb_kv_str(&jb, "shareTab", doc->share_tab_direct ? "direct" : "tailscale");
    tr_jb_kv_str(&jb, "language", doc->language);
    tr_jb_kv_obj_begin(&jb, "security");
    tr_jb_kv_bool(&jb, "requireApproval", doc->security.require_approval);
    tr_jb_kv_bool(&jb, "lockAfterControl", doc->security.lock_after_control);
    tr_jb_obj_end(&jb);
    tr_jb_obj_end(&jb);

    size_t len = 0;
    char *json = tr_jb_take(&jb, &len);
    if (!json) return false;
    bool ok = tr_settings_write_atomic_0600(path, json, len);
    free(json);
    return ok;
}

/* Load + modify + save under the settings file lock so every section survives. */
static bool update_settings_doc(void (*mutate)(tr_settings_doc_t *doc, void *ctx), void *ctx) {
    char path[PATH_MAX];
    if (!tr_settings_path(path, sizeof(path))) return false;
    int lock_fd = tr_settings_lock_acquire(path);
    if (lock_fd < 0) return false;
    tr_jv_t *root = read_settings_doc();
    tr_settings_doc_t doc;
    parse_settings_doc(root, &doc);
    tr_json_free(root);
    if (mutate) mutate(&doc, ctx);
    bool ok = write_settings_state_locked(path, &doc);
    tr_settings_lock_release(lock_fd);
    return ok;
}

static void mutate_direct(tr_settings_doc_t *doc, void *ctx) {
    doc->direct = *(const tr_direct_settings_t *)ctx;
}

static void mutate_share_tab(tr_settings_doc_t *doc, void *ctx) {
    doc->share_tab_direct = *(const bool *)ctx;
}

static void mutate_language(tr_settings_doc_t *doc, void *ctx) {
    snprintf(doc->language, sizeof(doc->language), "%s", (const char *)ctx);
}

static void mutate_security(tr_settings_doc_t *doc, void *ctx) {
    doc->security = *(const tr_security_settings_t *)ctx;
}

void tr_settings_load_direct(tr_direct_settings_t *out) {
    if (!out) return;
    tr_jv_t *root = read_settings_doc();
    parse_direct_from_doc(root, out);
    tr_json_free(root);
}

bool tr_settings_save_direct(const tr_direct_settings_t *cfg) {
    if (!cfg) return false;
    return update_settings_doc(mutate_direct, (void *)cfg);
}

bool tr_settings_load_share_tab_is_direct(void) {
    tr_jv_t *root = read_settings_doc();
    bool is_direct = parse_share_tab_from_doc(root);
    tr_json_free(root);
    return is_direct;
}

bool tr_settings_save_share_tab_is_direct(bool is_direct) {
    return update_settings_doc(mutate_share_tab, &is_direct);
}

void tr_settings_load_language(char *out, size_t cap) {
    if (!out || cap == 0) return;
    tr_jv_t *root = read_settings_doc();
    snprintf(out, cap, "%s", parse_language(root));
    tr_json_free(root);
}

bool tr_settings_save_language(const char *code) {
    if (!valid_language(code)) return false;
    return update_settings_doc(mutate_language, (void *)code);
}

void tr_settings_load_security(tr_security_settings_t *out) {
    if (!out) return;
    tr_jv_t *root = read_settings_doc();
    parse_security_from_doc(root, out);
    tr_json_free(root);
}

bool tr_settings_save_security(const tr_security_settings_t *cfg) {
    if (!cfg) return false;
    return update_settings_doc(mutate_security, (void *)cfg);
}
