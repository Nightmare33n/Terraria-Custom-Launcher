// Tabla de textos: { clave, espanol, ingles, japones }. Incluida solo por Strings.cpp.
// Para agregar un texto: una linea nueva aqui con los tres idiomas (la prueba i18n_complete lo exige).

struct StringDef {
    const char* key;
    const wchar_t* es;
    const wchar_t* en;
    const wchar_t* ja;
};

static const StringDef kStrings[] = {
    // General
    {"app.title", L"Terraria Custom Launcher", L"Terraria Custom Launcher", L"Terraria Custom Launcher"},
    {"test.format", L"{0} tiene {1}", L"{0} has {1}", L"{0} は {1}"},
    {"common.cancel", L"Cancelar", L"Cancel", L"キャンセル"},
    {"common.save", L"Guardar", L"Save", L"保存"},
    {"common.ok", L"Entendido", L"OK", L"OK"},
    {"common.close", L"Cerrar", L"Close", L"閉じる"},

    // Navegacion
    {"nav.server", L"Servidor", L"Server", L"サーバー"},
    {"nav.modpacks", L"Modpacks", L"Modpacks", L"Modパック"},
    {"nav.settings", L"Ajustes", L"Settings", L"設定"},

    // Ajustes
    {"settings.title", L"Ajustes", L"Settings", L"設定"},
    {"settings.appearance", L"Apariencia", L"Appearance", L"外観"},
    {"settings.theme", L"Tema", L"Theme", L"テーマ"},
    {"settings.theme.system", L"Sistema", L"System", L"システム"},
    {"settings.theme.light", L"Claro", L"Light", L"ライト"},
    {"settings.theme.dark", L"Oscuro", L"Dark", L"ダーク"},
    {"settings.theme.oled", L"OLED (negro puro)", L"OLED (pure black)", L"OLED（純黒）"},
    {"settings.language", L"Idioma", L"Language", L"言語"},
    {"settings.language.system", L"Idioma de Windows", L"Windows language", L"Windowsの言語"},

    // Mundos y personajes
    {"world.size.small", L"Pequeño", L"Small", L"小"},
    {"world.size.medium", L"Mediano", L"Medium", L"中"},
    {"world.size.large", L"Grande", L"Large", L"大"},
    {"world.mode.0", L"Clásico", L"Classic", L"クラシック"},
    {"world.mode.1", L"Experto", L"Expert", L"エキスパート"},
    {"world.mode.2", L"Maestro", L"Master", L"マスター"},
    {"world.mode.3", L"Viaje", L"Journey", L"ジャーニー"},
    {"world.hardmode", L"Hardmode", L"Hardmode", L"ハードモード"},
    {"world.corruption", L"Corrupción", L"Corruption", L"不浄"},
    {"world.crimson", L"Carmesí", L"Crimson", L"クリムゾン"},
    {"world.modified", L"Modificado: {0}", L"Modified: {0}", L"更新: {0}"},
    {"player.diff.0", L"Softcore", L"Softcore", L"ソフトコア"},
    {"player.diff.1", L"Mediumcore", L"Mediumcore", L"ミディアムコア"},
    {"player.diff.2", L"Hardcore", L"Hardcore", L"ハードコア"},
    {"player.diff.3", L"Viaje", L"Journey", L"ジャーニー"},
    {"player.hours", L"{0} h jugadas", L"{0} h played", L"{0} 時間プレイ"},
};
