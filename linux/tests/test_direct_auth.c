#include "tr_direct_auth.h"

#include <stdio.h>
#include <string.h>

#define CHECK(cond)                                                               \
    do {                                                                          \
        if (!(cond)) {                                                            \
            fprintf(stderr, "FAIL: %s:%d: %s\n", __FILE__, __LINE__, #cond);      \
            return 1;                                                             \
        }                                                                         \
    } while (0)

static int hex_nibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    return -1;
}

static bool decode_fixed_cookie(const char *cookie, char *out, size_t cap) {
    size_t prefix = strlen(TR_DIRECT_FIXED_COOKIE_PREFIX);
    if (!cookie || strncmp(cookie, TR_DIRECT_FIXED_COOKIE_PREFIX, prefix) != 0) return false;
    const char *hex = cookie + prefix;
    size_t n = strlen(hex);
    if (n == 0 || (n & 1u) != 0 || n / 2 + 1 > cap) return false;
    for (size_t i = 0; i < n / 2; ++i) {
        int hi = hex_nibble(hex[i * 2]);
        int lo = hex_nibble(hex[i * 2 + 1]);
        if (hi < 0 || lo < 0) return false;
        out[i] = (char)((hi << 4) | lo);
    }
    out[n / 2] = '\0';
    return true;
}

int main(void) {
    /* Fixed keys match exactly and are case-sensitive even for Crockford-shaped 6-char keys. */
    CHECK(tr_direct_fixed_key_matches_exact("aBc234", "aBc234"));
    CHECK(!tr_direct_fixed_key_matches_exact("ABC234", "aBc234"));
    CHECK(!tr_direct_fixed_key_matches_exact("abc234", "aBc234"));
    CHECK(!tr_direct_fixed_key_matches_exact("abc23l", "abc231"));
    CHECK(!tr_direct_fixed_key_matches_exact("aBc234 ", "aBc234"));
    CHECK(!tr_direct_fixed_key_matches_exact("", ""));
    CHECK(!tr_direct_fixed_key_matches_exact(NULL, "aBc234"));

    char out[TR_DIRECT_AUTH_COOKIE_MAX];
    /* Fixed cookie uses only "k1." + lowercase hex (no raw key/delimiters). */
    CHECK(tr_direct_fixed_cookie_encode("aBc234", out, sizeof(out)));
    CHECK(strcmp(out, "k1.614263323334") == 0);

    const char *symbol_key = "K3y\"with\\symbols;=,";
    CHECK(tr_direct_fixed_cookie_encode(symbol_key, out, sizeof(out)));
    CHECK(strncmp(out, "k1.", 3) == 0);
    CHECK(strlen(out) > 3);
    for (size_t i = 3; out[i]; ++i) {
        CHECK((out[i] >= '0' && out[i] <= '9') || (out[i] >= 'a' && out[i] <= 'f'));
    }
    char decoded[128];
    CHECK(decode_fixed_cookie(out, decoded, sizeof(decoded)));
    CHECK(strcmp(decoded, symbol_key) == 0);

    /* Earlier 64-byte fixed keys encode to 131 bytes (+ NUL = 132). */
    char legacy[65];
    memset(legacy, 'L', 64);
    legacy[64] = '\0';
    char encoded[TR_DIRECT_AUTH_COOKIE_MAX];
    CHECK(tr_direct_fixed_cookie_encode(legacy, encoded, sizeof(encoded)));
    CHECK(strlen(encoded) == 131);
    CHECK(sizeof(encoded) == 132);
    CHECK(strncmp(encoded, "k1.4c4c", 7) == 0);
    CHECK(decode_fixed_cookie(encoded, decoded, sizeof(decoded)));
    CHECK(strcmp(decoded, legacy) == 0);
    CHECK(!tr_direct_fixed_cookie_encode(legacy, encoded, 131)); /* needs NUL too */
    char too_long[66];
    memset(too_long, 'X', 65);
    too_long[65] = '\0';
    CHECK(!tr_direct_fixed_cookie_encode(too_long, out, sizeof(out)));
    CHECK(!tr_direct_fixed_cookie_encode("", out, sizeof(out)));

    /* Non-fixed cookies remain the raw token, unchanged from the generated path. */
    CHECK(tr_direct_auth_cookie_value(false, "ABC234", out, sizeof(out)));
    CHECK(strcmp(out, "ABC234") == 0);
    CHECK(tr_direct_auth_cookie_value(false, "a8f3c92e1b4d7065", out, sizeof(out)));
    CHECK(strcmp(out, "a8f3c92e1b4d7065") == 0);
    CHECK(tr_direct_auth_cookie_value(true, "ABC234", out, sizeof(out)));
    CHECK(strcmp(out, "k1.414243323334") == 0);
    CHECK(!tr_direct_auth_cookie_value(true, "ABC234", out, 7)); /* needs 16 */
    CHECK(tr_direct_auth_cookie_value(true, "ABC234", out, 16));

    /* Fixed cookie matching requires exact k1. hex, never the raw fixed key. */
    CHECK(tr_direct_auth_cookie_matches(true, "k1.614263323334", "aBc234"));
    CHECK(!tr_direct_auth_cookie_matches(true, "aBc234", "aBc234"));
    CHECK(!tr_direct_auth_cookie_matches(true, "k1.414243323334", "aBc234"));
    CHECK(!tr_direct_auth_cookie_matches(true, "", "aBc234"));
    CHECK(!tr_direct_auth_cookie_matches(true, "k1.4c4c", "MM"));
    /* Hex is canonical lowercase; uppercase hex is not an exact match. */
    CHECK(tr_direct_auth_cookie_matches(true, "k1.7a7a7a7a7a7a", "zzzzzz"));
    CHECK(!tr_direct_auth_cookie_matches(true, "k1.7A7A7A7A7A7A", "zzzzzz"));
    /* Legacy 64-byte key matches its prefixed encoded cookie. */
    CHECK(tr_direct_fixed_cookie_encode(legacy, encoded, sizeof(encoded)));
    CHECK(tr_direct_auth_cookie_matches(true, encoded, legacy));

    /* Generated/non-fixed cookie matching stays exact raw-token comparison. */
    CHECK(tr_direct_auth_cookie_matches(false, "ABC234", "ABC234"));
    CHECK(!tr_direct_auth_cookie_matches(false, "abc234", "ABC234"));
    CHECK(!tr_direct_auth_cookie_matches(false, "k1.414243323334", "ABC234"));
    CHECK(!tr_direct_auth_cookie_matches(false, "", "ABC234"));

    printf("test_direct_auth: OK\n");
    return 0;
}
