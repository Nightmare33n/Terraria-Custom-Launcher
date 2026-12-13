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
};
