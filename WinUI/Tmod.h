#pragma once
// Lectura de la cabecera de archivos .tmod y SHA-256 de archivos.

#include <filesystem>
#include <optional>
#include <string>

namespace fs = std::filesystem;

struct TmodInfo {
    std::wstring name;
    std::wstring version;
    std::wstring tmlVersion;
};

std::optional<TmodInfo> readTmodHeader(const fs::path& file);

// Hex en minusculas (64 caracteres); vacio si no se pudo leer.
std::wstring sha256File(const fs::path& file);
