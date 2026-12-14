#pragma once
// Instancias separadas de tModLoader (-tmlsavedirectory) creadas desde un .tmpack.

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "Junction.h"
#include "Pack.h"

namespace fs = std::filesystem;

fs::path instancesDir();  // Documents\TerrariaServerManager\Instancias
std::wstring safeFolderName(const std::wstring& name);

struct Instance {
    std::wstring name;
    fs::path dir;
    PackManifest manifest;
    bool incomplete = false;
    std::vector<std::wstring> missingMods;  // nombres de mods que no se pudieron bajar
    uint64_t sizeBytes = 0;                 // tamano en disco de la instancia
};

std::vector<Instance> listInstances();

enum class ExistingAction { Replace, Update };

struct ImportReport {
    Instance instance;
    std::vector<std::wstring> changedVersions;  // "Nombre (hash distinto al del pack)"
    std::vector<std::wstring> failed;           // IDs del Workshop que no se pudieron bajar
    std::vector<std::wstring> incompatible;     // bajados, pero sin version para tu tModLoader
    bool tmlMismatch = false;
};

// Si la instancia ya existe y no se indica accion: nullopt con *error == L"EXISTE".
std::optional<ImportReport> importPack(const fs::path& tmpack, std::optional<ExistingAction> existing,
                                       Progress progress, std::wstring* error);
ImportReport repairInstance(const Instance& inst, Progress progress);

std::vector<fs::path> mainPlayers();
bool copyPlayerToInstance(const fs::path& plr, const Instance& inst);
bool deleteInstance(const Instance& inst);
// true solo si dir es una carpeta directamente dentro de Instancias (no ".", "..", ni fuera).
bool isInstanceFolder(const fs::path& dir);

// true si el juego o un servidor tienen archivos de la instancia abiertos.
bool instanceInUse(const Instance& inst);

// Vuelve a empaquetar una instancia como .tmpack (mismos mods incrustados y referencias al Workshop).
bool exportInstance(const Instance& inst, const fs::path& outFile, std::wstring* error);

// ---------------------------------------------------------------- lado servidor (feat/instancias)
// <inst>\Servidor: Mods (+ enabled.json) y ModConfigs propios del servidor; Worlds es una union NTFS
// a <inst>\Worlds (los mundos se comparten con el cliente de la instancia, sin copias). Sin Players.
fs::path serverSaveDir(const Instance& inst);
bool hasServerSide(const Instance& inst);
// Crea el lado servidor. copyClientMods: parte de los Mods/enabled.json/ModConfigs del cliente.
bool createServerSide(const Instance& inst, bool copyClientMods, std::wstring* error);
// Rehace la union Servidor\Worlds si falta o apunta a otro sitio (p. ej. se movio la carpeta).
bool ensureServerWorldsLink(const Instance& inst);
// -tmlsavedirectory para hostear: Servidor si existe; si no, la carpeta del cliente (como antes).
fs::path hostSaveDir(const Instance& inst);
// true si un servidor con -tmlsavedirectory saveDir usa la instancia instDir (cliente o Servidor).
bool saveDirBelongsTo(const fs::path& saveDir, const fs::path& instDir);
// Guardas puras: true solo para <root>\<instancia> / <root>\<instancia>\Servidor.
bool isInstanceFolderIn(const fs::path& dir, const fs::path& root);
bool isServerSideFolder(const fs::path& dir, const fs::path& root);
// Borra solo el lado servidor; nunca entra en la union de mundos. root: carpeta Instancias (inyectable).
bool deleteServerSide(const Instance& inst, const fs::path& root);
bool deleteServerSide(const Instance& inst);
bool deleteInstance(const Instance& inst, const fs::path& root);
// Personajes (.plr) de una carpeta de guardado (Principal o instancia).
std::vector<fs::path> playersIn(const fs::path& saveDir);
// Cantidad de .tmod en una carpeta Mods.
size_t countModsIn(const fs::path& modsDir);
