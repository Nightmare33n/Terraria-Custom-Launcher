#pragma once
// Mods instalados por perfil (juego normal o instancia): listar, activar/desactivar e instalar desde el Workshop.

#include <filesystem>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "ModResolver.h"
#include "Pack.h"  // Progress

namespace fs = std::filesystem;

struct Config;

// Un lugar con mods. Otras partes de la app pueden agregar perfiles (p. ej. carpetas de servidor).
struct ModProfile {
    std::wstring name;                    // para mostrar
    fs::path modsDir;                     // contiene los .tmod sueltos y enabled.json
    std::optional<fs::path> workshopDir;  // Workshop que carga este perfil (solo el juego normal)
    std::optional<fs::path> saveDir;      // -tmlsavedirectory de tModLoader; nullopt = juego normal
};

// steamapps\workshop\content\1281930 de la biblioteca donde esta tModLoader.
fs::path steamWorkshopDir(const Config& cfg);
// "Principal" (juego normal + Workshop) y una por cada instancia.
std::vector<ModProfile> defaultModProfiles(const Config& cfg);

struct InstalledMod {
    std::wstring name;         // nombre interno
    std::wstring displayName;  // del Info del mod (o el nombre interno)
    std::wstring version;
    std::wstring workshopId;   // si se conoce
    fs::path file;             // el .tmod que cargaria tModLoader
    ModSource source = ModSource::Local;
    bool enabled = false;
    bool compatible = true;     // false: ningun archivo sirve para esta version de tModLoader
    std::wstring localVersion;  // version de la copia suelta en Mods (si hay)
    std::wstring newerVersion;  // la copia suelta es mas vieja que esta version del Workshop
    fs::path newerFile;         // .tmod de esa version mas nueva
};

// Todos los .tmod del perfil (+ su Workshop), uno por nombre interno; gana el mismo que elegiria ModResolver.
// referenceWorkshopDir: donde buscar versiones mas nuevas de las copias sueltas (la carpeta del Workshop de Steam).
std::vector<InstalledMod> listInstalledMods(const ModProfile& p, const std::wstring& tmlVersion,
                                            const fs::path& referenceWorkshopDir);

// enabled.json como lo escribe tModLoader: arreglo con sangria de 2 espacios y CRLF.
std::string formatEnabledJson(const std::vector<std::wstring>& names, bool trailingNewline);
// Agrega o quita un nombre conservando el orden del resto. false si no se pudo escribir.
bool setModEnabled(const fs::path& enabledJson, const std::wstring& name, bool enabled);

// ---------------------------------------------------------------- procesos de tModLoader

// true si esa linea de comandos es tModLoader (juego o servidor) usando ese perfil.
bool commandLineUsesProfile(const std::wstring& cmdLine, const std::optional<fs::path>& saveDir);
std::vector<std::wstring> runningCommandLines();
bool profileInUse(const ModProfile& p);

// ---------------------------------------------------------------- instalar

struct ModInstallResult {
    std::wstring name;
    std::wstring version;
    bool alreadyInstalled = false;  // ya habia una copia igual o mas nueva: solo se activo
    fs::path backupDir;             // donde quedo la copia vieja (vacio si no hubo)
};

// <modsDir>\..\Respaldo_mods\<fecha>
fs::path modsBackupDir(const ModProfile& p);

// Copia el .tmod a Mods del perfil (la copia vieja del mismo mod va antes al respaldo) y lo activa.
// Se niega si tModLoader esta usando el perfil.
std::optional<ModInstallResult> installTmodIntoProfile(const fs::path& tmod, const ModProfile& p, std::wstring* error);

struct WorkshopCacheEntry {
    std::wstring name;
    std::wstring version;
};

// ---------------------------------------------------------------- actualizar todo

// Un mod suelto del perfil que se puede actualizar desde el Workshop.
struct ProfileUpdateItem {
    std::wstring name;     // nombre interno
    std::wstring id;       // id del Workshop
    std::wstring version;  // version instalada
    bool enabled = false;  // se respeta: actualizar no activa ni desactiva
};
// Copias sueltas (no las del Workshop de Steam, que Steam ya actualiza) con id conocido.
std::vector<ProfileUpdateItem> planProfileUpdate(const std::vector<InstalledMod>& mods,
                                                 const std::map<std::wstring, std::wstring>& nameToId);
struct ProfileUpdateResult {
    std::vector<std::wstring> updated;   // "Nombre 1.0 -> 1.1"
    std::vector<std::wstring> upToDate;  // ya tenian la ultima
    std::vector<std::wstring> failed;    // no se pudo bajar o instalar
    std::map<std::wstring, WorkshopCacheEntry> confirmed;  // id -> mod que de verdad es (para recordarlo)
};
// Instala lo bajado (id -> carpeta del item) que sea mas nuevo que lo instalado.
ProfileUpdateResult applyWorkshopUpdates(const ModProfile& p, const std::vector<ProfileUpdateItem>& plan,
                                         const std::map<std::wstring, fs::path>& downloaded,
                                         const std::wstring& tmlVersion);
// Baja todo con SteamCMD en una sola tanda y aplica.
ProfileUpdateResult updateProfileFromWorkshop(const ModProfile& p, const std::vector<ProfileUpdateItem>& plan,
                                              const std::wstring& tmlVersion, Progress progress);

// Cache de "id del Workshop -> nombre interno / version" de lo ya bajado.
using WorkshopCache = std::map<std::wstring, WorkshopCacheEntry>;
fs::path workshopCachePath();  // %LOCALAPPDATA%\TerrariaCustomLauncher\cache\workshop.json
fs::path modIconCacheDir();    // %LOCALAPPDATA%\TerrariaCustomLauncher\cache\icons
WorkshopCache loadWorkshopCache(const fs::path& file);
bool saveWorkshopCache(const fs::path& file, const WorkshopCache& cache);
// id -> nombre de los items de una carpeta del Workshop (las carpetas se llaman como el id).
WorkshopCache workshopCacheFromFolder(const fs::path& workshopDir, const std::wstring& tmlVersion);

// Baja el item con SteamCMD, elige la version para esta tModLoader y lo instala en el perfil.
std::optional<ModInstallResult> installWorkshopItem(const std::wstring& id, const ModProfile& p,
                                                    const std::wstring& tmlVersion, const fs::path& cacheFile,
                                                    Progress progress, std::wstring* error);
