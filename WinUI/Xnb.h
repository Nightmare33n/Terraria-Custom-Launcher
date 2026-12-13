#pragma once
// Texturas de Terraria (.xnb, comprimidas con LZX de XNA) leidas de la instalacion del usuario.

#include <cstdint>
#include <filesystem>
#include <optional>
#include <vector>

namespace fs = std::filesystem;

struct Texture {
    int width = 0;
    int height = 0;
    std::vector<uint8_t> rgba;  // RGBA sin premultiplicar
};

std::optional<Texture> loadXnbTexture(const fs::path& file);
bool savePng(const Texture& tex, const fs::path& file);

// Carpeta Content\Images de Terraria (Steam), o vacia si no esta.
fs::path terrariaImagesDir();
