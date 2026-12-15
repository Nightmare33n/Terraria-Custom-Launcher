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

// Filtros de la pagina "Explorar" del Workshop.
struct WorkshopQuery {
    std::wstring text;                 // vacio = sin busqueda por texto
    std::wstring sort = L"trend";      // relevance | trend | totaluniquesubscribers | mostrecent | lastupdated
    int days = 7;                      // solo para trend: 1, 7, 30, 90, 180, 365 o -1 (siempre)
    std::wstring category;             // etiqueta del Workshop ("new content", "quality of life"...); vacio = todas
    std::wstring side;                 // "Both" | "Client" | "Server" | "NoSync"; vacio = todos
    bool only144 = true;               // solo mods para tModLoader 1.4.4 (los actuales)
    int page = 1;
};
std::wstring workshopBrowsePath(const WorkshopQuery& q);

// Buscar un mod suelto en el Workshop por su nombre (para mods sin id conocido).
// "ParticleLibrary" -> "Particle Library"
std::wstring splitCamelCase(const std::wstring& name);
// minusculas y solo letras/numeros: "Summoners' Association" -> "summonersassociation"
std::wstring normalizeModTitle(const std::wstring& title);
// El resultado cuyo titulo coincide con el nombre visible o el interno (exacto, o empieza igual).
// nullopt si ninguno se parece: mejor no actualizar que bajar otro mod.
std::optional<std::wstring> pickWorkshopMatch(const std::vector<WorkshopItem>& results, const std::wstring& displayName,
                                              const std::wstring& internalName);

// GET a steamcommunity.com (User-Agent generico, sin datos del usuario). nullopt + error si fallo.
std::optional<std::vector<WorkshopItem>> fetchWorkshopSearch(const std::wstring& query, std::wstring* error);
std::optional<std::vector<WorkshopItem>> fetchWorkshopSearch(const WorkshopQuery& q, std::wstring* error);
