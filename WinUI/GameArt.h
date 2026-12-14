#pragma once
// Imagenes de mundos y personajes como las muestra el juego, a partir de las texturas de Terraria.

#include <filesystem>
#include <optional>
#include <string>

#include "GameFiles.h"
#include "Xnb.h"

namespace fs = std::filesystem;

// Nombre del icono del juego (Images/UI/<nombre>.xnb), p. ej. "IconHallowCrimsonFTW".
std::wstring worldIconName(const WorldInfo& w);
// "Grande · Experto · Carmesí · Hardmode" (textos traducidos).
std::wstring worldTagsText(const WorldInfo& w);
std::optional<Texture> renderWorldIcon(const WorldInfo& w, int scale = 2);
// Personaje de frente (cuadro quieto), capas teñidas con sus colores.
std::optional<Texture> renderPlayerPortrait(const PlayerInfo& p, int scale = 3);
// PNG en %LOCALAPPDATA%\TerrariaCustomLauncher\cache\<key>.png (se crea si falta).
std::optional<fs::path> cachedPng(const std::wstring& key, const std::optional<Texture>& tex);
fs::path artCacheDir();
