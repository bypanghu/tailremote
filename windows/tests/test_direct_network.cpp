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

    // 3. Fixed key spec: 12-64 ASCII letters / digits / '_' / '-', case-sensitive
    CHECK(!isValidDirectKey(""));
    CHECK(!isValidDirectKey("short"));                                   // 5
    CHECK(!isValidDirectKey("abcdefghijk"));                             // 11
    CHECK(isValidDirectKey("abcdefghijkl"));                             // 12
    CHECK(isValidDirectKey("TailRemote_2024-x64"));
    CHECK(isValidDirectKey("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdef"));         // 32
    CHECK(isValidDirectKey("AAAAAAAAAABBBBBBBBCCCCCCCCDDDDDDDDEEEEEEEEFFFF")); // exactly 64
    CHECK(!isValidDirectKey("AAAAAAAAAABBBBBBBBCCCCCCCCDDDDDDDDEEEEEEEEFFFFF")); // 65
    CHECK(!isValidDirectKey("has space in the key value!!"));
    CHECK(isValidDirectKey("lower-case-key"));                           // 15 chars, '-' is allowed
    CHECK(isValidDirectKey("under_score_key_9"));
    CHECK(!isValidDirectKey("key.with.dots.and.more"));
    CHECK(!isValidDirectKey("key/with/slashes/ok"));
    CHECK(!isValidDirectKey("key=with=equals=sign"));
    CHECK(!isValidDirectKey("trailing space          x "));
    CHECK(!isValidDirectKey(std::string("unicode\xE2\x80\x93dash-key-value", 24)));
    CHECK(!isValidDirectKey(std::string("nul\0byte-in-key-value", 22)));

    // Case-sensitive: a valid key is still a valid key regardless of case, but distinct strings stay distinct.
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

        DirectConfig invalidKey = parseDirectConfig(JsonDoc::parse(R"({"directNetwork":{"enabled":true,"port":7444,"token":"ABC123","key":"too-short"}})").root()["directNetwork"], false);
        CHECK(!invalidKey.hasKey());                  // fail closed: malformed key ignored
        CHECK(invalidKey.credential() == "ABC123");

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
