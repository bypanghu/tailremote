#include "DirectNetwork.h"
#include <winsock2.h>
#include <iphlpapi.h>
#include <cstdio>

using namespace tv;

#define CHECK(cond)                                                          \
    do {                                                                     \
        if (!(cond)) {                                                       \
            std::fprintf(stderr, "FAIL: %s (%s:%d)\n", #cond, __FILE__, __LINE__); \
            return 1;                                                        \
        }                                                                    \
    } while (0)

int main() {
    // 1. Excluded IPv4 ranges (loopback, link-local, RFC 2544 benchmark/proxy TUN 198.18.0.0/15)
    CHECK(isExcludedDirectIPv4("127.0.0.1"));
    CHECK(isExcludedDirectIPv4("169.254.1.2"));
    CHECK(isExcludedDirectIPv4("198.18.0.1"));
    CHECK(isExcludedDirectIPv4("198.19.255.254"));

    CHECK(!isExcludedDirectIPv4("198.17.255.254"));
    CHECK(!isExcludedDirectIPv4("198.20.0.1"));
    CHECK(!isExcludedDirectIPv4("198.180.1.1"));
    CHECK(!isExcludedDirectIPv4("192.168.1.10"));
    CHECK(!isExcludedDirectIPv4("100.64.0.1"));

    // 2. Physical LAN ranks ahead of virtual Ethernet (VMnet1/VMnet8) and VPN
    DirectInterface vmnet1{"VMware Network Adapter VMnet1", "192.168.152.1", "LAN \xC2\xB7 192.168.152.1"};
    DirectInterface vmnet8{"VMware Network Adapter VMnet8", "192.168.248.1", "LAN \xC2\xB7 192.168.248.1"};
    DirectInterface vEthernet{"vEthernet (External)", "192.168.1.50", "LAN \xC2\xB7 192.168.1.50"};
    DirectInterface wlan{"WLAN", "192.168.1.20", "LAN \xC2\xB7 192.168.1.20"};
    DirectInterface isolatedEth{"Ethernet", "192.168.10.2", "LAN \xC2\xB7 192.168.10.2"};
    DirectInterface tailscale{"Tailscale", "100.64.0.1", "VPN \xC2\xB7 100.64.0.1"};
    DirectInterface priv{"Custom", "10.0.0.5", "Private \xC2\xB7 10.0.0.5"};
    DirectInterface other{"Other", "203.0.113.5", "Other \xC2\xB7 203.0.113.5"};

    int rWlanGw = directInterfaceRank(wlan, IF_TYPE_IEEE80211, true, true);
    int rEthNoGw = directInterfaceRank(isolatedEth, IF_TYPE_ETHERNET_CSMACD, true, false);
    int rVethGw = directInterfaceRank(vEthernet, IF_TYPE_ETHERNET_CSMACD, false, true);
    int rVmnet1 = directInterfaceRank(vmnet1, IF_TYPE_ETHERNET_CSMACD, false, false);
    int rVmnet8 = directInterfaceRank(vmnet8, IF_TYPE_ETHERNET_CSMACD, false, false);
    int rVpn = directInterfaceRank(tailscale, IF_TYPE_TUNNEL, false, false);
    int rPriv = directInterfaceRank(priv, IF_TYPE_OTHER, false, false);
    int rOther = directInterfaceRank(other, IF_TYPE_OTHER, false, false);

    CHECK(rWlanGw == 0);
    CHECK(rEthNoGw == 1);
    CHECK(rVethGw == 2);
    CHECK(rVmnet1 == 3);
    CHECK(rVmnet8 == 3);
    CHECK(rVpn == 4);
    CHECK(rPriv == 5);
    CHECK(rOther == 6);

    // Physical LAN with gateway < physical LAN without gateway < virtual LAN with gateway < VMnet < VPN < Private < Other
    CHECK(rWlanGw < rEthNoGw);
    CHECK(rEthNoGw < rVethGw);
    CHECK(rVethGw < rVmnet1);
    CHECK(rVmnet1 < rVpn);
    CHECK(rVpn < rPriv);
    CHECK(rPriv < rOther);

    // 3. Fixed key spec: 6-32 printable ASCII excluding spaces (0x21..0x7E), case-sensitive.
    CHECK(!isValidDirectKey(""));
    CHECK(!isValidDirectKey("short"));                                   // 5
    CHECK(!isValidDirectKey("abcde"));                                   // 5
    CHECK(isValidDirectKey("abcdef"));                                   // 6 exact
    CHECK(isValidDirectKey("ABC123"));                                   // 6 chars, also Crockford-shaped
    CHECK(isValidDirectKey("!!!!!!"));                                   // 6 punctuation
    CHECK(isValidDirectKey("a;b=c,d"));                                  // cookie delimiters
    CHECK(isValidDirectKey("a\"b\\c'`"));                                // quote/backslash/backtick/apostrophe
    CHECK(isValidDirectKey("~}|{zyxwv"));
    CHECK(isValidDirectKey("key.with.dots.and.more"));
    CHECK(isValidDirectKey("key/with/slashes/ok"));
    CHECK(isValidDirectKey("key=with=equals=sign"));
    CHECK(isValidDirectKey("TailRemote_2024-x64"));
    CHECK(isValidDirectKey("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdef"));         // 32
    CHECK(!isValidDirectKey(std::string(33, 'A')));                      // 33 rejected for new keys
    CHECK(!isValidDirectKey(std::string(64, 'A')));                      // legacy size only accepted on read
    CHECK(!isValidDirectKey("has space in the key value!!"));
    CHECK(!isValidDirectKey(" trailing "));
    CHECK(!isValidDirectKey("tab\tinside"));
    CHECK(!isValidDirectKey("line\nbreak"));
    CHECK(!isValidDirectKey("del\x7f" "key"));                           // DEL excluded
    CHECK(!isValidDirectKey("unicode\xE2\x80\x93" "dash-key-value"));    // non-ASCII rejected
    constexpr char keyWithNul[] = "nul\0byte-in-key-value";
    CHECK(!isValidDirectKey(std::string_view(keyWithNul, sizeof(keyWithNul) - 1)));
    // Every printable non-space ASCII byte is accepted; control / DEL / high bytes are rejected.
    for (int c = 0x21; c <= 0x7E; ++c) CHECK(isValidDirectKey(std::string(6, static_cast<char>(c))));
    for (int c = 0; c <= 0x20; ++c) CHECK(!isValidDirectKey(std::string(6, static_cast<char>(c))));
    for (int c = 0x7F; c <= 0xFF; ++c) CHECK(!isValidDirectKey(std::string(6, static_cast<char>(c))));

    // Legacy fixed keys (12-64 [A-Za-z0-9_-]) are preserved only when reading persisted settings.
    CHECK(!isValidLegacyDirectKey("abcdef"));                            // 6 new-style key is not legacy
    CHECK(!isValidLegacyDirectKey("abcdefghijk"));                       // 11
    CHECK(isValidLegacyDirectKey("abcdefghijkl"));                       // 12
    CHECK(isValidLegacyDirectKey("TailRemote_2024-x64"));
    CHECK(isValidLegacyDirectKey(std::string(64, 'A')));                 // 64
    CHECK(!isValidLegacyDirectKey(std::string(65, 'A')));                // 65
    CHECK(!isValidLegacyDirectKey("key.with.dots.and.more"));
    CHECK(!isValidLegacyDirectKey("key/with/slashes/ok"));
    CHECK(!isValidLegacyDirectKey("a;b=c,d"));
    CHECK(isValidStoredDirectKey("a;b=c,d"));                            // new spec readable
    CHECK(isValidStoredDirectKey(std::string(64, 'A')));                 // old 64-char key readable
    CHECK(!isValidStoredDirectKey(std::string(65, 'A')));

    // Case-sensitive: both cases are valid keys and remain distinct strings.
    CHECK(isValidDirectKey("CaseSensitiveKey"));
    CHECK(isValidDirectKey("casesensitivekey"));
    CHECK(!constantTimeEqual("CaseSensitiveKey", "casesensitivekey"));

    // 4. Persisted token validity: every credential earlier versions accepted stays trusted, garbage fails closed.
    CHECK(isValidDirectToken("ABC123"));                         // generated Crockford code
    CHECK(isValidDirectToken("0123456789abcdef0123456789abcdef")); // legacy long token
    CHECK(isValidDirectToken("legacy-token_with.specials~"));     // hand-set value, no whitespace
    CHECK(!isValidDirectToken(""));
    CHECK(!isValidDirectToken("has a space"));
    CHECK(!isValidDirectToken("tab\tinside"));
    CHECK(!isValidDirectToken(std::string("nul\0byte", 8)));
    CHECK(!isValidDirectToken(std::string(257, 'x')));

    // Generated codes keep the forgiving normalisation (case, O->0, I/L->1, dashes/spaces stripped).
    CHECK(directTokenMatches("abc-123", "ABC123"));
    CHECK(!directTokenMatches("ABC124", "ABC123"));
    // Fixed keys and legacy long tokens match exactly: no normalisation, case-sensitive.
    CHECK(directTokenMatches("TailRemote_2024", "TailRemote_2024"));
    CHECK(!directTokenMatches("tailremote_2024", "TailRemote_2024"));
    CHECK(!directTokenMatches("TailRemote-2024", "TailRemote_2024"));
    CHECK(!directTokenMatches(" TailRemote_2024", "TailRemote_2024"));
    CHECK(directTokenMatches("legacy-token", "legacy-token"));
    CHECK(!directTokenMatches("LEGACY-TOKEN", "legacy-token"));

    // Fixed keys are always exact and case-sensitive, even when 6 characters look like a Crockford code.
    DirectConfig fixedShort;
    fixedShort.key = "ABC123";
    CHECK(directCredentialMatches("ABC123", fixedShort));
    CHECK(!directCredentialMatches("abc123", fixedShort));
    CHECK(!directCredentialMatches("ABC-123", fixedShort));
    CHECK(!directCredentialMatches("abc-123", fixedShort));
    CHECK(!directCredentialMatches("ABC124", fixedShort));
    CHECK(!directCredentialMatches(" ABC123 ", fixedShort));
    DirectConfig fixedLowerShort;
    fixedLowerShort.key = "abc123";
    CHECK(directCredentialMatches("abc123", fixedLowerShort));
    CHECK(!directCredentialMatches("ABC123", fixedLowerShort));
    DirectConfig punctKey;
    punctKey.key = "a;b=c,d\"e\\f";
    CHECK(isValidDirectKey(punctKey.key));
    CHECK(directCredentialMatches(punctKey.key, punctKey));
    CHECK(!directCredentialMatches("a;b=c,d\"e\\g", punctKey));
    // Generated and legacy configs keep their previous matching behavior.
    DirectConfig generatedShort;
    generatedShort.token = "ABC123";
    CHECK(directCredentialMatches("abc-123", generatedShort));
    DirectConfig legacyLong;
    legacyLong.token = "legacy-token";
    CHECK(directCredentialMatches("legacy-token", legacyLong));
    CHECK(!directCredentialMatches("LEGACY-TOKEN", legacyLong));

    // 4b. Fixed-mode cookies use a fixed-only safe encoding ("k1." + lowercase hex); raw keys and delimiter
    //     punctuation never appear in the cookie value. Generated/legacy cookie values stay raw tokens.
    {
        DirectConfig punct;
        punct.key = "a;b=c,d";
        CHECK(encodeDirectFixedKeyCookie(punct.key) == "k1.613b623d632c64");
        const std::string cookie = directCookieValue(punct);
        CHECK(cookie == "k1.613b623d632c64");
        for (char bad : {';', '=', ',', '"', '\\', ' ', '\t', '\r', '\n'})
            CHECK(cookie.find(bad) == std::string::npos);
        CHECK(cookie.find(punct.key) == std::string::npos);
        CHECK(directCookieMatches(cookie, punct));
        CHECK(!directCookieMatches(punct.key, punct));                  // raw key cookie rejected
        CHECK(!directCookieMatches("k1.613B623D632C64", punct));        // exact encoding only
        CHECK(!directCookieMatches("k1.613b623d632c65", punct));

        DirectConfig shortFixed;
        shortFixed.key = "ABC123";
        CHECK(directCookieValue(shortFixed) == "k1.414243313233");
        CHECK(directCookieMatches("k1.414243313233", shortFixed));
        CHECK(!directCookieMatches("ABC123", shortFixed));

        DirectConfig generated;
        generated.token = "ABC123";
        CHECK(directCookieValue(generated) == "ABC123");
        CHECK(directCookieMatches("ABC123", generated));
        CHECK(!directCookieMatches("abc-123", generated));

        DirectConfig legacy;
        legacy.token = "legacy-long-token-value";
        CHECK(directCookieValue(legacy) == "legacy-long-token-value");
        CHECK(directCookieMatches("legacy-long-token-value", legacy));

        DirectConfig empty;
        CHECK(directCookieValue(empty).empty());
        CHECK(!directCookieMatches("", empty));
        CHECK(!directCookieMatches("anything", empty));
    }

    // 5. Share links: generated codes travel in /t/<code> links, legacy long tokens keep ?token= links,
    //    fixed keys never appear in any URL (their link is the plain base URL).
    {
        DirectConfig generated;
        generated.token = "ABC123";
        CHECK(directShareURL("192.168.1.10", 7444, generated) == "http://192.168.1.10:7444/t/ABC123");
        CHECK(directQRURL("192.168.1.10", 7444, generated) == "HTTP://192.168.1.10:7444/T/ABC123");
        DirectConfig legacy;
        legacy.token = "legacy-long-token-value";
        CHECK(directShareURL("192.168.1.10", 7444, legacy) == "http://192.168.1.10:7444/?token=legacy-long-token-value");
        CHECK(directQRURL("192.168.1.10", 7444, legacy) == "http://192.168.1.10:7444/?token=legacy-long-token-value");
        DirectConfig fixed;
        fixed.token = "ABC123";
        fixed.key = "TailRemote_2024";
        CHECK(directShareURL("192.168.1.10", 7444, fixed) == "http://192.168.1.10:7444");
        CHECK(directQRURL("192.168.1.10", 7444, fixed) == "http://192.168.1.10:7444");
        CHECK(directShareURL("192.168.1.10", 7444, fixed).find("TailRemote") == std::string::npos);

        // A 6-character fixed key shaped like a Crockford code never enters /t/ links, and punctuation keys
        // never enter base URLs or query strings.
        DirectConfig shortFixed;
        shortFixed.token = "ABC123";
        shortFixed.key = "ABC123";
        CHECK(directShareURL("192.168.1.10", 7444, shortFixed) == "http://192.168.1.10:7444");
        CHECK(directQRURL("192.168.1.10", 7444, shortFixed) == "http://192.168.1.10:7444");
        DirectConfig punctFixed;
        punctFixed.token = "ABC123";
        punctFixed.key = "a;b=c,d";
        CHECK(directShareURL("192.168.1.10", 7444, punctFixed) == "http://192.168.1.10:7444");
        CHECK(directQRURL("192.168.1.10", 7444, punctFixed) == "http://192.168.1.10:7444");
        CHECK(directShareURL("192.168.1.10", 7444, punctFixed).find("a;b=c,d") == std::string::npos);
    }

    // 6. Persisted config parsing: fresh-install default vs established install, explicit values retained,
    //    invalid values fail closed.
    {
        JsonVal absent = JsonDoc::parse("{}").root()["directNetwork"];
        DirectConfig fresh = parseDirectConfig(absent, true);
        CHECK(fresh.enabled);                        // fresh install (no settings document): Direct Network on
        CHECK(fresh.port == DirectConfig::kDefaultPort);
        CHECK(fresh.token.empty() && fresh.key.empty());
        CHECK(!fresh.hasKey());
        CHECK(fresh.credential().empty());

        DirectConfig established = parseDirectConfig(absent, false);
        CHECK(!established.enabled);                 // existing settings document without directNetwork: unchanged
        CHECK(established.port == DirectConfig::kDefaultPort);

        DirectConfig notObject = parseDirectConfig(JsonDoc::parse(R"({"directNetwork":true})").root()["directNetwork"], false);
        CHECK(!notObject.enabled);                   // corrupt value in an established install: conservative

        DirectConfig oldDisabled = parseDirectConfig(JsonDoc::parse(R"({"directNetwork":{"enabled":false,"port":7444,"token":"ABC123"}})").root()["directNetwork"], true);
        CHECK(!oldDisabled.enabled);                 // explicit old choice kept even on a "fresh" document
        CHECK(oldDisabled.token == "ABC123");
        CHECK(oldDisabled.key.empty());
        CHECK(oldDisabled.credential() == "ABC123");

        DirectConfig oldEnabled = parseDirectConfig(JsonDoc::parse(R"({"directNetwork":{"enabled":true,"port":9000,"token":"ABC123"}})").root()["directNetwork"], false);
        CHECK(oldEnabled.enabled && oldEnabled.port == 9000);

        DirectConfig legacyLong = parseDirectConfig(JsonDoc::parse(R"({"directNetwork":{"enabled":true,"port":7444,"token":"legacy-long-token-value"}})").root()["directNetwork"], false);
        CHECK(legacyLong.enabled && legacyLong.token == "legacy-long-token-value"); // legacy credential preserved
        CHECK(legacyLong.credential() == "legacy-long-token-value");

        DirectConfig badPort = parseDirectConfig(JsonDoc::parse(R"({"directNetwork":{"enabled":true,"port":7443,"token":"ABC123"}})").root()["directNetwork"], false);
        CHECK(badPort.port == DirectConfig::kDefaultPort);

        DirectConfig invalidToken = parseDirectConfig(JsonDoc::parse(R"({"directNetwork":{"enabled":true,"port":7444,"token":"broken code"}})").root()["directNetwork"], false);
        CHECK(invalidToken.enabled);
        CHECK(invalidToken.token.empty());           // fail closed: regenerated at startup

        DirectConfig fixed = parseDirectConfig(JsonDoc::parse(R"({"directNetwork":{"enabled":true,"port":7444,"token":"ABC123","key":"TailRemote_2024"}})").root()["directNetwork"], false);
        CHECK(fixed.enabled);
        CHECK(fixed.hasKey());
        CHECK(fixed.key == "TailRemote_2024");
        CHECK(fixed.credential() == "TailRemote_2024"); // the key is the credential once set
        CHECK(fixed.token == "ABC123");                  // generated code retained in storage (reset issues a new one)

        // 6-character exact and punctuation-containing fixed keys (including cookie delimiters) are readable.
        DirectConfig shortFixed = parseDirectConfig(JsonDoc::parse(R"({"directNetwork":{"enabled":true,"port":7444,"token":"ABC123","key":"ABC123"}})").root()["directNetwork"], false);
        CHECK(shortFixed.hasKey() && shortFixed.key == "ABC123");
        DirectConfig punctFixed = parseDirectConfig(JsonDoc::parse(R"({"directNetwork":{"enabled":true,"port":7444,"token":"ABC123","key":"a;b=c,d"}})").root()["directNetwork"], false);
        CHECK(punctFixed.hasKey() && punctFixed.key == "a;b=c,d");
        CHECK(directCookieValue(punctFixed) == "k1.613b623d632c64");

        // Existing 12-64 [A-Za-z0-9_-] keys (including lengths above the new 32 cap) survive upgrade reads.
        const std::string legacyKey64(64, 'A');
        const std::string legacyFixedJson =
            R"({"directNetwork":{"enabled":true,"port":7444,"token":"ABC123","key":")" + legacyKey64 + R"("}})";
        DirectConfig legacyFixed = parseDirectConfig(JsonDoc::parse(legacyFixedJson).root()["directNetwork"], false);
        CHECK(legacyFixed.hasKey());
        CHECK(legacyFixed.key == legacyKey64);
        CHECK(legacyFixed.credential() == legacyKey64);
        CHECK(!isValidDirectKey(legacyFixed.key));        // accepted on read for upgrade only
        CHECK(isValidStoredDirectKey(legacyFixed.key));
        CHECK(directCredentialMatches(legacyKey64, legacyFixed));
        CHECK(!directCredentialMatches(std::string(63, 'A') + "B", legacyFixed));

        DirectConfig invalidKey = parseDirectConfig(JsonDoc::parse(R"({"directNetwork":{"enabled":true,"port":7444,"token":"ABC123","key":"tiny"}})").root()["directNetwork"], false);
        CHECK(!invalidKey.hasKey());                  // fail closed: malformed key ignored
        CHECK(invalidKey.credential() == "ABC123");
        DirectConfig spaceKey = parseDirectConfig(JsonDoc::parse(R"({"directNetwork":{"enabled":true,"port":7444,"token":"ABC123","key":"has space"}})").root()["directNetwork"], false);
        CHECK(!spaceKey.hasKey());
        DirectConfig tooLongKey = parseDirectConfig(JsonDoc::parse(R"({"directNetwork":{"enabled":true,"port":7444,"token":"ABC123","key":"!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!!"}})").root()["directNetwork"], false);
        CHECK(!tooLongKey.hasKey());                  // 33 chars: neither new nor legacy

        DirectConfig missingEnabled = parseDirectConfig(JsonDoc::parse(R"({"directNetwork":{"port":7444,"token":"ABC123"}})").root()["directNetwork"], true);
        CHECK(!missingEnabled.enabled);               // explicit object without enabled: conservative
    }

    // 7. Status serialisation: token + links only for local callers; fixed key never emitted.
    {
        const std::vector<DirectInterface> ifaces{{"Ethernet", "192.168.1.10", "LAN \xC2\xB7 192.168.1.10"}};
        DirectConfig generated;
        generated.enabled = true;
        generated.token = "ABC123";
        auto local = MutJsonDoc::object();
        writeDirectStatus(local.root(), generated, "", true, ifaces);
        std::string localJson = local.dump();
        CHECK(localJson.find("\"token\":\"ABC123\"") != std::string::npos);
        CHECK(localJson.find("\"fixedKey\":false") != std::string::npos);
        CHECK(localJson.find("http://192.168.1.10:7444/t/ABC123") != std::string::npos);
        auto remote = MutJsonDoc::object();
        writeDirectStatus(remote.root(), generated, "", false, ifaces);
        std::string remoteJson = remote.dump();
        CHECK(remoteJson.find("ABC123") == std::string::npos);
        CHECK(remoteJson.find("shareUrl") == std::string::npos);
        CHECK(remoteJson.find("fixedKey") == std::string::npos);
        CHECK(remoteJson.find("\"enabled\":true") != std::string::npos);

        DirectConfig legacy;
        legacy.enabled = true;
        legacy.token = "legacy-long-token-value";
        auto legacyDoc = MutJsonDoc::object();
        writeDirectStatus(legacyDoc.root(), legacy, "", true, ifaces);
        CHECK(legacyDoc.dump().find("http://192.168.1.10:7444/?token=legacy-long-token-value") != std::string::npos);

        DirectConfig fixedConfig;
        fixedConfig.enabled = true;
        fixedConfig.token = "ABC123";
        fixedConfig.key = "TailRemote_2024";
        auto fixedDoc = MutJsonDoc::object();
        writeDirectStatus(fixedDoc.root(), fixedConfig, "", true, ifaces);
        std::string fixedJson = fixedDoc.dump();
        CHECK(fixedJson.find("TailRemote_2024") == std::string::npos);   // key never in status
        CHECK(fixedJson.find("\"token\"") == std::string::npos);         // not even the generated code leaks
        CHECK(fixedJson.find("\"fixedKey\":true") != std::string::npos);
        CHECK(fixedJson.find("\"shareUrl\":\"http://192.168.1.10:7444\"") != std::string::npos);
        CHECK(fixedJson.find("\"qrUrl\":\"http://192.168.1.10:7444\"") != std::string::npos);
        CHECK(fixedJson.find("/t/") == std::string::npos);
        CHECK(fixedJson.find("?token=") == std::string::npos);

        DirectConfig disabled;
        auto offDoc = directStatusDoc(disabled, "Could not bind", true);
        CHECK(offDoc.dump().find("\"enabled\":false") != std::string::npos);
        CHECK(offDoc.dump().find("Could not bind") != std::string::npos);
        CHECK(offDoc.dump().find("TailRemote_2024") == std::string::npos);
    }

    std::puts("test_direct_network: ALL PASSED");
    return 0;
}
