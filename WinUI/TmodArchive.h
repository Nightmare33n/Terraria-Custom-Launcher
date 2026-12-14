#pragma once
// Contenido de un .tmod: tabla de archivos, extraer uno (icon.png, Info) e inflar DEFLATE crudo.

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace fs = std::filesystem;

struct TmodEntry {
    std::wstring path;
    uint32_t size = 0;            // sin comprimir
    uint32_t compressedSize = 0;  // igual a size si se guardo sin comprimir
    uint64_t offset = 0;          // posicion de los datos en el archivo
};

// Tras la cabecera: nombre, version, cantidad de archivos y por cada uno ruta + largo + largo comprimido.
std::optional<std::vector<TmodEntry>> readTmodEntries(const fs::path& file);
// Bytes de un archivo interno (inflado si venia comprimido). nullopt si no esta o esta danado.
std::optional<std::string> readTmodEntry(const fs::path& file, const std::wstring& path);

// DEFLATE crudo (sin cabecera zlib). expectedSize: tamano exacto que debe salir (0 = sin comprobar).
bool inflateRaw(const uint8_t* data, size_t size, std::string& out, size_t expectedSize = 0);

// Quita etiquetas de chat de Terraria: "[c/FF0000:Cala]mity" -> "Calamity"; "[i:123]" se quita.
std::wstring stripChatTags(const std::wstring& s);
// "displayName" del archivo Info (propiedades de compilacion). Vacio si no tiene.
std::wstring displayNameFromInfo(const std::string& info);
// Nombre para mostrar del mod (vacio si no se pudo leer).
std::wstring tmodDisplayName(const fs::path& file);

// icon.png del mod copiado a cacheDir\<key>.png (si ya existe se reutiliza). nullopt si el mod no trae icono.
std::optional<fs::path> cachedModIcon(const fs::path& tmod, const std::wstring& key, const fs::path& cacheDir);
