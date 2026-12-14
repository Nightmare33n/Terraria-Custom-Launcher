#pragma once
// Encuentra juegos de Steam (tModLoader, Terraria) sin recorrer el disco: lee la carpeta de Steam
// del registro, su lista de bibliotecas (libraryfolders.vdf) y el appmanifest de cada juego.

#include <filesystem>
#include <optional>
#include <string>
#include <vector>

namespace fs = std::filesystem;

struct SteamLibrary {
    fs::path path;                    // carpeta de la biblioteca (contiene steamapps)
    std::vector<std::wstring> apps;   // IDs de juegos instalados ahi, segun Steam
};

// libraryfolders.vdf -> bibliotecas. Vacio si no se entiende.
std::vector<SteamLibrary> parseLibraryFolders(const std::string& vdf);
// appmanifest_<id>.acf -> "installdir" (nombre de la carpeta en steamapps\common).
std::optional<std::wstring> parseAcfInstallDir(const std::string& acf);
// Busca el juego en las bibliotecas: primero donde Steam dice que esta, luego en el resto.
// Devuelve steamapps\common\<installdir> solo si contiene marker.
std::optional<fs::path> findAppInLibraries(const std::vector<SteamLibrary>& libs, const std::wstring& appId,
                                           const std::wstring& defaultFolder, const std::wstring& marker);

// Busqueda completa en esta PC: registro de Steam + bibliotecas, desinstalador de Windows
// y rutas tipicas en cada disco fijo.
std::optional<fs::path> findTModLoaderInstall();  // app 1281930, contiene tModLoader.dll
std::optional<fs::path> findTerrariaInstall();    // app 105600, contiene Terraria.exe
