#pragma once
// Datos de mundos (.wld) y personajes (.plr) de Terraria, solo lectura.

#include <cstdint>
#include <filesystem>
#include <optional>
#include <string>

namespace fs = std::filesystem;

struct WorldInfo {
    std::wstring name;
    int width = 0, height = 0;  // tiles (4200/6400/8400)
    int gameMode = 0;            // 0 clasico, 1 experto, 2 maestro, 3 viaje
    bool crimson = false;
    bool hardMode = false;
    bool drunk = false, forTheWorthy = false, anniversary = false, dontStarve = false;
    bool notTheBees = false, remix = false, noTraps = false, zenith = false;
};

struct Rgb {
    uint8_t r = 0, g = 0, b = 0;
};

struct PlayerInfo {
    std::wstring name;
    int difficulty = 0;  // 0 softcore, 1 mediumcore, 2 hardcore, 3 viaje
    int64_t playTimeTicks = 0;
    int hair = 0;
    int skinVariant = 0;
    int lifeMax = 0, manaMax = 0;
    Rgb hairColor, skinColor, eyeColor, shirtColor, underShirtColor, pantsColor, shoeColor;
};

std::optional<WorldInfo> readWorldInfo(const fs::path& wld);
std::optional<PlayerInfo> readPlayerInfo(const fs::path& plr);
