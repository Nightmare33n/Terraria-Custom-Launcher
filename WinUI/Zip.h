#pragma once
// Zip con tar.exe de Windows (bsdtar).

#include <filesystem>

namespace fs = std::filesystem;

// Empaqueta el contenido de dir (sin la carpeta misma) en zip.
bool zipDirectory(const fs::path& dir, const fs::path& zip);
bool unzipTo(const fs::path& zip, const fs::path& dir);
