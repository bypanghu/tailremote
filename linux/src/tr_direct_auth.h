#pragma once

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Fixed LAN access keys may contain cookie delimiters, so their auth cookie value is
 * "k1." followed by the lowercase hex encoding of the exact key bytes. Generated /
 * non-fixed credentials keep their existing raw token cookie. Legacy fixed keys can
 * be up to 64 bytes, which encodes to 3 + 128 = 131 bytes plus NUL. */
#define TR_DIRECT_FIXED_COOKIE_PREFIX "k1."
#define TR_DIRECT_AUTH_COOKIE_MAX 132

/* Exact, case-sensitive, constant-time comparison for fixed keys. Never applies the
 * generated short-code Crockford normalization, even for 6-char Crockford-shaped keys. */
bool tr_direct_fixed_key_matches_exact(const char *candidate, const char *expected);

/* Encodes the fixed key cookie value ("k1." + lowercase hex) into out. Returns false
 * if key is empty/too long or cap is smaller than needed (including the NUL). */
bool tr_direct_fixed_cookie_encode(const char *key, char *out, size_t cap);

/* Cookie value for the active credential: fixed -> prefixed hex, otherwise raw token. */
bool tr_direct_auth_cookie_value(bool fixed, const char *token, char *out, size_t cap);

/* Validates an incoming tr_auth cookie value against the active credential. Fixed
 * keys require the exact k1. hex encoding (raw keys are never accepted); non-fixed
 * credentials keep the previous exact raw-token match. */
bool tr_direct_auth_cookie_matches(bool fixed, const char *cookie_value, const char *token);

#ifdef __cplusplus
}
#endif
