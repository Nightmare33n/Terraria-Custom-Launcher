#include "corepch.h"
#include <netfw.h>
#include "Strings.h"
#include "Core.h"
#include "SteamLocate.h"
#include "Memory.h"

#include <algorithm>
#include <chrono>
#include <fstream>
#include <iterator>
#include <mutex>

using namespace std::chrono_literals;

// ---------------------------------------------------------------- utilidades

static std::string toUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}

static std::wstring fromUtf8(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
    return w;
}

std::wstring lower(std::wstring s) {
    std::transform(s.begin(), s.end(), s.begin(), ::towlower);
    return s;
}

std::wstring trim(const std::wstring& s) {
    size_t a = s.find_first_not_of(L" \t\r\n");
    if (a == std::wstring::npos) return {};
    size_t b = s.find_last_not_of(L" \t\r\n");
    return s.substr(a, b - a + 1);
}

std::string readFile(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
}

bool writeFile(const fs::path& p, const std::string& data) {
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    f.write(data.data(), (std::streamsize)data.size());
    return (bool)f;
}

static std::wstring timestamp() {
    SYSTEMTIME t;
    GetLocalTime(&t);
    wchar_t buf[32];
    swprintf(buf, 32, L"%04d-%02d-%02d_%02d-%02d-%02d", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    return buf;
}

std::wstring fileDate(const fs::path& p) {
    WIN32_FILE_ATTRIBUTE_DATA d;
    if (!GetFileAttributesExW(p.c_str(), GetFileExInfoStandard, &d)) return L"?";
    FILETIME local;
    SYSTEMTIME t;
    FileTimeToLocalFileTime(&d.ftLastWriteTime, &local);
    FileTimeToSystemTime(&local, &t);
    wchar_t buf[32];
    swprintf(buf, 32, L"%02d/%02d/%04d %02d:%02d", t.wDay, t.wMonth, t.wYear, t.wHour, t.wMinute);
    return buf;
}

static std::mutex g_logMutex;
static LogFn g_logger;

void setLogger(LogFn fn) {
    std::lock_guard<std::mutex> lock(g_logMutex);
    g_logger = std::move(fn);
}

void logInfo(const std::wstring& text) {
    std::lock_guard<std::mutex> lock(g_logMutex);
    if (g_logger) g_logger(text);
}

// ---------------------------------------------------------------- rutas y configuracion

static fs::path exeDir() {
    wchar_t buf[MAX_PATH];
    GetModuleFileNameW(nullptr, buf, MAX_PATH);
    return fs::path(buf).parent_path();
}

fs::path configPath() {
    // Comparte el servidor.ini con la version de consola (carpeta de arriba) si existe.
    fs::path shared = exeDir().parent_path() / L"servidor.ini";
    std::error_code ec;
    if (fs::exists(shared, ec)) return shared;
    return exeDir() / L"servidor.ini";
}

std::string serializeConfig(const Config& c) {
    std::string s;
    auto line = [&](const char* k, const std::wstring& v) { s += std::string(k) + "=" + toUtf8(v) + "\n"; };
    line("tml_path", c.tmlPath);
    line("puerto", std::to_wstring(c.port));
    line("max_jugadores", std::to_wstring(c.maxPlayers));
    line("contrasena", c.password);
    line("conexion", c.connection);
    // La version de consola (TerrariaServerManager.exe) solo entiende lobby_steam.
    line("lobby_steam", c.connection == L"ip" ? L"off" : c.connection == L"steam-private" ? L"private" : L"friends");
    line("prioridad_alta", c.highPriority ? L"1" : L"0");
    line("autoguardado_minutos", std::to_wstring(c.autosaveMinutes));
    line("respaldos_a_guardar", std::to_wstring(c.keepBackups));
    line("ultimo_mundo", c.lastWorld);
    line("tema", c.theme);
    line("idioma", c.language);
    line("buscar_actualizaciones", c.checkUpdates ? L"1" : L"0");
    line("ddns_activo", c.ddnsEnabled ? L"1" : L"0");
    line("ddns_dominio", c.ddnsDomain);
    line("ddns_token", c.ddnsTokenStored);  // cifrado con DPAPI
    line("ram_limite_gb", std::to_wstring(c.ramLimitGB));
    line("ram_modo", c.ramMode);
    return s;
}

void saveConfig(const Config& c) { writeFile(configPath(), serializeConfig(c)); }

void updateConfig(const std::function<void(Config&)>& change) {
    Config c = loadConfig();
    change(c);
    saveConfig(c);
}

Config parseConfig(const std::string& text) {
    Config c;
    bool sawConnection = false;
    std::wstring legacyLobby;
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t nl = text.find('\n', pos);
        std::string raw = text.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
        pos = nl == std::string::npos ? text.size() + 1 : nl + 1;
        if (!raw.empty() && raw.back() == '\r') raw.pop_back();
        size_t eq = raw.find('=');
        if (eq == std::string::npos || raw[0] == '#') continue;
        std::string k = raw.substr(0, eq);
        std::wstring v = fromUtf8(raw.substr(eq + 1));
        auto num = [&](int def) {
            try { return std::stoi(v); } catch (...) { return def; }
        };
        if (k == "tml_path") c.tmlPath = v;
        else if (k == "puerto") c.port = num(c.port);
        else if (k == "max_jugadores") c.maxPlayers = num(c.maxPlayers);
        else if (k == "contrasena") c.password = v;
        else if (k == "conexion") { c.connection = v; sawConnection = true; }
        else if (k == "lobby_steam") legacyLobby = v;  // version anterior
        else if (k == "prioridad_alta") c.highPriority = v != L"0";
        else if (k == "autoguardado_minutos") c.autosaveMinutes = num(c.autosaveMinutes);
        else if (k == "respaldos_a_guardar") c.keepBackups = num(c.keepBackups);
        else if (k == "ultimo_mundo") c.lastWorld = v;
        else if (k == "tema") c.theme = v;
        else if (k == "idioma") c.language = v;
        else if (k == "buscar_actualizaciones") c.checkUpdates = v != L"0";
        else if (k == "ddns_activo") c.ddnsEnabled = v == L"1";
        else if (k == "ddns_dominio") c.ddnsDomain = v;
        else if (k == "ddns_token") c.ddnsTokenStored = v;
        else if (k == "ram_limite_gb") c.ramLimitGB = std::max(0, num(0));
        else if (k == "ram_modo") c.ramMode = v;
    }
    if (c.theme != L"light" && c.theme != L"dark" && c.theme != L"oled") c.theme = L"system";
    if (c.language != L"es" && c.language != L"en" && c.language != L"ja") c.language.clear();
    if (!sawConnection && !legacyLobby.empty())
        c.connection = legacyLobby == L"off" ? L"ip" : legacyLobby == L"private" ? L"steam-private" : L"steam-friends";
    if (c.connection != L"steam-friends" && c.connection != L"steam-private" && c.connection != L"ip")
        c.connection = L"steam-friends";
    return c;
}

bool resolveTmlPath(Config& cfg) {
    std::error_code ec;
    if (fs::is_regular_file(fs::path(cfg.tmlPath) / L"tModLoader.dll", ec)) return false;
    auto found = findTModLoaderInstall();
    if (!found) return false;
    cfg.tmlPath = found->wstring();
    return true;
}

Config loadConfig() {
    std::error_code ec;
    if (!fs::exists(configPath(), ec)) {
        Config c;
        resolveTmlPath(c);
        saveConfig(c);
        return c;
    }
    Config c = parseConfig(readFile(configPath()));
    // tModLoader en otra biblioteca/disco (o movido): se busca y se guarda la ruta encontrada.
    if (resolveTmlPath(c)) saveConfig(c);
    return c;
}

fs::path worldsDir() {
    PWSTR docs = nullptr;
    fs::path p;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Documents, 0, nullptr, &docs))) p = docs;
    CoTaskMemFree(docs);
    return p / L"My Games" / L"Terraria" / L"tModLoader" / L"Worlds";
}

fs::path backupsDir() { return worldsDir() / L"Respaldos"; }
fs::path enabledJsonPath(const std::optional<fs::path>& saveDir) {
    return (saveDir ? *saveDir : worldsDir().parent_path()) / L"Mods" / L"enabled.json";
}

bool restoreEnabledIfChanged(const fs::path& enabledJson, std::string& before) {
    if (before.empty()) return false;
    std::string snap = std::move(before);
    before.clear();
    if (readFile(enabledJson) == snap) return false;
    return writeFile(enabledJson, snap);
}

std::vector<fs::path> listWorlds() { return listWorldsIn(worldsDir()); }

std::vector<fs::path> listWorldsIn(const fs::path& dir) {
    std::vector<fs::path> worlds;
    std::error_code ec;
    for (auto& e : fs::directory_iterator(dir, ec))
        if (e.is_regular_file() && lower(e.path().extension().wstring()) == L".wld") worlds.push_back(e.path());
    std::sort(worlds.begin(), worlds.end(), [](const fs::path& a, const fs::path& b) {
        std::error_code e1, e2;
        return fs::last_write_time(a, e1) > fs::last_write_time(b, e2);
    });
    return worlds;
}

// ---------------------------------------------------------------- respaldos

static void pruneBackups(const fs::path& dir, int keep) {
    std::vector<fs::path> dirs;
    std::error_code ec;
    for (auto& e : fs::directory_iterator(dir, ec))
        if (e.is_directory()) dirs.push_back(e.path());
    std::sort(dirs.begin(), dirs.end());  // nombres con fecha: orden = antiguedad
    while ((int)dirs.size() > std::max(1, keep)) {
        fs::remove_all(dirs.front(), ec);
        dirs.erase(dirs.begin());
    }
}

static std::wstring lowerPath(const std::wstring& p) {
    wchar_t buf[MAX_PATH * 2];
    DWORD n = ExpandEnvironmentStringsW(p.c_str(), buf, MAX_PATH * 2);
    std::wstring e = (n > 0 && n < MAX_PATH * 2) ? std::wstring(buf) : p;
    return lower(e);
}

bool firewallAllowsInbound(const fs::path& program) {
    winrt::com_ptr<INetFwPolicy2> policy;
    if (FAILED(CoCreateInstance(__uuidof(NetFwPolicy2), nullptr, CLSCTX_INPROC_SERVER, __uuidof(INetFwPolicy2), policy.put_void())))
        return false;
    long current = 0;
    policy->get_CurrentProfileTypes(&current);
    winrt::com_ptr<INetFwRules> rules;
    if (FAILED(policy->get_Rules(rules.put()))) return false;
    winrt::com_ptr<IUnknown> unk;
    if (FAILED(rules->get__NewEnum(unk.put()))) return false;
    auto en = unk.try_as<IEnumVARIANT>();
    if (!en) return false;
    std::wstring target = lowerPath(program.wstring());
    bool allowed = false, blocked = false;
    VARIANT v;
    VariantInit(&v);
    ULONG got = 0;
    while (en->Next(1, &v, &got) == S_OK && got == 1) {
        winrt::com_ptr<INetFwRule> rule;
        if (v.vt == VT_DISPATCH && v.pdispVal) v.pdispVal->QueryInterface(__uuidof(INetFwRule), rule.put_void());
        VariantClear(&v);
        if (!rule) continue;
        VARIANT_BOOL enabled = VARIANT_FALSE;
        NET_FW_RULE_DIRECTION dir;
        NET_FW_ACTION action;
        long profiles = 0, protocol = 0;
        BSTR app = nullptr;
        rule->get_Enabled(&enabled);
        rule->get_Direction(&dir);
        rule->get_Action(&action);
        rule->get_Profiles(&profiles);
        rule->get_Protocol(&protocol);
        rule->get_ApplicationName(&app);
        std::wstring appName = app ? app : L"";
        SysFreeString(app);
        if (!enabled || dir != NET_FW_RULE_DIR_IN || !(profiles & current)) continue;
        if (protocol != NET_FW_IP_PROTOCOL_TCP && protocol != NET_FW_IP_PROTOCOL_ANY) continue;
        if (appName.empty() || lowerPath(appName) != target) continue;
        if (action == NET_FW_ACTION_BLOCK) blocked = true;  // bloquear gana sobre permitir
        else allowed = true;
    }
    return allowed && !blocked;
}

bool addFirewallRule(const fs::path& program, int port) {
    // New-NetFirewallRule necesita administrador: Windows muestra su aviso (UAC).
    std::wstring prog = program.wstring();
    std::wstring quoted;
    for (wchar_t c : prog) quoted += c == L'\'' ? std::wstring(L"''") : std::wstring(1, c);
    std::wstring cmd = L"-NoProfile -WindowStyle Hidden -Command \"New-NetFirewallRule -DisplayName 'Terraria Custom Launcher - servidor (TCP " +
                       std::to_wstring(port) + L")' -Direction Inbound -Program '" + quoted +
                       L"' -Protocol TCP -LocalPort " + std::to_wstring(port) + L" -Action Allow -Profile Private,Public\"";
    SHELLEXECUTEINFOW sei{sizeof(sei)};
    sei.fMask = SEE_MASK_NOCLOSEPROCESS;
    sei.lpVerb = L"runas";
    sei.lpFile = L"powershell.exe";
    sei.lpParameters = cmd.c_str();
    sei.nShow = SW_HIDE;
    if (!ShellExecuteExW(&sei) || !sei.hProcess) return false;  // rechazado en el aviso
    WaitForSingleObject(sei.hProcess, 60000);
    CloseHandle(sei.hProcess);
    return firewallAllowsInbound(program);
}

bool backupWorld(const fs::path& world, int keep) {
    std::wstring name = world.stem().wstring();
    // Respaldos junto a los mundos de ese perfil (normal o instancia): <Worlds>\Respaldos\<mundo>\<fecha>
    fs::path backupRoot = world.parent_path() / L"Respaldos";
    fs::path dest = backupRoot / name / timestamp();
    std::error_code ec;
    fs::create_directories(dest, ec);
    int copied = 0;
    for (const wchar_t* ext : {L".wld", L".twld"}) {
        fs::path src = world.parent_path() / (name + ext);
        if (!fs::exists(src, ec)) continue;
        fs::copy_file(src, dest / src.filename(), fs::copy_options::overwrite_existing, ec);
        if (ec) {
            logInfo(tr("lg.copyerr") + src.filename().wstring() + tr("lg.tobackup"));
            return false;
        }
        copied++;
    }
    if (copied == 0) {
        logInfo(tr("lg.noworldfiles"));
        return false;
    }
    pruneBackups(backupRoot / name, keep);
    logInfo(tr("lg.backupcreated") + L"Respaldos\\" + name + L"\\" + dest.filename().wstring());
    return true;
}

// ---------------------------------------------------------------- ayudante de consola
// tModLoader en Windows no lee comandos por tuberia ("Console input not connected").
// El servidor corre en su propia consola y los comandos se teclean en ella con
// WriteConsoleInput desde un proceso ayudante enganchado con AttachConsole.

static std::wstring toHex(const std::wstring& s) {
    std::wstring h;
    wchar_t buf[8];
    for (wchar_t c : s) {
        swprintf(buf, 8, L"%04x", (unsigned)c);
        h += buf;
    }
    return h;
}

static std::wstring fromHex(const std::wstring& h) {
    std::wstring s;
    for (size_t i = 0; i + 4 <= h.size(); i += 4) s.push_back((wchar_t)std::wcstoul(h.substr(i, 4).c_str(), nullptr, 16));
    return s;
}

bool isHelperInvocation(int argc, wchar_t** argv) {
    return argc >= 4 && (std::wstring(argv[1]) == L"--enviar" || std::wstring(argv[1]) == L"--preparar" ||
                         std::wstring(argv[1]) == L"--espejo" || std::wstring(argv[1]) == L"--vigilante-salida");
}

void startExitWatchdog(unsigned long ms) {
    std::thread([ms] {
        Sleep(ms);
        TerminateProcess(GetCurrentProcess(), 0);
    }).detach();
}

// Espejo: engancharse a la consola del servidor y mandar por stdout (UTF-8) cada linea nueva que aparezca.
static int mirrorMain(DWORD pid) {
    HANDLE out = GetStdHandle(STD_OUTPUT_HANDLE);  // la tuberia hacia la app (antes de engancharse)
    HANDLE server = OpenProcess(SYNCHRONIZE, FALSE, pid);
    FreeConsole();
    if (!AttachConsole(pid)) return 2;
    SetConsoleCtrlHandler(nullptr, TRUE);  // que Ctrl+C en esa ventana no cierre el espejo
    HANDLE con = CreateFileW(L"CONOUT$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                             OPEN_EXISTING, 0, nullptr);
    if (con == INVALID_HANDLE_VALUE) return 3;
    CONSOLE_SCREEN_BUFFER_INFO info{};
    if (GetConsoleScreenBufferInfo(con, &info) && info.dwSize.Y < 9999)
        SetConsoleScreenBufferSize(con, COORD{info.dwSize.X, 9999});

    auto readRow = [&](SHORT y, SHORT width) {
        std::wstring buf(width, L' ');
        DWORD got = 0;
        ReadConsoleOutputCharacterW(con, buf.data(), width, COORD{0, y}, &got);
        buf.resize(got);
        while (!buf.empty() && (buf.back() == L' ' || buf.back() == L'\0')) buf.pop_back();
        return buf;
    };
    auto emit = [&](const std::wstring& line) {
        std::string u = toUtf8(line) + "\n";
        DWORD written = 0;
        return WriteFile(out, u.data(), (DWORD)u.size(), &written, nullptr) != 0;
    };

    SHORT next = 0;           // siguiente fila por mandar
    std::wstring lastSent;    // para reubicarse si la consola se desplaza (bufer lleno)
    bool haveLast = false;
    while (true) {
        bool serverGone = server && WaitForSingleObject(server, 0) == WAIT_OBJECT_0;
        if (!GetConsoleScreenBufferInfo(con, &info)) break;
        SHORT width = info.dwSize.X, cursor = info.dwCursorPosition.Y;
        if (haveLast && next > 0 && readRow(next - 1, width) != lastSent) {
          if (cursor < next - 1) {
            // El cursor subio: la pantalla se limpio (tModLoader hace Console.Clear al terminar de cargar).
            next = 0;
          } else {
            // Bufer lleno: el texto se desplazo hacia arriba; buscar la ultima linea mandada.
            SHORT found = -1;
            for (SHORT y = cursor; y >= 0 && y >= cursor - 400; y--)
                if (readRow(y, width) == lastSent) {
                    found = y;
                    break;
                }
            next = found >= 0 ? (SHORT)(found + 1) : cursor;
          }
        }
        // Lineas completas: todas las anteriores al cursor (la del cursor puede estar a medio escribir).
        SHORT until = serverGone ? (SHORT)(cursor + 1) : cursor;
        for (SHORT y = next; y < until; y++) {
            lastSent = readRow(y, width);
            haveLast = true;
            if (!emit(lastSent)) return 0;  // la app cerro la tuberia
        }
        if (until > next) next = until;
        if (serverGone) break;
        Sleep(300);
    }
    if (server) CloseHandle(server);
    return 0;
}

int helperMain(int, wchar_t** argv) {
    std::wstring mode = argv[1];
    DWORD pid = (DWORD)std::wcstoul(argv[2], nullptr, 10);
    if (mode == L"--espejo") return mirrorMain(pid);
    if (mode == L"--vigilante-salida") {  // prueba del vigilante: simula una app colgada al cerrar
        startExitWatchdog(pid);
        Sleep(INFINITE);
        return 0;
    }
    std::wstring text = std::wstring(argv[3]) == L"-" ? L"" : fromHex(argv[3]);

    FreeConsole();
    if (!AttachConsole(pid)) return 2;
    HANDLE in = CreateFileW(L"CONIN$", GENERIC_READ | GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE, nullptr,
                            OPEN_EXISTING, 0, nullptr);
    if (in == INVALID_HANDLE_VALUE) return 3;
    int rc = 0;
    if (mode == L"--preparar") {
        // Sin "edicion rapida": un clic en la ventana congelaria el servidor.
        DWORD m;
        if (GetConsoleMode(in, &m)) SetConsoleMode(in, (m & ~ENABLE_QUICK_EDIT_MODE) | ENABLE_EXTENDED_FLAGS);
    } else {
        std::vector<INPUT_RECORD> recs;
        auto key = [&](wchar_t ch, WORD vk) {
            INPUT_RECORD r{};
            r.EventType = KEY_EVENT;
            r.Event.KeyEvent.bKeyDown = TRUE;
            r.Event.KeyEvent.wRepeatCount = 1;
            r.Event.KeyEvent.wVirtualKeyCode = vk;
            r.Event.KeyEvent.uChar.UnicodeChar = ch;
            recs.push_back(r);
            r.Event.KeyEvent.bKeyDown = FALSE;
            recs.push_back(r);
        };
        for (wchar_t c : text) key(c, 0);
        key(L'\r', VK_RETURN);
        DWORD written = 0;
        if (!WriteConsoleInputW(in, recs.data(), (DWORD)recs.size(), &written) || written != recs.size()) rc = 4;
    }
    CloseHandle(in);
    FreeConsole();
    return rc;
}

static bool runHelper(const std::wstring& mode, DWORD pid, const std::wstring& text) {
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring cmd = L"\"" + std::wstring(exe) + L"\" " + mode + L" " + std::to_wstring(pid) + L" " +
                       (text.empty() ? L"-" : toHex(text));
    std::vector<wchar_t> buf(cmd.begin(), cmd.end());
    buf.push_back(L'\0');
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, buf.data(), nullptr, nullptr, FALSE, DETACHED_PROCESS, nullptr, nullptr, &si, &pi))
        return false;
    WaitForSingleObject(pi.hProcess, 10000);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return code == 0;
}

// ---------------------------------------------------------------- servidor

bool Server::start(const Config& cfg, const ServerOptions& opts) {
    const fs::path& world = opts.world;
    fs::path tml = cfg.tmlPath;
    fs::path dotnet = tml / L"dotnet" / L"dotnet.exe";
    std::error_code ec;
    if (!fs::exists(dotnet, ec) || !fs::exists(tml / L"tModLoader.dll", ec)) {
        logInfo(tr("lg.notml") + cfg.tmlPath + L". " + tr("lg.opentml"));
        return false;
    }

    std::wstring cmd = L"\"" + dotnet.wstring() + L"\" tModLoader.dll -server";
    cmd += L" -world \"" + world.wstring() + L"\"";
    cmd += L" -port " + std::to_wstring(cfg.port);
    cmd += L" -players " + std::to_wstring(cfg.maxPlayers);
    if (!cfg.password.empty()) cmd += L" -pass \"" + cfg.password + L"\"";
    if (cfg.connection == L"steam-friends") cmd += L" -steam -lobby friends";
    else if (cfg.connection == L"steam-private") cmd += L" -steam -lobby private";
    else cmd += L" -nosteam";
    if (opts.saveDir) {
        // Instancia: sus propios Mods/Worlds/Players y nada del Workshop (versiones exactas del pack).
        cmd += L" -tmlsavedirectory \"" + opts.saveDir->wstring() + L"\" -steamworkshopfolder none";
    } else {
        // Sin esto, sin Steam solo cargaria los mods sueltos de la carpeta Mods.
        fs::path workshop = tml.parent_path().parent_path() / L"workshop";
        if (fs::exists(workshop, ec)) cmd += L" -steamworkshopfolder \"" + workshop.wstring() + L"\"";
    }
    // Prioridad del proceso del servidor: 2 = por encima de lo normal, 3 = normal.
    cmd += cfg.highPriority ? L" -forcepriority 2" : L" -forcepriority 3";
    if (opts.createWorld) {
        // Datos del mundo nuevo en un archivo de configuracion temporal.
        wchar_t tmp[MAX_PATH];
        GetTempPathW(MAX_PATH, tmp);
        fs::path conf = fs::path(tmp) / L"GestorServidorTerraria" / L"serverconfig-nuevo-mundo.txt";
        fs::create_directories(conf.parent_path(), ec);
        writeFile(conf, "autocreate=" + std::to_string(std::clamp(opts.worldSize, 1, 3)) + "\nworldname=" +
                            toUtf8(opts.worldName) + "\ndifficulty=" + std::to_string(std::clamp(opts.difficulty, 0, 3)) + "\n");
        cmd += L" -config \"" + conf.wstring() + L"\"";
    }

    std::wstring title = L"Servidor tModLoader - " + world.stem().wstring();
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_SHOWMINNOACTIVE;
    si.lpTitle = title.data();

    PROCESS_INFORMATION pi{};
    std::vector<wchar_t> cmdBuf(cmd.begin(), cmd.end());
    cmdBuf.push_back(L'\0');
    launchTime_ = fs::file_time_type::clock::now();
    // Suspendido hasta meterlo en el Job, para que sus hijos (submundos de SubworldLibrary) tambien entren.
    // Ajustes de memoria (.NET): entorno propio solo si hay algo que cambiar.
    std::wstring envBlock = opts.env.empty() ? std::wstring() : makeEnvironmentBlock(currentEnvironment(), opts.env);
    DWORD flags = CREATE_NEW_CONSOLE | CREATE_SUSPENDED | (envBlock.empty() ? 0 : CREATE_UNICODE_ENVIRONMENT);
    if (!CreateProcessW(nullptr, cmdBuf.data(), nullptr, nullptr, FALSE, flags,
                        envBlock.empty() ? nullptr : envBlock.data(), cfg.tmlPath.c_str(), &si, &pi)) {
        logInfo(tr("lg.startfail") + std::to_wstring(GetLastError()) + L").");
        return false;
    }
    if (job_) CloseHandle(job_);
    job_ = CreateJobObjectW(nullptr, nullptr);
    inJob_ = job_ && AssignProcessToJobObject(job_, pi.hProcess);
    ResumeThread(pi.hThread);
    CloseHandle(pi.hThread);
    process_ = pi.hProcess;
    pid_ = pi.dwProcessId;
    world_ = world;
    logsDir_ = tml / L"tModLoader-Logs";
    logFile_.clear();
    logOffset_ = 0;
    logPending_.clear();
    running_ = true;
    started_ = false;
    watcher_ = std::thread([this] { watch(); });
    return true;
}

bool Server::send(const std::wstring& command) {
    if (!running_) return false;
    if (!runHelper(L"--enviar", pid_, command)) {
        logInfo(tr("lg.sendfail"));
        return false;
    }
    return true;
}

bool Server::waitExit(DWORD ms) {
    if (!process_) return true;
    return WaitForSingleObject(process_, ms) == WAIT_OBJECT_0;
}

uint64_t Server::memoryBytes() const {
    if (!process_) return 0;
    return inJob_ ? jobPrivateBytes(job_) : processPrivateBytes(pid_);
}

DWORD Server::leftoverProcesses() const {
    JOBOBJECT_BASIC_ACCOUNTING_INFORMATION info{};
    if (!job_ || !QueryInformationJobObject(job_, JobObjectBasicAccountingInformation, &info, sizeof(info), nullptr))
        return 0;
    return info.ActiveProcesses;
}

void Server::kill() {
    if (mirrorProc_) TerminateProcess(mirrorProc_, 0);
    if (inJob_) TerminateJobObject(job_, 1);
    if (process_) TerminateProcess(process_, 1);  // por si no se pudo meter en el Job
}

Server::~Server() {
    // El espejo depende de esta app: se cierra y se espera su hilo (si no, std::terminate).
    if (mirrorProc_) TerminateProcess(mirrorProc_, 0);
    if (mirrorReader_.joinable()) mirrorReader_.join();
    if (!watcher_.joinable()) return;
    // Si el proceso ya termino, el hilo acaba enseguida; si no, no bloquear la salida de la app.
    if (process_ && WaitForSingleObject(process_, 0) == WAIT_OBJECT_0) watcher_.join();
    else watcher_.detach();
}

void Server::startMirror() {
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE rd, wr;
    if (!CreatePipe(&rd, &wr, &sa, 0)) return;
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring cmd = L"\"" + std::wstring(exe) + L"\" --espejo " + std::to_wstring(pid_) + L" -";
    std::vector<wchar_t> buf(cmd.begin(), cmd.end());
    buf.push_back(L'\0');
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = wr;
    si.hStdError = wr;
    PROCESS_INFORMATION pi{};
    BOOL ok = CreateProcessW(nullptr, buf.data(), nullptr, nullptr, TRUE, DETACHED_PROCESS, nullptr, nullptr, &si, &pi);
    CloseHandle(wr);
    if (!ok) {
        CloseHandle(rd);
        return;
    }
    CloseHandle(pi.hThread);
    mirrorProc_ = pi.hProcess;
    mirrorReader_ = std::thread([this, rd] {
        std::string pending;
        char chunk[4096];
        DWORD got = 0;
        while (ReadFile(rd, chunk, sizeof(chunk), &got, nullptr) && got > 0) {
            pending.append(chunk, got);
            size_t nl;
            while ((nl = pending.find('\n')) != std::string::npos) {
                std::wstring line = fromUtf8(pending.substr(0, nl));
                pending.erase(0, nl + 1);
                if (onConsoleLine) {
                    try {
                        onConsoleLine(line);
                    } catch (...) {
                    }
                }
            }
        }
        CloseHandle(rd);
    });
}

void Server::stopMirror() {
    if (mirrorProc_) {
        // Normalmente sale solo al terminar el servidor; si no, se cierra.
        if (WaitForSingleObject(mirrorProc_, 3000) == WAIT_TIMEOUT) TerminateProcess(mirrorProc_, 0);
        CloseHandle(mirrorProc_);
        mirrorProc_ = nullptr;
    }
    if (mirrorReader_.joinable()) mirrorReader_.join();
}

void Server::cleanup() {
    if (watcher_.joinable()) watcher_.join();
    stopMirror();
    if (process_) CloseHandle(process_);
    if (job_) CloseHandle(job_);
    process_ = nullptr;
    job_ = nullptr;
    running_ = false;
    started_ = false;
}

void Server::watch() {
    std::this_thread::sleep_for(1500ms);  // deja que la consola exista
    runHelper(L"--preparar", pid_, L"");
    startMirror();
    auto safePoll = [this] {
        try {
            pollLog();
        } catch (...) {
        }
    };
    while (WaitForSingleObject(process_, 1000) == WAIT_TIMEOUT) safePoll();
    safePoll();
    // Submundos que siguen vivos: se les dan 20 s para cerrarse solos y luego se cierran.
    for (int i = 0; i < 20 && leftoverProcesses() > 0; i++) std::this_thread::sleep_for(1s);
    if (leftoverProcesses() > 0) {
        logInfo(tr("lg.subworlds"));
        TerminateJobObject(job_, 0);
        for (int i = 0; i < 10 && leftoverProcesses() > 0; i++) std::this_thread::sleep_for(500ms);
    }
    running_ = false;
    if (onExited) onExited();
}

// Lee lo nuevo del log del servidor: detecta "Server started" y pasa lineas utiles a la ventana.
void Server::pollLog() {
    std::error_code ec;
    if (logFile_.empty()) {
        for (auto& e : fs::directory_iterator(logsDir_, ec)) {
            std::wstring name = lower(e.path().filename().wstring());
            if (name.rfind(L"server", 0) != 0 || e.path().extension() != L".log") continue;
            if (fs::last_write_time(e.path(), ec) < launchTime_) continue;
            logFile_ = e.path();
            break;
        }
        if (logFile_.empty()) return;
    }
    auto size = fs::file_size(logFile_, ec);
    if (ec || size <= logOffset_) return;
    std::ifstream f(logFile_, std::ios::binary);
    f.seekg((std::streamoff)logOffset_);
    std::string chunk((size_t)(size - logOffset_), '\0');
    f.read(chunk.data(), (std::streamsize)chunk.size());
    chunk.resize((size_t)f.gcount());
    logOffset_ += chunk.size();
    logPending_ += chunk;

    size_t nl;
    while ((nl = logPending_.find('\n')) != std::string::npos) {
        std::string line = logPending_.substr(0, nl);
        logPending_.erase(0, nl + 1);
        if (!line.empty() && line.back() == '\r') line.pop_back();

        size_t st = line.find("[StatusText]: ");
        if (st != std::string::npos) {
            std::wstring msg = fromUtf8(line.substr(st + 14));
            if (!started_ && (msg == L"Server started" || msg == L"Servidor iniciado")) {
                started_ = true;
                if (onLog) onLog(msg);
                if (onStarted) onStarted();
                continue;
            }
            if (onLog) onLog(msg);
        } else if (line.find("/ERROR]") != std::string::npos || line.find("/FATAL]") != std::string::npos) {
            size_t p = line.find("]: ");
            if (onLog) onLog(L"Error: " + fromUtf8(p == std::string::npos ? line : line.substr(p + 3)));
        }
    }
}

bool saveAndWait(Server& server) {
    std::error_code ec;
    auto before = fs::last_write_time(server.world(), ec);
    if (!server.send(L"save")) return false;
    logInfo(tr("lg.savingworld"));
    auto deadline = std::chrono::steady_clock::now() + 180s;
    while (std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(500ms);
        if (fs::last_write_time(server.world(), ec) != before) {
            std::this_thread::sleep_for(3s);  // deja terminar el .twld
            return true;
        }
        if (!server.running()) return false;
    }
    logInfo(tr("lg.saveslow"));
    return false;
}
