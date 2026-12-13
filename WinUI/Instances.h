#pragma once
// Instancias separadas de tModLoader (-tmlsavedirectory) creadas desde un .tmpack.

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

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
