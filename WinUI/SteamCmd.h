#pragma once
// SteamCMD: descarga anonima de mods del Workshop de tModLoader (app 1281930).

#include <filesystem>
#include <map>
#include <string>
#include <vector>

#include "Pack.h"  // Progress

namespace fs = std::filesystem;

// Documents\TerrariaServerManager
fs::path managerRoot();
fs::path steamCmdDir();

bool ensureSteamCmd(Progress progress, std::wstring* error);

struct DownloadResult {
    std::map<std::wstring, fs::path> ok;  // id -> carpeta del item
    std::vector<std::wstring> failed;
};

DownloadResult downloadWorkshopItems(const std::vector<std::wstring>& ids, Progress progress);

// Cancela las descargas en curso (desde cualquier hilo). Se reinicia al empezar otra descarga.
void cancelDownloads();
