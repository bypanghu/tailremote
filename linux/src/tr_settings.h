#pragma once

#include "tr_json.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define TR_DIRECT_DEFAULT_PORT 7444

typedef struct {
    bool enabled;
    bool fixed_key;
    uint16_t port;
    char token[65];
} tr_direct_settings_t;

/* Security settings (opt-in, both default to false). Persisted under "security". */
typedef struct {
    bool require_approval;    /* requireApproval: local confirmation before connections that did
                               * not authenticate with a fixed key may control this device */
    bool lock_after_control;  /* lockAfterControl: lock the OS shortly after the last connected
                               * remote viewer is gone, if any of them had control */
} tr_security_settings_t;

bool tr_settings_config_dir(char *out, size_t cap);
bool tr_settings_path(char *out, size_t cap);
int tr_settings_lock_acquire(const char *path);
void tr_settings_lock_release(int lock_fd);
bool tr_settings_write_atomic_0600(const char *path, const char *data, size_t len);

bool tr_settings_is_valid_direct_port(int port, uint16_t host_port);
bool tr_settings_parse_direct_port_jv(const tr_jv_t *v, uint16_t host_port, uint16_t *port_out);

bool tr_settings_valid_fixed_key(const char *key);
/* Previous fixed-key rule (12..64 chars of [A-Za-z0-9_-]); accepted only when reading
 * persisted settings/CLI values so existing 33..64 char keys keep working after upgrade. */
bool tr_settings_valid_legacy_fixed_key(const char *key);
bool tr_settings_valid_stored_fixed_key(const char *key);
void tr_settings_load_language(char *out, size_t cap);
bool tr_settings_save_language(const char *code);

void tr_settings_load_direct(tr_direct_settings_t *out);
bool tr_settings_save_direct(const tr_direct_settings_t *cfg);

bool tr_settings_load_share_tab_is_direct(void);
bool tr_settings_save_share_tab_is_direct(bool is_direct);

void tr_settings_load_security(tr_security_settings_t *out);
bool tr_settings_save_security(const tr_security_settings_t *cfg);

#ifdef __cplusplus
}
#endif
