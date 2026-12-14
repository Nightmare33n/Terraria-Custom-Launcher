#pragma once
// Memoria de tModLoader (.NET 8): limite de RAM y modo del recolector, via variables de entorno
// al arrancar el proceso (no se toca la instalacion de tModLoader).

#include <windows.h>

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <utility>
#include <vector>

namespace fs = std::filesystem;

struct MemorySettings {
    int limitGB = 0;                 // 0 = sin limite
    std::wstring mode = L"normal";   // normal | performance | saving
};
using EnvVars = std::vector<std::pair<std::wstring, std::wstring>>;

// Variables de .NET para esos ajustes (vacio = como siempre).
EnvVars memoryEnvVars(const MemorySettings& s);
// Bloque de entorno para CreateProcessW (CREATE_UNICODE_ENVIRONMENT): el actual + cambios, ordenado.
std::wstring makeEnvironmentBlock(const std::vector<std::wstring>& current, const EnvVars& overrides);
std::vector<std::wstring> currentEnvironment();

// launcher.ini de una instancia (claves ram_limite_gb y ram_modo).
MemorySettings parseMemorySettings(const std::string& ini);
std::string serializeMemorySettings(const MemorySettings& s);
// saveDir = carpeta de la instancia (o su Servidor); nullopt = tu tModLoader (servidor.ini).
MemorySettings loadMemorySettings(const std::optional<fs::path>& saveDir);
bool saveMemorySettings(const std::optional<fs::path>& saveDir, const MemorySettings& s);

// Linea de consola/log que indica que .NET se quedo sin memoria.
bool looksLikeOutOfMemory(const std::wstring& line);
// Memoria privada de un proceso / de todos los procesos de un Job.
uint64_t processPrivateBytes(DWORD pid);
uint64_t jobPrivateBytes(HANDLE job);
// "3.2 GB" / "850 MB"
std::wstring formatMemory(uint64_t bytes);
