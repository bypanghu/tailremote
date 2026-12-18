extension AppLanguage {
    enum SettingsText: Int {
        case title, language, system, key, generated, fixed, hint, save, reset, saved, failed
    }

    func settingsText(_ key: SettingsText) -> String {
        let table = Self.settingsStrings[resolvedCode] ?? Self.settingsStrings["en"]!
        return table[key.rawValue]
    }

    private static let settingsStrings: [String: [String]] = [
        "en": ["Settings", "Interface language", "Follow System", "Fixed access key", "Using a generated access code.", "Using a fixed key. Enter it in the browser to connect.", "Use 12–64 letters, digits, hyphens or underscores. Changing the key disconnects LAN viewers.", "Save Key", "Use Generated Code", "Access settings saved.", "Could not save access settings."],
        "zh-Hans": ["设置", "界面语言", "跟随系统", "固定访问密钥", "正在使用自动生成的访问码。", "正在使用固定密钥。连接时请在浏览器中输入。", "请输入 12–64 个英文字母、数字、连字符或下划线。更换密钥会断开内网连接。", "保存密钥", "改用自动访问码", "访问设置已保存。", "无法保存访问设置。"],
        "zh-Hant": ["設定", "介面語言", "跟隨系統", "固定存取金鑰", "目前使用自動產生的存取碼。", "目前使用固定金鑰。連線時請在瀏覽器中輸入。", "請輸入 12–64 個英文字母、數字、連字號或底線。更換金鑰會中斷區域網路連線。", "儲存金鑰", "改用自動存取碼", "存取設定已儲存。", "無法儲存存取設定。"],
        "ja": ["設定", "表示言語", "システム設定に従う", "固定アクセスキー", "自動生成されたアクセスコードを使用中です。", "固定キーを使用中です。接続時にブラウザーで入力してください。", "半角英数字、ハイフン、アンダースコアを 12〜64 文字入力してください。変更すると LAN 接続が切断されます。", "キーを保存", "自動生成コードを使う", "アクセス設定を保存しました。", "アクセス設定を保存できませんでした。"],
        "ko": ["설정", "인터페이스 언어", "시스템 설정 따르기", "고정 액세스 키", "자동 생성된 액세스 코드를 사용 중입니다.", "고정 키를 사용 중입니다. 연결하려면 브라우저에서 입력하세요.", "영문, 숫자, 하이픈 또는 밑줄 12~64자를 입력하세요. 키를 변경하면 LAN 연결이 끊깁니다.", "키 저장", "자동 생성 코드 사용", "액세스 설정을 저장했습니다.", "액세스 설정을 저장할 수 없습니다."],
        "de": ["Einstellungen", "Oberflächensprache", "Systemsprache verwenden", "Fester Zugangsschlüssel", "Ein generierter Zugangscode ist aktiv.", "Ein fester Schlüssel ist aktiv. Gib ihn zum Verbinden im Browser ein.", "12–64 Zeichen: A–Z, a–z, Ziffern, Bindestriche oder Unterstriche. Eine Änderung trennt LAN-Verbindungen.", "Schlüssel speichern", "Code generieren", "Zugangseinstellungen gespeichert.", "Zugangseinstellungen konnten nicht gespeichert werden."],
        "fr": ["Réglages", "Langue de l’interface", "Utiliser la langue du système", "Clé d’accès fixe", "Un code d’accès généré est utilisé.", "Une clé fixe est utilisée. Saisissez-la dans le navigateur pour vous connecter.", "Utilisez 12 à 64 lettres ASCII, chiffres, tirets ou tirets bas. Modifier la clé coupe les connexions locales.", "Enregistrer la clé", "Générer un code", "Réglages d’accès enregistrés.", "Impossible d’enregistrer les réglages d’accès."],
        "es": ["Ajustes", "Idioma de la interfaz", "Usar el idioma del sistema", "Clave de acceso fija", "Se usa un código de acceso generado.", "Se usa una clave fija. Escríbela en el navegador para conectarte.", "Usa de 12 a 64 letras ASCII, dígitos, guiones o guiones bajos. Cambiar la clave desconecta los visores de la red local.", "Guardar clave", "Generar un código", "Ajustes de acceso guardados.", "No se pudieron guardar los ajustes de acceso."],
        "pt": ["Configurações", "Idioma da interface", "Usar o idioma do sistema", "Chave de acesso fixa", "Um código de acesso gerado está em uso.", "Uma chave fixa está em uso. Digite-a no navegador para conectar.", "Use de 12 a 64 letras ASCII, números, hífens ou sublinhados. Alterar a chave encerra as conexões locais.", "Salvar chave", "Gerar um código", "Configurações de acesso salvas.", "Não foi possível salvar as configurações de acesso."],
    ]
}
