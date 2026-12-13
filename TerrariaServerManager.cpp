// TerrariaServerManager - gestor basico de servidor dedicado tModLoader (Windows), version de consola
// Compilar: g++ -std=c++20 -O2 -static -municode TerrariaServerManager.cpp -o TerrariaServerManager.exe -lshell32 -lole32 -luuid

#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#include <shlobj.h>
#include <shellapi.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

namespace fs = std::filesystem;
using namespace std::chrono_literals;

// ---------------------------------------------------------------- texto / consola

static std::string toUtf8(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}

static std::wstring fromCodePage(const std::string& s, UINT cp, DWORD flags = 0) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(cp, flags, s.data(), (int)s.size(), nullptr, 0);
    if (n <= 0) return {};
    std::wstring w(n, L'\0');
    MultiByteToWideChar(cp, flags, s.data(), (int)s.size(), w.data(), n);
    return w;
}

static std::wstring fromUtf8(const std::string& s) { return fromCodePage(s, CP_UTF8); }

static std::mutex g_outMutex;

static void out(const std::wstring& text) {
    std::lock_guard<std::mutex> lock(g_outMutex);
    HANDLE h = GetStdHandle(STD_OUTPUT_HANDLE);
    DWORD mode, written;
    if (GetConsoleMode(h, &mode)) {
        WriteConsoleW(h, text.data(), (DWORD)text.size(), &written, nullptr);
    } else {
        std::string u = toUtf8(text);
        WriteFile(h, u.data(), (DWORD)u.size(), &written, nullptr);
    }
}

static void outln(const std::wstring& text = L"") { out(text + L"\n"); }
static void info(const std::wstring& text) { outln(L"[gestor] " + text); }

// Lee una linea del usuario. Devuelve false si se cerro la entrada.
static bool readLine(std::wstring& line) {
    line.clear();
    HANDLE h = GetStdHandle(STD_INPUT_HANDLE);
    DWORD mode;
    if (GetConsoleMode(h, &mode)) {
        wchar_t buf[1024];
        DWORD read = 0;
        while (true) {
            if (!ReadConsoleW(h, buf, 1024, &read, nullptr) || read == 0) return false;
            line.append(buf, read);
            if (!line.empty() && line.back() == L'\n') break;
        }
    } else {
        std::string bytes;
        char c;
        DWORD read = 0;
        while (true) {
            if (!ReadFile(h, &c, 1, &read, nullptr) || read == 0) {
                if (bytes.empty()) return false;
                break;
            }
            if (c == '\n') break;
            bytes.push_back(c);
        }
        line = fromUtf8(bytes);
    }
    while (!line.empty() && (line.back() == L'\n' || line.back() == L'\r')) line.pop_back();
    return true;
}

static std::wstring trim(const std::wstring& s) {
    size_t a = s.find_first_not_of(L" \t");
    if (a == std::wstring::npos) return {};
    size_t b = s.find_last_not_of(L" \t");
    return s.substr(a, b - a + 1);
}

static std::wstring lower(std::wstring s) {
    std::transform(s.begin(), s.end(), s.begin(), ::towlower);
    return s;
}

static std::wstring ask(const std::wstring& prompt) {
    out(prompt);
    std::wstring line;
    if (!readLine(line)) return L"";
    return trim(line);
}

static std::wstring timestamp() {
    SYSTEMTIME t;
    GetLocalTime(&t);
    wchar_t buf[32];
    swprintf(buf, 32, L"%04d-%02d-%02d_%02d-%02d-%02d", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    return buf;
}

static std::wstring fileDate(const fs::path& p) {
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

// ---------------------------------------------------------------- configuracion

struct Config {
    std::wstring tmlPath = L"C:\\Program Files (x86)\\Steam\\steamapps\\common\\tModLoader";
    int port = 7777;
    int maxPlayers = 8;
    std::wstring password;
    std::wstring lobby = L"friends";  // friends | private | off
    int autosaveMinutes = 15;          // 0 = desactivado
    int keepBackups = 10;
    std::wstring lastWorld;
};

static fs::path exeDir() {
    wchar_t buf[MAX_PATH];
    GetModuleFileNameW(nullptr, buf, MAX_PATH);
    return fs::path(buf).parent_path();
}

static fs::path configPath() { return exeDir() / L"servidor.ini"; }

// Escribe tambien las claves de la app WinUI (comparten servidor.ini).
static void saveConfig(const Config& c) {
    std::ofstream f(configPath(), std::ios::binary);
    auto line = [&](const char* k, const std::wstring& v) { f << k << "=" << toUtf8(v) << "\n"; };
    line("tml_path", c.tmlPath);
    line("puerto", std::to_wstring(c.port));
    line("max_jugadores", std::to_wstring(c.maxPlayers));
    line("contrasena", c.password);
    line("conexion", c.lobby == L"off" ? L"ip" : c.lobby == L"private" ? L"steam-private" : L"steam-friends");
    line("lobby_steam", c.lobby);
    line("autoguardado_minutos", std::to_wstring(c.autosaveMinutes));
    line("respaldos_a_guardar", std::to_wstring(c.keepBackups));
    line("ultimo_mundo", c.lastWorld);
}

static Config loadConfig() {
    Config c;
    std::ifstream f(configPath(), std::ios::binary);
    if (!f) {
        saveConfig(c);
        return c;
    }
    std::string raw;
    std::wstring conexion;
    while (std::getline(f, raw)) {
        if (!raw.empty() && raw.back() == '\r') raw.pop_back();
        size_t eq = raw.find('=');
        if (eq == std::string::npos || raw[0] == '#') continue;
        std::string k = raw.substr(0, eq);
        std::wstring v = fromUtf8(raw.substr(eq + 1));
        auto num = [&](int def) { try { return std::stoi(v); } catch (...) { return def; } };
        if (k == "tml_path") c.tmlPath = v;
        else if (k == "puerto") c.port = num(c.port);
        else if (k == "max_jugadores") c.maxPlayers = num(c.maxPlayers);
        else if (k == "contrasena") c.password = v;
        else if (k == "lobby_steam") c.lobby = v;
        else if (k == "conexion") conexion = v;
        else if (k == "autoguardado_minutos") c.autosaveMinutes = num(c.autosaveMinutes);
        else if (k == "respaldos_a_guardar") c.keepBackups = num(c.keepBackups);
        else if (k == "ultimo_mundo") c.lastWorld = v;
    }
    // La app WinUI guarda "conexion"; manda sobre lobby_steam.
    if (conexion == L"ip") c.lobby = L"off";
    else if (conexion == L"steam-private") c.lobby = L"private";
    else if (conexion == L"steam-friends") c.lobby = L"friends";
    return c;
}

static fs::path worldsDir() {
    PWSTR docs = nullptr;
    fs::path p;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Documents, 0, nullptr, &docs))) p = docs;
    CoTaskMemFree(docs);
    return p / L"My Games" / L"Terraria" / L"tModLoader" / L"Worlds";
}

static std::string readFile(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    return std::string(std::istreambuf_iterator<char>(f), std::istreambuf_iterator<char>());
}

static fs::path backupsDir() { return worldsDir() / L"Respaldos"; }

static std::vector<fs::path> listWorlds() {
    std::vector<fs::path> worlds;
    std::error_code ec;
    for (auto& e : fs::directory_iterator(worldsDir(), ec))
        if (e.is_regular_file() && lower(e.path().extension().wstring()) == L".wld") worlds.push_back(e.path());
    std::sort(worlds.begin(), worlds.end(), [](const fs::path& a, const fs::path& b) {
        std::error_code e1, e2;
        return fs::last_write_time(a, e1) > fs::last_write_time(b, e2);
    });
    return worlds;
}

// ---------------------------------------------------------------- servidor
// tModLoader en Windows no lee comandos por tuberia ("Console input not connected").
// Por eso el servidor corre en su propia ventana de consola y los comandos se
// "teclean" en ella con WriteConsoleInput desde un proceso ayudante (este mismo
// exe con --enviar), que se engancha a esa consola con AttachConsole.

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

// Modo ayudante. Devuelve 0 si pudo.
static int helperMain(const std::wstring& mode, DWORD pid, const std::wstring& text) {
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

class Server {
public:
    bool running() const { return running_; }
    bool started() const { return started_; }
    const fs::path& world() const { return world_; }

    bool start(const Config& cfg, const fs::path& world) {
        fs::path tml = cfg.tmlPath;
        fs::path dotnet = tml / L"dotnet" / L"dotnet.exe";
        if (!fs::exists(dotnet) || !fs::exists(tml / L"tModLoader.dll")) {
            info(L"No encontre tModLoader en: " + cfg.tmlPath);
            info(L"Abre tModLoader una vez desde Steam, o corrige la carpeta en Configuracion.");
            return false;
        }

        std::wstring cmd = L"\"" + dotnet.wstring() + L"\" tModLoader.dll -server";
        cmd += L" -world \"" + world.wstring() + L"\"";
        cmd += L" -port " + std::to_wstring(cfg.port);
        cmd += L" -players " + std::to_wstring(cfg.maxPlayers);
        if (!cfg.password.empty()) cmd += L" -pass \"" + cfg.password + L"\"";
        if (cfg.lobby == L"friends" || cfg.lobby == L"private") cmd += L" -steam -lobby " + cfg.lobby;
        else cmd += L" -nosteam";
        // Sin esto, sin Steam solo cargaria los mods sueltos de la carpeta Mods.
        fs::path workshop = tml.parent_path().parent_path() / L"workshop";
        std::error_code ec;
        if (fs::exists(workshop, ec)) cmd += L" -steamworkshopfolder \"" + workshop.wstring() + L"\"";

        STARTUPINFOW si{};
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESHOWWINDOW;
        si.wShowWindow = SW_SHOWNOACTIVATE;
        std::wstring title = L"Servidor tModLoader - " + world.stem().wstring();
        si.lpTitle = title.data();

        PROCESS_INFORMATION pi{};
        std::vector<wchar_t> cmdBuf(cmd.begin(), cmd.end());
        cmdBuf.push_back(L'\0');
        launchTime_ = fs::file_time_type::clock::now();
        if (!CreateProcessW(nullptr, cmdBuf.data(), nullptr, nullptr, FALSE, CREATE_NEW_CONSOLE, nullptr,
                            cfg.tmlPath.c_str(), &si, &pi)) {
            info(L"No pude iniciar el servidor (error " + std::to_wstring(GetLastError()) + L").");
            return false;
        }
        CloseHandle(pi.hThread);
        process_ = pi.hProcess;
        pid_ = pi.dwProcessId;
        world_ = world;
        logsDir_ = tml / L"tModLoader-Logs";
        running_ = true;
        started_ = false;

        std::this_thread::sleep_for(1500ms);  // deja que la consola exista
        runHelper(L"--preparar", pid_, L"");

        watcher_ = std::thread([this] { watch(); });
        return true;
    }

    bool send(const std::wstring& command) {
        if (!running_) return false;
        if (!runHelper(L"--enviar", pid_, command)) {
            info(L"No pude mandar el comando al servidor.");
            return false;
        }
        return true;
    }

    // Espera a que el proceso termine. true si termino dentro del plazo.
    bool waitExit(DWORD ms) {
        if (!process_) return true;
        return WaitForSingleObject(process_, ms) == WAIT_OBJECT_0;
    }

    void kill() {
        if (process_) TerminateProcess(process_, 1);
    }

    // Llamar cuando el proceso ya termino.
    void cleanup() {
        if (watcher_.joinable()) watcher_.join();
        if (process_) CloseHandle(process_);
        process_ = nullptr;
        running_ = false;
        started_ = false;
    }

private:
    // Vigila el proceso y el log del servidor para avisar cuando ya se puede entrar.
    void watch() {
        while (WaitForSingleObject(process_, 1000) == WAIT_TIMEOUT) {
            if (!started_ && serverLogSaysStarted()) {
                started_ = true;
                info(L"Servidor listo: ya se puede entrar.");
            }
        }
        running_ = false;
        info(L"El servidor se cerro. (Enter para volver al menu)");
    }

    bool serverLogSaysStarted() {
        std::error_code ec;
        for (auto& e : fs::directory_iterator(logsDir_, ec)) {
            std::wstring name = lower(e.path().filename().wstring());
            if (name.rfind(L"server", 0) != 0 || e.path().extension() != L".log") continue;
            if (fs::last_write_time(e.path(), ec) < launchTime_) continue;
            std::ifstream f(e.path(), std::ios::binary);
            std::string line;
            while (std::getline(f, line))
                if (line.find("[StatusText]: Server started") != std::string::npos ||
                    line.find("[StatusText]: Servidor iniciado") != std::string::npos)
                    return true;
        }
        return false;
    }

    HANDLE process_ = nullptr;
    DWORD pid_ = 0;
    std::thread watcher_;
    std::atomic<bool> running_{false};
    std::atomic<bool> started_{false};
    fs::path world_;
    fs::path logsDir_;
    fs::file_time_type launchTime_;
};

static Server g_server;
static std::atomic<bool> g_stopping{false};
static Config g_cfg;

// ---------------------------------------------------------------- respaldos

static void pruneBackups(const fs::path& worldBackupDir, int keep) {
    std::vector<fs::path> dirs;
    std::error_code ec;
    for (auto& e : fs::directory_iterator(worldBackupDir, ec))
        if (e.is_directory()) dirs.push_back(e.path());
    std::sort(dirs.begin(), dirs.end());  // nombres con fecha: orden = antiguedad
    while ((int)dirs.size() > std::max(1, keep)) {
        fs::remove_all(dirs.front(), ec);
        dirs.erase(dirs.begin());
    }
}

static bool backupWorld(const fs::path& world) {
    std::wstring name = world.stem().wstring();
    fs::path dest = backupsDir() / name / timestamp();
    std::error_code ec;
    fs::create_directories(dest, ec);
    int copied = 0;
    for (const wchar_t* ext : {L".wld", L".twld"}) {
        fs::path src = world.parent_path() / (name + ext);
        if (fs::exists(src)) {
            fs::copy_file(src, dest / src.filename(), fs::copy_options::overwrite_existing, ec);
            if (ec) {
                info(L"Error copiando " + src.filename().wstring() + L": " + fromCodePage(ec.message(), CP_ACP));
                return false;
            }
            copied++;
        }
    }
    if (copied == 0) {
        info(L"No encontre archivos del mundo para respaldar.");
        return false;
    }
    pruneBackups(backupsDir() / name, g_cfg.keepBackups);
    info(L"Respaldo creado: " + dest.wstring());
    return true;
}

// Pide al servidor que guarde y espera a que el archivo del mundo se actualice.
static bool saveAndWait(const fs::path& world) {
    std::error_code ec;
    auto before = fs::last_write_time(world, ec);
    g_server.send(L"save");
    info(L"Guardando el mundo...");
    auto deadline = std::chrono::steady_clock::now() + 180s;
    while (std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(500ms);
        if (fs::last_write_time(world, ec) != before) {
            std::this_thread::sleep_for(3s);  // deja terminar el .twld
            return true;
        }
        if (!g_server.running()) return false;
    }
    info(L"El guardado tardo demasiado; respaldo lo que haya en disco.");
    return false;
}

// ---------------------------------------------------------------- parar / cierre

static bool stopServer() {
    if (!g_server.running()) {
        g_server.cleanup();
        return true;
    }
    info(L"Guardando y cerrando el servidor (puede tardar un poco)...");
    g_stopping = true;
    g_server.send(L"exit");
    if (!g_server.waitExit(240000)) {
        std::wstring a = ask(L"[gestor] El servidor no responde. ¿Forzar cierre SIN guardar? (s/n): ");
        if (lower(a) != L"s") {
            g_stopping = false;
            return false;
        }
        g_server.kill();
        g_server.waitExit(10000);
    }
    g_server.cleanup();
    g_stopping = false;
    return true;
}

static BOOL WINAPI consoleHandler(DWORD event) {
    if (event == CTRL_C_EVENT || event == CTRL_BREAK_EVENT) {
        if (g_server.running()) {
            info(L"Para cerrar el servidor escribe 'parar' (asi guarda el mundo).");
            return TRUE;
        }
        return FALSE;
    }
    // Cierre de ventana / sesion: pedir al servidor que guarde y salga.
    // El servidor sigue vivo por su cuenta hasta terminar de guardar.
    if (g_server.running()) {
        g_server.send(L"exit");
        g_server.waitExit(4500);
    }
    return FALSE;
}

// ---------------------------------------------------------------- sesion del servidor

static void printHelp() {
    outln();
    outln(L"  Comandos:");
    outln(L"    jugadores          ver quien esta conectado");
    outln(L"    decir <mensaje>    mandar un mensaje a todos");
    outln(L"    kick <nombre>      expulsar a un jugador");
    outln(L"    ban <nombre>       banear a un jugador");
    outln(L"    guardar            guardar el mundo ahora");
    outln(L"    respaldo           guardar y copiar el mundo a Respaldos");
    outln(L"    dia | noche        cambiar la hora (amanecer / atardecer)");
    outln(L"    parar              guardar y cerrar el servidor");
    outln(L"  Cualquier otra cosa se manda tal cual al servidor (p. ej. 'help', 'motd', 'time').");
    outln(L"  Las respuestas salen en la ventana del servidor.");
    outln();
}

static void serverSession() {
    std::atomic<bool> sessionOver{false};
    std::thread autosave([&] {
        if (g_cfg.autosaveMinutes <= 0) return;
        auto next = std::chrono::steady_clock::now() + std::chrono::minutes(g_cfg.autosaveMinutes);
        while (!sessionOver && g_server.running()) {
            std::this_thread::sleep_for(1s);
            if (std::chrono::steady_clock::now() >= next) {
                if (!g_stopping && g_server.started()) {
                    info(L"Autoguardado.");
                    g_server.send(L"save");
                }
                next = std::chrono::steady_clock::now() + std::chrono::minutes(g_cfg.autosaveMinutes);
            }
        }
    });

    info(L"El servidor se abrio en otra ventana. Ahi veras lo que pasa (chat, jugadores, etc.).");
    info(L"Carga en 1-2 min; te aviso aqui cuando ya se pueda entrar. Escribe 'ayuda' para ver los comandos.");
    info(L"No cierres la ventana del servidor con la X: usa 'parar' aqui para que guarde.");
    while (g_server.running()) {
        std::wstring line;
        if (!readLine(line)) {  // entrada cerrada
            stopServer();
            break;
        }
        line = trim(line);
        if (line.empty()) continue;
        if (!g_server.running()) break;

        size_t sp = line.find(L' ');
        std::wstring cmd = lower(line.substr(0, sp));
        std::wstring arg = sp == std::wstring::npos ? L"" : trim(line.substr(sp + 1));

        if (cmd == L"ayuda" || cmd == L"?") printHelp();
        else if (cmd == L"jugadores") g_server.send(L"playing");
        else if (cmd == L"decir" && !arg.empty()) g_server.send(L"say " + arg);
        else if (cmd == L"kick" && !arg.empty()) g_server.send(L"kick " + arg);
        else if (cmd == L"ban" && !arg.empty()) g_server.send(L"ban " + arg);
        else if (cmd == L"guardar") g_server.send(L"save");
        else if (cmd == L"dia") g_server.send(L"dawn");
        else if (cmd == L"noche") g_server.send(L"dusk");
        else if (cmd == L"respaldo") {
            saveAndWait(g_server.world());
            backupWorld(g_server.world());
        } else if (cmd == L"parar" || cmd == L"exit") {
            if (stopServer()) break;
        } else g_server.send(line);
    }
    sessionOver = true;
    autosave.join();
    if (!g_server.running()) g_server.cleanup();
}

// ---------------------------------------------------------------- menus

static fs::path chooseWorld() {
    auto worlds = listWorlds();
    if (worlds.empty()) {
        info(L"No hay mundos en " + worldsDir().wstring());
        info(L"Crea uno desde el juego primero.");
        return {};
    }
    outln();
    outln(L"  Mundos (el mas reciente primero):");
    for (size_t i = 0; i < worlds.size(); i++) {
        std::wstring mark = worlds[i].stem().wstring() == g_cfg.lastWorld ? L"  <- ultimo usado" : L"";
        wchar_t num[8];
        swprintf(num, 8, L"%2zu", i + 1);
        outln(L"   " + std::wstring(num) + L") " + worlds[i].stem().wstring() + L"   (" + fileDate(worlds[i]) + L")" + mark);
    }
    std::wstring a = ask(L"  Numero del mundo (Enter = cancelar): ");
    try {
        size_t n = std::stoul(a);
        if (n >= 1 && n <= worlds.size()) return worlds[n - 1];
    } catch (...) {}
    return {};
}

static void startFlow() {
    fs::path world = chooseWorld();
    if (world.empty()) return;
    g_cfg.lastWorld = world.stem().wstring();
    saveConfig(g_cfg);

    info(L"Respaldo automatico antes de iniciar...");
    backupWorld(world);

    // Si un mod falla al cargar, tModLoader desactiva mods y reescribe enabled.json,
    // lo que cambiaria tambien los mods de tu juego. Se guarda y se repone al terminar.
    fs::path enabledJson = worldsDir().parent_path() / L"Mods" / L"enabled.json";
    std::string enabledBefore = readFile(enabledJson);

    if (!g_server.start(g_cfg, world)) return;
    outln();
    outln(L"  Mundo: " + world.stem().wstring() + L"   Puerto: " + std::to_wstring(g_cfg.port) +
          L"   Lobby Steam: " + g_cfg.lobby);
    if (g_cfg.lobby == L"friends")
        outln(L"  Tus amigos entran desde Steam: Amigos > clic derecho en ti > Unirse a la partida.");
    outln(L"  Tu entras desde esta PC con: Multijugador > Unirse por IP > 127.0.0.1 : " + std::to_wstring(g_cfg.port));
    outln();
    serverSession();

    if (!enabledBefore.empty() && readFile(enabledJson) != enabledBefore) {
        std::ofstream f(enabledJson, std::ios::binary | std::ios::trunc);
        f.write(enabledBefore.data(), (std::streamsize)enabledBefore.size());
        info(L"El servidor cambio la lista de mods activados (algun mod fallo al cargar); la deje como estaba.");
    }
}

static void manualBackupFlow() {
    fs::path world = chooseWorld();
    if (!world.empty()) backupWorld(world);
}

static void configFlow() {
    while (true) {
        outln();
        outln(L"  Configuracion (" + configPath().wstring() + L")");
        outln(L"   1) Puerto:               " + std::to_wstring(g_cfg.port));
        outln(L"   2) Max. jugadores:       " + std::to_wstring(g_cfg.maxPlayers));
        outln(L"   3) Contrasena:           " + (g_cfg.password.empty() ? L"(ninguna)" : g_cfg.password));
        outln(L"   4) Lobby Steam:          " + g_cfg.lobby + L"   (friends / private / off)");
        outln(L"   5) Autoguardado (min):   " + std::to_wstring(g_cfg.autosaveMinutes) + L"   (0 = apagado)");
        outln(L"   6) Respaldos a guardar:  " + std::to_wstring(g_cfg.keepBackups));
        outln(L"   7) Carpeta tModLoader:   " + g_cfg.tmlPath);
        outln(L"   0) Volver");
        std::wstring a = ask(L"  Opcion: ");
        if (a.empty() || a == L"0") break;
        auto num = [](const std::wstring& s, int def) { try { return std::stoi(s); } catch (...) { return def; } };
        if (a == L"1") g_cfg.port = num(ask(L"  Puerto: "), g_cfg.port);
        else if (a == L"2") g_cfg.maxPlayers = std::clamp(num(ask(L"  Max. jugadores (1-255): "), g_cfg.maxPlayers), 1, 255);
        else if (a == L"3") g_cfg.password = ask(L"  Contrasena (Enter = sin contrasena): ");
        else if (a == L"4") {
            std::wstring v = lower(ask(L"  friends / private / off: "));
            if (v == L"friends" || v == L"private" || v == L"off") g_cfg.lobby = v;
        } else if (a == L"5") g_cfg.autosaveMinutes = std::max(0, num(ask(L"  Minutos (0 = apagado): "), g_cfg.autosaveMinutes));
        else if (a == L"6") g_cfg.keepBackups = std::max(1, num(ask(L"  Cuantos respaldos por mundo: "), g_cfg.keepBackups));
        else if (a == L"7") {
            std::wstring v = ask(L"  Ruta de la carpeta de tModLoader: ");
            if (!v.empty()) g_cfg.tmlPath = v;
        }
        saveConfig(g_cfg);
    }
}

int wmain(int argc, wchar_t** argv) {
    if (argc >= 4 && (std::wstring(argv[1]) == L"--enviar" || std::wstring(argv[1]) == L"--preparar")) {
        std::wstring text = std::wstring(argv[3]) == L"-" ? L"" : fromHex(argv[3]);
        return helperMain(argv[1], (DWORD)std::wcstoul(argv[2], nullptr, 10), text);
    }
    SetConsoleOutputCP(CP_UTF8);
    SetConsoleCP(CP_UTF8);
    SetConsoleTitleW(L"Servidor tModLoader");
    SetConsoleCtrlHandler(consoleHandler, TRUE);
    g_cfg = loadConfig();

    while (true) {
        outln();
        outln(L"  ===== Servidor tModLoader =====");
        outln(L"   1) Iniciar servidor");
        outln(L"   2) Respaldar un mundo ahora");
        outln(L"   3) Abrir carpeta de respaldos");
        outln(L"   4) Configuracion");
        outln(L"   0) Salir");
        std::wstring a = ask(L"  Opcion: ");
        if (a == L"1") startFlow();
        else if (a == L"2") manualBackupFlow();
        else if (a == L"3") {
            std::error_code ec;
            fs::create_directories(backupsDir(), ec);
            ShellExecuteW(nullptr, L"open", backupsDir().c_str(), nullptr, nullptr, SW_SHOWNORMAL);
        } else if (a == L"4") configFlow();
        else if (a == L"0") break;
        else if (a.empty()) {
            HANDLE h = GetStdHandle(STD_INPUT_HANDLE);
            DWORD mode;
            if (!GetConsoleMode(h, &mode)) break;  // entrada cerrada (modo prueba)
        }
    }
    return 0;
}
