#pragma once
// Actualizaciones desde GitHub Releases (Nightmare33n/Terraria-Custom-Launcher).

#include <filesystem>
#include <optional>
#include <string>

#include "Pack.h"  // Progress

namespace fs = std::filesystem;

constexpr const wchar_t* kAppVersion = L"1.0.1";
constexpr const wchar_t* kRepo = L"Nightmare33n/Terraria-Custom-Launcher";

struct ReleaseInfo {
    std::wstring version;  // sin la "v"
    std::wstring notes;
    std::wstring zipUrl;
    std::wstring shaUrl;
};

// JSON de /repos/{repo}/releases/latest. nullopt si falta el zip o su .sha256.
std::optional<ReleaseInfo> parseLatestRelease(const std::wstring& json);
// Plan B sin la API (que limita 60 consultas/hora por IP): la URL a la que redirige
// github.com/{repo}/releases/latest (".../releases/tag/v1.2.3"). Arma las URLs de descarga
// con el nombre fijo de los archivos. nullopt si la URL no es de una release de kRepo.
std::optional<ReleaseInfo> releaseFromTagUrl(const std::wstring& location);
std::optional<ReleaseInfo> fetchLatestReleaseFromWeb(std::wstring* error);  // solo el plan B
std::optional<ReleaseInfo> fetchLatestRelease(std::wstring* error);
bool isNewer(const std::wstring& remote, const std::wstring& local);

// Descarga el zip y su .sha256, verifica y descomprime en una carpeta temporal (stagingDir).
bool downloadAndStage(const ReleaseInfo& rel, fs::path& stagingDir, Progress progress, std::wstring* error);

// true si dir parece la carpeta de la app (contiene su .exe): el aplicador solo escribe ahi.
bool looksLikeAppDir(const fs::path& dir);

// Escribe el script que espera a que termine pid, copia staging sobre appDir y (si relaunch no esta vacio) lo abre.
fs::path writeApplyScript(const fs::path& staging, const fs::path& appDir, unsigned long pid, const fs::path& relaunch);
// Lanza ese script oculto. La app debe cerrarse despues.
bool launchApplyScript(const fs::path& script);
