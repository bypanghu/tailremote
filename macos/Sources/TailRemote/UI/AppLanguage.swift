import Foundation

@MainActor
final class AppLanguage {
    static let shared = AppLanguage()
    static let didChangeNotification = Notification.Name("TailRemoteAppLanguageDidChange")

    var overrideCode: String? {
        didSet {
            guard overrideCode != oldValue else { return }
            NotificationCenter.default.post(name: Self.didChangeNotification, object: nil)
        }
    }

    static let choices: [(code: String?, name: String)] = [
        (nil, ""), ("en", "English"), ("zh-Hans", "简体中文"), ("zh-Hant", "繁體中文"),
        ("ja", "日本語"), ("ko", "한국어"), ("de", "Deutsch"), ("fr", "Français"),
        ("es", "Español"), ("pt", "Português"),
    ]
    private static let preferenceKey = "AppLanguageOverride"

    private init() {
        overrideCode = UserDefaults.standard.string(forKey: Self.preferenceKey).flatMap(Self.matchSupported)
    }

    func select(_ code: String?) {
        #if !TAILREMOTE_RELEASE_APP || TAILREMOTE_UI_TEST
        if !UITestHarness.isEnabled(CommandLine.arguments) {
            UserDefaults.standard.set(code, forKey: Self.preferenceKey)
        }
        #else
        UserDefaults.standard.set(code, forKey: Self.preferenceKey)
        #endif
        overrideCode = code
    }

    nonisolated static func resolveSystem(_ preferredLanguages: [String] = Locale.preferredLanguages) -> String {
        for raw in preferredLanguages {
            if let matched = matchSupported(raw) {
                return matched
            }
        }
        return "en"
    }

    nonisolated static func matchSupported(_ raw: String) -> String? {
        let trimmed = raw.trimmingCharacters(in: .whitespacesAndNewlines)
        guard !trimmed.isEmpty else { return nil }
        let lower = trimmed.lowercased()
        if lower.hasPrefix("zh") {
            if lower.contains("hant") || lower.contains("-tw") || lower.contains("_tw")
                || lower.contains("-hk") || lower.contains("_hk")
                || lower.contains("-mo") || lower.contains("_mo") {
                return "zh-Hant"
            }
            return "zh-Hans"
        }
        let base = lower.replacingOccurrences(of: "_", with: "-").split(separator: "-").first.map(String.init) ?? lower
        switch base {
        case "en", "ja", "ko", "de", "fr", "es", "pt":
            return base
        default:
            return nil
        }
    }

    var resolvedCode: String {
        overrideCode ?? Self.resolveSystem()
    }

    func t(_ key: String, _ args: [String: String] = [:]) -> String {
        let code = resolvedCode
        let raw = Self.strings[code]?[key] ?? Self.strings["en"]?[key] ?? key
        guard !args.isEmpty else { return raw }
        var out = raw
        for (k, v) in args {
            out = out.replacingOccurrences(of: "{\(k)}", with: v)
        }
        return out
    }

    func relativeTime(from date: Date, now: Date = Date()) -> String {
        let elapsed = max(0, Int(now.timeIntervalSince(date)))
        if elapsed < 60 { return t("time.justNow") }
        if elapsed < 3600 { return t("time.minAgo", ["n": "\(elapsed / 60)"]) }
        if elapsed < 86400 { return t("time.hourAgo", ["n": "\(elapsed / 3600)"]) }
        return t("time.dayAgo", ["n": "\(elapsed / 86400)"])
    }

    static func t(_ key: String, _ args: [String: String] = [:]) -> String {
        shared.t(key, args)
    }
}
