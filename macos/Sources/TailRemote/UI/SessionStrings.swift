extension AppLanguage {
    /// Local session UI: the Allow / Reject approval prompt and the active-sessions panel.
    enum SessionText: Int {
        case approvalTitle, approvalMessage, approvalFrom, approvalHint, approvalTimeout, approvalReject, approvalAllow
        case sessionsTitle, sessionsCountOne, sessionsCountMany, sessionsModeView, sessionsModeControl
        case sessionsSince, sessionsDuration, sessionsMore, approvalExpired
        case sessionsCollapse, sessionsExpand
    }

    func sessionText(_ key: SessionText, _ args: [String: String] = [:]) -> String {
        let english = Self.sessionStrings["en"]!
        let table = Self.sessionStrings[resolvedCode] ?? english
        // A translation table that is short for its key falls back to English instead of trapping.
        var out = table.indices.contains(key.rawValue) ? table[key.rawValue] : english[key.rawValue]
        for (name, value) in args {
            out = out.replacingOccurrences(of: "{\(name)}", with: value)
        }
        return out
    }

    /// Number of entries every language table must provide (checked by tests).
    static let sessionTextCount = 18

    private static let sessionStrings: [String: [String]] = [
        "en": ["Remote session request", "A device is asking to view or control this Mac.", "From", "Only allow if you recognize this address.", "Expires in {n}s", "Reject", "Allow", "Active sessions", "{count} active session", "{count} active sessions", "Viewing", "Controlling", "Since {time}", "Connected for {duration}", "+{count} more", "Request expired", "Collapse", "Expand"],
        "zh-Hans": ["远程会话请求", "一台设备请求查看或控制此 Mac。", "来自", "仅在确认该地址可信时允许。", "{n} 秒后过期", "拒绝", "允许", "活动会话", "{count} 个活动会话", "{count} 个活动会话", "仅查看", "正在控制", "开始于 {time}", "已连接 {duration}", "还有 {count} 个", "请求已超时", "收起", "展开"],
        "zh-Hant": ["遠端工作階段請求", "裝置請求檢視或控制此 Mac。", "來自", "僅在確認該位址可信時允許。", "{n} 秒後逾時", "拒絕", "允許", "使用中的工作階段", "{count} 個使用中的工作階段", "{count} 個使用中的工作階段", "僅檢視", "正在控制", "開始於 {time}", "已連線 {duration}", "還有 {count} 個", "請求已逾時", "收合", "展開"],
        "ja": ["リモートセッションの要求", "デバイスがこの Mac の表示または操作を求めています。", "接続元", "心当たりのあるアドレスの場合のみ許可してください。", "{n} 秒後に期限切れになります", "拒否", "許可", "アクティブなセッション", "{count} 件のアクティブなセッション", "{count} 件のアクティブなセッション", "表示のみ", "操作中", "{time} から", "接続時間 {duration}", "他 {count} 件", "リクエストは期限切れになりました", "折りたたむ", "展開"],
        "ko": ["원격 세션 요청", "기기에서 이 Mac을 보거나 제어하려고 합니다.", "보낸 곳", "주소를 신뢰할 수 있는 경우에만 허용하세요.", "{n}초 후 만료됩니다", "거부", "허용", "활성 세션", "활성 세션 {count}개", "활성 세션 {count}개", "보기 전용", "제어 중", "{time}부터", "연결 {duration}", "외 {count}개", "요청이 만료되었습니다", "접기", "펼치기"],
        "de": ["Anfrage für Fernsitzung", "Ein Gerät möchte diesen Mac ansehen oder steuern.", "Von", "Nur erlauben, wenn du diese Adresse kennst.", "Läuft in {n} s ab", "Ablehnen", "Erlauben", "Aktive Sitzungen", "{count} aktive Sitzung", "{count} aktive Sitzungen", "Nur Anzeige", "Steuerung", "Seit {time}", "Verbunden seit {duration}", "+{count} weitere", "Anfrage abgelaufen", "Einklappen", "Ausklappen"],
        "fr": ["Demande de session distante", "Un appareil demande à voir ou contrôler ce Mac.", "Depuis", "N’autorisez que si vous reconnaissez cette adresse.", "Expire dans {n} s", "Refuser", "Autoriser", "Sessions actives", "{count} session active", "{count} sessions actives", "Observation", "Contrôle", "Depuis {time}", "Connecté depuis {duration}", "+{count} autres", "Demande expirée", "Réduire", "Développer"],
        "es": ["Solicitud de sesión remota", "Un dispositivo solicita ver o controlar este Mac.", "Desde", "Permite solo si reconoces esta dirección.", "Caduca en {n} s", "Rechazar", "Permitir", "Sesiones activas", "{count} sesión activa", "{count} sesiones activas", "Solo vista", "Controlando", "Desde {time}", "Conectado durante {duration}", "+{count} más", "Solicitud expirada", "Contraer", "Expandir"],
        "pt": ["Solicitação de sessão remota", "Um dispositivo pede para ver ou controlar este Mac.", "De", "Permita somente se reconhecer este endereço.", "Expira em {n} s", "Recusar", "Permitir", "Sessões ativas", "{count} sessão ativa", "{count} sessões ativas", "Somente visualização", "Controlando", "Desde {time}", "Conectado há {duration}", "+{count} mais", "Solicitação expirada", "Recolher", "Expandir"],
    ]
}
