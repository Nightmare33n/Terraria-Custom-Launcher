#pragma once
// Logica del gestor (sin interfaz): configuracion, mundos, respaldos y control del servidor.

#include <atomic>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <windows.h>

namespace fs = std::filesystem;

struct Config {
    std::wstring tmlPath = L"C:\\Program Files (x86)\\Steam\\steamapps\\common\\tModLoader";
    int port = 7777;
    int maxPlayers = 8;
    std::wstring password;
    std::wstring connection = L"steam-friends";  // steam-friends | steam-private | ip
    bool highPriority = true;                     // prioridad "por encima de lo normal" para el servidor
    int autosaveMinutes = 15;          // 0 = apagado
    int keepBackups = 10;
    std::wstring lastWorld;
    std::wstring theme = L"system";  // system | light | dark | oled
    std::wstring language;           // es | en | ja | "" (= idioma de Windows)
    bool checkUpdates = true;
    bool ddnsEnabled = false;
    std::wstring ddnsDomain;       // subdominio de duckdns.org
    std::wstring ddnsTokenStored;  // token cifrado (DPAPI, base64)
    int ramLimitGB = 0;                 // tu tModLoader: 0 = sin limite
    std::wstring ramMode = L"normal";   // normal | performance | saving
};

Config loadConfig();
// Si cfg.tmlPath no contiene tModLoader.dll, lo busca (Steam/registro). true si cambio la ruta.
bool resolveTmlPath(Config& cfg);
Config parseConfig(const std::string& text);
std::string serializeConfig(const Config& c);
void saveConfig(const Config& c);
// Lee, cambia solo lo que toca y guarda (no pisa ajustes que otra parte de la app cambio).
void updateConfig(const std::function<void(Config&)>& change);
fs::path configPath();

fs::path worldsDir();
fs::path backupsDir();
// enabled.json del juego normal o de una instancia (-tmlsavedirectory).
fs::path enabledJsonPath(const std::optional<fs::path>& saveDir = std::nullopt);
// Repone enabled.json a 'before' si cambio. Vacia 'before' para que no se vuelva a reponer
// (los cambios posteriores son del usuario). true si lo repuso.
bool restoreEnabledIfChanged(const fs::path& enabledJson, std::string& before);
std::vector<fs::path> listWorlds();
std::vector<fs::path> listWorldsIn(const fs::path& dir);
std::wstring fileDate(const fs::path& p);

std::string readFile(const fs::path& p);
bool writeFile(const fs::path& p, const std::string& data);
std::wstring lower(std::wstring s);
std::wstring trim(const std::wstring& s);

// Mensajes para el registro de la ventana (se puede llamar desde cualquier hilo).
using LogFn = std::function<void(const std::wstring&)>;
void setLogger(LogFn fn);
void logInfo(const std::wstring& text);

bool backupWorld(const fs::path& world, int keep);

// Firewall de Windows: true si hay una regla de entrada activa que deja pasar a programa por TCP en el perfil
// de red actual (Privada/Publica/Dominio). Solo lee.
bool firewallAllowsInbound(const fs::path& program);
// Crea la regla (pide permiso de administrador con el aviso de Windows). true si quedo creada.
bool addFirewallRule(const fs::path& program, int port);

// Modo ayudante: este mismo exe con --enviar / --preparar teclea en la consola del servidor.
bool isHelperInvocation(int argc, wchar_t** argv);
// Al cerrar la ventana: si el proceso no termina en "ms", se termina solo (evita copias colgadas sin ventana).
void startExitWatchdog(unsigned long ms);
int helperMain(int argc, wchar_t** argv);

struct ServerOptions {
    fs::path world;                    // .wld a cargar (o a crear si createWorld)
    std::optional<fs::path> saveDir;   // instancia: -tmlsavedirectory + -steamworkshopfolder none
    bool createWorld = false;
    std::wstring worldName;
    int worldSize = 2;                 // 1 pequeno, 2 mediano, 3 grande
    int difficulty = 0;                // 0 clasico, 1 experto, 2 maestro, 3 viaje
    std::vector<std::pair<std::wstring, std::wstring>> env;  // variables extra (memoria de .NET)
};

class Server {
public:
    std::function<void()> onStarted;                  // ya se puede entrar
    std::function<void()> onExited;                   // el proceso termino
    std::function<void(const std::wstring&)> onLog;   // lineas utiles del log del servidor
    std::function<void(const std::wstring&)> onConsoleLine;  // texto exacto de la ventana del servidor (espejo)

    bool running() const { return running_; }
    bool started() const { return started_; }
    const fs::path& world() const { return world_; }

    ~Server();
    bool start(const Config& cfg, const ServerOptions& opts);
    DWORD priorityClass() const { return process_ ? GetPriorityClass(process_) : 0; }
    const fs::path& logFile() const { return logFile_; }
    // Procesos del servidor que siguen vivos (p. ej. submundos de SubworldLibrary).
    DWORD leftoverProcesses() const;
    DWORD pid() const { return pid_; }
    // RAM privada del servidor y sus submundos (0 si no esta corriendo).
    uint64_t memoryBytes() const;
    bool send(const std::wstring& command);  // bloquea ~100 ms: llamar fuera del hilo de la interfaz
    bool waitExit(DWORD ms);
    void kill();
    void cleanup();  // cuando ya termino

private:
    void watch();
    void pollLog();

    HANDLE process_ = nullptr;
    HANDLE job_ = nullptr;  // agrupa el servidor y sus procesos hijos (submundos)
    HANDLE mirrorProc_ = nullptr;  // ayudante que lee la consola del servidor
    std::thread mirrorReader_;
    void startMirror();
    void stopMirror();
    bool inJob_ = false;
    DWORD pid_ = 0;
    std::thread watcher_;
    std::atomic<bool> running_{false};
    std::atomic<bool> started_{false};
    fs::path world_;
    fs::path logsDir_;
    fs::file_time_type launchTime_;
    fs::path logFile_;
    std::uintmax_t logOffset_ = 0;
    std::string logPending_;
};

// Pide guardar y espera a que el archivo del mundo cambie (hasta 3 min).
bool saveAndWait(Server& server);
