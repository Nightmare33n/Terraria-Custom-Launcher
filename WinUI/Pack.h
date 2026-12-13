#pragma once
// Formato .tmpack: zip con pack.json + estructura de modpack nativa de tModLoader.

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace fs = std::filesystem;

struct PackMod {
    std::wstring name;
    std::wstring version;
    std::wstring source;  // "workshop" | "embedded"
    std::wstring workshopId;
    std::wstring sha256;
    uint64_t size = 0;
};

struct PackManifest {
    int format = 1;
    std::wstring name;
    std::wstring version;
    std::wstring tmlVersion;
    std::wstring createdAt;
    std::vector<PackMod> mods;
};

using Progress = std::function<void(double fraction, const std::wstring& detail)>;

std::wstring manifestToJson(const PackManifest& m);
std::optional<PackManifest> manifestFromJson(const std::wstring& json);

// Exporta los mods activados del tModLoader normal.
bool exportPack(const std::wstring& name, const fs::path& outFile, Progress progress, std::wstring* error);

// Descomprime en extractDir y devuelve el manifiesto.
std::optional<PackManifest> readPack(const fs::path& tmpack, const fs::path& extractDir, std::wstring* error);
