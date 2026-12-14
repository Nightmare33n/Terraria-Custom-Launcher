#pragma once
// Uniones de directorio NTFS (junctions) y recorridos/borrados que nunca entran en ellas.
// Una union no necesita permisos de administrador (a diferencia de los enlaces simbolicos).

#include <cstdint>
#include <filesystem>
#include <functional>
#include <optional>

namespace fs = std::filesystem;

// Crea link (no debe existir, o ser una carpeta vacia) apuntando a target (carpeta que debe existir).
bool createJunction(const fs::path& link, const fs::path& target);
// Destino de la union, o nullopt si link no es una union.
std::optional<fs::path> junctionTarget(const fs::path& link);
// Quita solo la union (nunca toca el contenido del destino). false si link no es una union.
bool removeJunction(const fs::path& link);
// true si p (sin seguirlo) es una union o un enlace simbolico. Los marcadores de OneDrive no cuentan.
bool isReparsePoint(const fs::path& p);

// Borra dir con todo su contenido. Las uniones/enlaces que encuentre se quitan como enlaces:
// jamas se entra en ellas ni se borra lo que haya en su destino.
bool removeTreeNoFollow(const fs::path& dir);
// Llama fn por cada archivo normal bajo dir sin entrar en uniones/enlaces. fn devuelve false para parar.
void forEachFileNoFollow(const fs::path& dir, const std::function<bool(const fs::path&)>& fn);
uint64_t treeSizeNoFollow(const fs::path& dir);
