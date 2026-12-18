#include "I18n.h"

#include <cstdio>
#include <cstdlib>
#include <string>
#include <string_view>

using namespace tv::i18n;

static int g_checks = 0;

#define CHECK(cond)                                                                      \
    do {                                                                                 \
        ++g_checks;                                                                      \
        if (!(cond)) {                                                                   \
            std::fprintf(stderr, "FAIL %s:%d: %s\n", __FILE__, __LINE__, #cond);         \
            std::exit(1);                                                                \
        }                                                                                \
    } while (0)

static void testAllLocalesAndKeys() {
    constexpr const char* kLocales[] = {
        "en", "zh-Hans", "zh-Hant", "ja", "ko", "de", "fr", "es", "pt"
    };
    const size_t keyCount = static_cast<size_t>(Key::Count);
    const size_t localizedCount = static_cast<size_t>(Key::DirectStatusNoInterface);

    for (const char* lang : kLocales) {
        CHECK(isSupportedLanguage(lang));
        for (size_t k = 0; k < keyCount; ++k) {
            const Key key = static_cast<Key>(k);
            const std::wstring val = tr(lang, key);
            CHECK(!val.empty());
            const std::string utf8 = toUtf8(val);
            CHECK(!utf8.empty());
            CHECK(toWide(utf8) == val);

            if (k >= localizedCount && std::string_view(lang) != "en") {
                CHECK(val == tr("en", key));
            }
        }
    }

    CHECK(toUtf8(tr("en", Key::AppTitle)) == "TailRemote");
    CHECK(toUtf8(tr("en", Key::DirectPortHint)) == "1024\xE2\x80\x93" "65535 (excluding 7443 and 17581)");
    CHECK(toUtf8(tr("en", Key::AiTailscaleFailed)) == "Tailscale connection hit an unexpected issue.");
    CHECK(toUtf8(tr("zh-Hans", Key::BtnCopyLink)) == "\xE5\xA4\x8D\xE5\x88\xB6\xE9\x93\xBE\xE6\x8E\xA5");
    CHECK(toUtf8(tr("zh-Hant", Key::BtnCopyLink)) == "\xE8\xA4\x87\xE8\xA3\xBD\xE9\x80\xA3\xE7\xB5\x90");
    CHECK(toUtf8(tr("ja", Key::TrayQuit)) == "\xE7\xB5\x82\xE4\xBA\x86");
    CHECK(toUtf8(tr("ko", Key::TrayQuit)) == "\xEC\xA2\x85\xEB\xA3\x8C");
    CHECK(toUtf8(tr("de", Key::TrayQuit)) == "Beenden");
    CHECK(toUtf8(tr("fr", Key::TrayQuit)) == "Quitter");
    CHECK(toUtf8(tr("es", Key::TrayQuit)) == "Salir");
    CHECK(toUtf8(tr("pt", Key::TimeDayAgoFmt)) == "h\xC3\xA1 {n} d");

    // Remote session security strings are localized in every table; technical errors fall back to English.
    CHECK(toUtf8(tr("en", Key::ApprovalAllowBtn)) == "Allow");
    CHECK(toUtf8(tr("en", Key::SessionsModeView)) == "View only");
    CHECK(toUtf8(tr("zh-Hans", Key::ApprovalDenyBtn)) == "\xE6\x8B\x92\xE7\xBB\x9D");
    CHECK(toUtf8(tr("ja", Key::SettingsSecurityLabel)) == "\xE3\x82\xBB\xE3\x82\xAD\xE3\x83\xA5\xE3\x83\xAA\xE3\x83\x86\xE3\x82\xA3");
    CHECK(toUtf8(tr("de", Key::SecurityConfirmLabel)) == "Verbindungen best\xC3\xA4tigen");
    CHECK(toUtf8(tr("fr", Key::ErrSaveSecurity)) == toUtf8(tr("en", Key::ErrSaveSecurity)));
    CHECK(tr("ko", Key::SecurityLockLabel) != tr("en", Key::SecurityLockLabel));
    CHECK(toUtf8(format(tr("en", Key::ApprovalExpiresFmt), L"{n}", L"12")) == "Expires in 12 s");

    CHECK(tr("en", Key::Count).empty());
    CHECK(tr("zh-Hans", Key::Count).empty());
    CHECK(tr("pt", static_cast<Key>(9999)).empty());
    CHECK(tr("unknown-locale", Key::AppTitle) == tr("en", Key::AppTitle));
    CHECK(tr("", Key::AppTitle) == tr("en", Key::AppTitle));
    CHECK(tr("system", Key::AppTitle) == tr("en", Key::AppTitle));
}

static void testPreferencesAndFormat() {
    CHECK(allOptions().size() == 10);
    CHECK(!isSupportedLanguage("system"));
    CHECK(!isSupportedLanguage("xx"));
    CHECK(normalizePreference("") == "system");
    CHECK(normalizePreference("SYSTEM") == "system");
    CHECK(normalizePreference("zh-TW") == "zh-Hant");
    CHECK(normalizePreference("zh_hk") == "zh-Hant");
    CHECK(normalizePreference("zh-CN") == "zh-Hans");
    CHECK(normalizePreference("ja-JP") == "ja");
    CHECK(normalizePreference("ko-KR") == "ko");
    CHECK(normalizePreference("de-DE") == "de");
    CHECK(normalizePreference("fr-FR") == "fr");
    CHECK(normalizePreference("es-MX") == "es");
    CHECK(normalizePreference("pt-BR") == "pt");
    CHECK(normalizePreference("en-US") == "en");
    CHECK(normalizePreference("xx-YY") == "system");
    CHECK(resolveLanguage("ja-JP") == "ja");

    const std::wstring formatted = format(tr("en", Key::StatusConnectedFmt), L"{n}", L"3");
    CHECK(toUtf8(formatted) == "3 connected");
}

static void testLanguageLabels() {
    // Follow System is localised; concrete languages always show their native name regardless of UI language.
    CHECK(toUtf8(languageLabel("en", "system")) == "Follow System");
    CHECK(toUtf8(languageLabel("zh-Hans", "system")) == "\xE8\xB7\x9F\xE9\x9A\x8F\xE7\xB3\xBB\xE7\xBB\x9F");
    CHECK(languageLabel("de", "en") == L"English");
    CHECK(languageLabel("ja", "zh-Hant") == L"\x7E41\x9AD4\x4E2D\x6587");
    CHECK(languageLabel("pt", "ko") == L"\xD55C\xAD6D\xC5B4");
    // Unknown / empty preferences resolve to Follow System; every selector option has a label.
    CHECK(languageLabel("fr", "") == languageLabel("fr", "system"));
    CHECK(languageLabel("fr", "xx-YY") == languageLabel("fr", "system"));
    for (const auto& opt : allOptions()) {
        if (std::string_view(opt.code) != "system") CHECK(isSupportedLanguage(opt.code));
        CHECK(!languageLabel("en", opt.code).empty());
    }
    // Settings dialog strings exist in every table (the generic loop above already checks non-empty); spot-check.
    CHECK(toUtf8(tr("en", Key::DirectKeyInvalid)) == "Key must be 6\xE2\x80\x93" "32 printable ASCII characters without spaces.");
    CHECK(toUtf8(tr("en", Key::DirectKeySwitchLabel)) == "Fixed key");
    CHECK(toUtf8(tr("en", Key::DirectKeyStatusDraft)) == "Enter and save a key to switch.");
    CHECK(toUtf8(tr("en", Key::DirectKeyHint)) ==
          "6\xE2\x80\x93" "32 printable ASCII characters without spaces (case-sensitive). Viewers type it instead of opening a code link.");
    CHECK(toUtf8(tr("en", Key::SettingsTitle)) == "Settings");
    CHECK(toUtf8(tr("zh-Hans", Key::SettingsTitle)) == "\xE8\xAE\xBE\xE7\xBD\xAE");
    CHECK(toUtf8(tr("ja", Key::SettingsDoneBtn)) == "\xE5\xAE\x8C\xE4\xBA\x86");
    CHECK(tr("de", Key::DirectKeySaveFailedFmt) == tr("en", Key::DirectKeySaveFailedFmt)); // English-only fallback
    CHECK(toUtf8(format(tr("en", Key::DirectKeySaveFailedFmt), L"{error}", L"disk full")) ==
          "Could not save the Direct Network key: disk full");
}

int main() {
    testAllLocalesAndKeys();
    testPreferencesAndFormat();
    testLanguageLabels();
    std::printf("test_i18n: %d checks passed\n", g_checks);
    return 0;
}
