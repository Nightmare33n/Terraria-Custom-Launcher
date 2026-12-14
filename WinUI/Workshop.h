#pragma once
// Busqueda en el Workshop de Steam de tModLoader (app 1281930) leyendo la pagina publica de "Explorar".

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

struct WorkshopItem {
    std::wstring id;  // publishedfileid (solo digitos)
    std::wstring title;
    std::wstring previewUrl;
    std::wstring description;
    int64_t subscriptions = -1;  // -1 si la pagina no lo trae
};

// Saca los resultados del JSON que la pagina trae incrustado (con comillas escapadas \" o sin escapar).
std::vector<WorkshopItem> parseWorkshopSearch(const std::string& html);

// Ruta de steamcommunity.com: texto vacio = populares ("trend"); si no, busqueda por texto.
std::wstring workshopBrowsePath(const std::wstring& query);

// GET a steamcommunity.com (User-Agent generico, sin datos del usuario). nullopt + error si fallo.
std::optional<std::vector<WorkshopItem>> fetchWorkshopSearch(const std::wstring& query, std::wstring* error);
