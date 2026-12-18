#include "tr_direct_auth.h"

#include <string.h>

static bool ct_eq_str(const char *a, const char *b) {
    if (!a || !b) return false;
    size_t la = strlen(a);
    size_t lb = strlen(b);
    if (la == 0 || la != lb) return false;
    volatile unsigned char diff = 0;
    for (size_t i = 0; i < la; ++i) {
        diff |= (unsigned char)a[i] ^ (unsigned char)b[i];
    }
    return diff == 0;
}

bool tr_direct_fixed_key_matches_exact(const char *candidate, const char *expected) {
    if (!candidate || !expected) return false;
    return ct_eq_str(candidate, expected);
}

bool tr_direct_fixed_cookie_encode(const char *key, char *out, size_t cap) {
    if (!key || !out || cap == 0) return false;
    size_t len = strlen(key);
    if (len == 0 || len > 64) return false;
    size_t prefix_len = sizeof(TR_DIRECT_FIXED_COOKIE_PREFIX) - 1;
    size_t need = prefix_len + len * 2 + 1;
    if (need > cap || need > TR_DIRECT_AUTH_COOKIE_MAX) return false;
    memcpy(out, TR_DIRECT_FIXED_COOKIE_PREFIX, prefix_len);
    static const char hex[] = "0123456789abcdef";
    char *p = out + prefix_len;
    for (size_t i = 0; i < len; ++i) {
        unsigned char c = (unsigned char)key[i];
        *p++ = hex[c >> 4];
        *p++ = hex[c & 0x0f];
    }
    *p = '\0';
    return true;
}

bool tr_direct_auth_cookie_value(bool fixed, const char *token, char *out, size_t cap) {
    if (!token || !token[0] || !out || cap == 0) return false;
    if (fixed) return tr_direct_fixed_cookie_encode(token, out, cap);
    size_t len = strlen(token);
    if (len + 1 > cap) return false;
    memcpy(out, token, len + 1);
    return true;
}

bool tr_direct_auth_cookie_matches(bool fixed, const char *cookie_value, const char *token) {
    if (!cookie_value || !cookie_value[0] || !token || !token[0]) return false;
    if (!fixed) return ct_eq_str(cookie_value, token);
    char expected[TR_DIRECT_AUTH_COOKIE_MAX];
    if (!tr_direct_fixed_cookie_encode(token, expected, sizeof(expected))) return false;
    return ct_eq_str(cookie_value, expected);
}
