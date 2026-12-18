extension AppLanguage {
    enum SettingsText: Int {
        case title, language, system, key, generated, fixed, hint, save, pending, saved, failed
    }

    func settingsText(_ key: SettingsText) -> String {
        let table = Self.settingsStrings[resolvedCode] ?? Self.settingsStrings["en"]!
        return table[key.rawValue]
    }

    private static let settingsStrings: [String: [String]] = [
        "en": ["Settings", "Interface language", "Follow System", "Fixed access key", "Using a generated access code.", "Using a fixed key. Enter it in the browser to connect.", "Use 6–32 letters, digits or symbols (e.g. @, #, !), without spaces. Changing the key disconnects LAN viewers.", "Save Key", "The random code stays active until you save a key.", "Access settings saved.", "Could not save access settings."],
        "zh-Hans": ["设置", "界面语言", "跟随系统", "固定访问密钥", "正在使用自动生成的访问码。", "正在使用固定密钥。连接时请在浏览器中输入。", "输入 6–32 个英文字母、数字或符号（如 @、#、!），不含空格。更换密钥会断开内网连接。", "保存密钥", "保存前仍使用随机访问码。", "访问设置已保存。", "无法保存访问设置。"],
        "zh-Hant": ["設定", "介面語言", "跟隨系統", "固定存取金鑰", "目前使用自動產生的存取碼。", "目前使用固定金鑰。連線時請在瀏覽器中輸入。", "輸入 6–32 個英文字母、數字或符號（如 @、#、!），不含空格。更換金鑰會中斷區域網路連線。", "儲存金鑰", "儲存前仍使用隨機存取碼。", "存取設定已儲存。", "無法儲存存取設定。"],
        "ja": ["設定", "表示言語", "システム設定に従う", "固定アクセスキー", "自動生成されたアクセスコードを使用中です。", "固定キーを使用中です。接続時にブラウザーで入力してください。", "空白を含まない半角英数字・記号（@、#、! など）を 6〜32 文字入力してください。変更すると LAN 接続が切断されます。", "キーを保存", "保存するまではランダムなコードが有効です。", "アクセス設定を保存しました。", "アクセス設定を保存できませんでした。"],
        "ko": ["설정", "인터페이스 언어", "시스템 설정 따르기", "고정 액세스 키", "자동 생성된 액세스 코드를 사용 중입니다.", "고정 키를 사용 중입니다. 연결하려면 브라우저에서 입력하세요.", "공백 없이 영문, 숫자 또는 기호(@, #, ! 등) 6~32자를 입력하세요. 변경하면 LAN 연결이 끊깁니다.", "키 저장", "저장하기 전까지는 무작위 코드가 유지됩니다.", "액세스 설정을 저장했습니다.", "액세스 설정을 저장할 수 없습니다."],
        "de": ["Einstellungen", "Oberflächensprache", "Systemsprache verwenden", "Fester Zugangsschlüssel", "Ein generierter Zugangscode ist aktiv.", "Ein fester Schlüssel ist aktiv. Gib ihn zum Verbinden im Browser ein.", "6–32 Buchstaben, Ziffern oder Symbole (z. B. @, #, !), ohne Leerzeichen. Änderungen trennen LAN-Verbindungen.", "Schlüssel speichern", "Bis zum Speichern bleibt der Zufallscode aktiv.", "Zugangseinstellungen gespeichert.", "Zugangseinstellungen konnten nicht gespeichert werden."],
        "fr": ["Réglages", "Langue de l’interface", "Utiliser la langue du système", "Clé d’accès fixe", "Un code d’accès généré est utilisé.", "Une clé fixe est utilisée. Saisissez-la dans le navigateur pour vous connecter.", "Utilisez 6 à 32 lettres ASCII, chiffres ou symboles (@, #, !), sans espaces. Toute modification coupe les connexions locales.", "Enregistrer la clé", "Le code aléatoire reste actif jusqu’à l’enregistrement.", "Réglages d’accès enregistrés.", "Impossible d’enregistrer les réglages d’accès."],
        "es": ["Ajustes", "Idioma de la interfaz", "Usar el idioma del sistema", "Clave de acceso fija", "Se usa un código de acceso generado.", "Se usa una clave fija. Escríbela en el navegador para conectarte.", "Usa de 6 a 32 letras ASCII, dígitos o símbolos (@, #, !), sin espacios. Cambiar la clave desconecta las sesiones locales.", "Guardar clave", "El código aleatorio sigue activo hasta que guardes la clave.", "Ajustes de acceso guardados.", "No se pudieron guardar los ajustes de acceso."],
        "pt": ["Configurações", "Idioma da interface", "Usar o idioma do sistema", "Chave de acesso fixa", "Um código de acesso gerado está em uso.", "Uma chave fixa está em uso. Digite-a no navegador para conectar.", "Use de 6 a 32 letras ASCII, números ou símbolos (@, #, !), sem espaços. Alterar a chave encerra as conexões locais.", "Salvar chave", "O código aleatório continua ativo até salvar a chave.", "Configurações de acesso salvas.", "Não foi possível salvar as configurações de acesso."],
    ]
}
