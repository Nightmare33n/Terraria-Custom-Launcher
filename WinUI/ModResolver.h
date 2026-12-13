#pragma once
// Decide que archivo .tmod cargaria tModLoader para cada mod (carpeta Mods local o Workshop).

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace fs = std::filesystem;

enum class ModSource { Workshop, Local };

struct ResolvedMod {
    std::wstring name;
    std::wstring version;
    std::wstring workshopId;  // vacio si es local
    fs::path file;
    ModSource source = ModSource::Local;
};

// Compara versiones "1.2.10" por componentes numericos: <0, 0, >0.
int compareVersions(const std::wstring& a, const std::wstring& b);

// Version de tML instalada, p. ej. "2026.10.3.1" (config.json del usuario; si falta, tModLoader.dll).
std::wstring installedTmlVersion(const fs::path& tmlDir);

std::vector<std::wstring> readEnabledJson(const fs::path& file);

// Dentro de la carpeta de un item del Workshop (subcarpetas "YYYY.M"), el .tmod que cargaria esta tML.
std::optional<fs::path> pickWorkshopFile(const fs::path& itemDir, const std::wstring& tmlVersion);

std::vector<ResolvedMod> resolveMods(const std::vector<std::wstring>& names, const fs::path& modsDir,
                                     const fs::path& workshopDir, const std::wstring& tmlVersion,
                                     std::vector<std::wstring>* missing);
