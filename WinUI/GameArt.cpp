#include "corepch.h"
#include "GameArt.h"
#include "Strings.h"

#include <algorithm>
#include <map>
#include <mutex>

namespace {

constexpr int kCellW = 40, kCellH = 56, kFrameH = 54;  // cuadro del jugador: 40x54 dentro de celdas de 40x56

// Capas del jugador (Player_<variante>_<capa>.xnb), como las numera el juego.
enum Layer {
    Head = 0, EyeWhites = 1, Eyes = 2, TorsoSkin = 3, Undershirt = 4, Hands = 5, Shirt = 6,
    ArmSkin = 7, ArmUndershirt = 8, ArmHand = 9, LegSkin = 10, Pants = 11, Shoes = 12
};

std::mutex g_texMutex;
std::map<std::wstring, std::optional<Texture>> g_texCache;

const std::optional<Texture>& texture(const std::wstring& name) {
    std::lock_guard<std::mutex> lock(g_texMutex);
    auto it = g_texCache.find(name);
    if (it != g_texCache.end()) return it->second;
    fs::path dir = terrariaImagesDir();
    auto t = dir.empty() ? std::nullopt : loadXnbTexture(dir / (name + L".xnb"));
    return g_texCache.emplace(name, std::move(t)).first->second;
}

// Copia la celda (cx, cy) de src sobre dst (40x54), tenida con color (multiplicar) y mezclando por alfa.
void blit(Texture& dst, const Texture& src, int cx, int cy, Rgb tint) {
    int sx0 = cx * kCellW, sy0 = cy * kCellH;
    for (int y = 0; y < kFrameH; y++) {
        int sy = sy0 + y;
        if (sy >= src.height) break;
        for (int x = 0; x < kCellW; x++) {
            int sx = sx0 + x;
            if (sx >= src.width) break;
            const uint8_t* s = &src.rgba[(sy * src.width + sx) * 4];
            if (s[3] == 0) continue;
            uint8_t* d = &dst.rgba[(y * dst.width + x) * 4];
            float a = s[3] / 255.f;
            uint8_t c[3] = {(uint8_t)(s[0] * tint.r / 255), (uint8_t)(s[1] * tint.g / 255), (uint8_t)(s[2] * tint.b / 255)};
            for (int k = 0; k < 3; k++) d[k] = (uint8_t)(c[k] * a + d[k] * (1 - a));
            d[3] = (uint8_t)std::min(255.f, s[3] + d[3] * (1 - a));
        }
    }
}

Texture scaled(const Texture& t, int scale) {
    if (scale <= 1) return t;
    Texture o;
    o.width = t.width * scale;
    o.height = t.height * scale;
    o.rgba.resize((size_t)o.width * o.height * 4);
    for (int y = 0; y < o.height; y++)
        for (int x = 0; x < o.width; x++)
            memcpy(&o.rgba[(y * o.width + x) * 4], &t.rgba[((y / scale) * t.width + x / scale) * 4], 4);
    return o;
}

}  // namespace

std::wstring worldIconName(const WorldInfo& w) {
    // Igual que el menu del juego: semilla "zenith" = todo; "drunk" = corrupcion y carmesi.
    if (w.zenith) return L"IconEverything";
    std::wstring n = L"Icon";
    if (w.hardMode) n += L"Hallow";
    if (w.drunk) return n + L"CorruptionCrimson";
    n += w.crimson ? L"Crimson" : L"Corruption";
    if (w.forTheWorthy) n += L"FTW";
    else if (w.notTheBees) n += L"NotTheBees";
    else if (w.anniversary) n += L"Anniversary";
    else if (w.dontStarve) n += L"DontStarve";
    else if (w.remix) n += L"Remix";
    else if (w.noTraps) n += L"Traps";
    return n;
}

std::optional<Texture> renderWorldIcon(const WorldInfo& w, int scale) {
    auto& t = texture(L"UI\\" + worldIconName(w));
    auto& base = t ? t : texture(L"UI\\Icon" + std::wstring(w.crimson ? L"Crimson" : L"Corruption"));
    if (!base) return std::nullopt;
    Texture icon = *base;
    if (icon.height > icon.width) {  // iconos animados: primer cuadro (cuadrado)
        icon.height = icon.width;
        icon.rgba.resize((size_t)icon.width * icon.height * 4);
    }
    return scaled(icon, scale);
}

std::optional<Texture> renderPlayerPortrait(const PlayerInfo& p, int scale) {
    if (p.skinVariant < 0 || p.skinVariant > 11) return std::nullopt;
    auto layer = [&](int id) -> const std::optional<Texture>& {
        return texture(L"Player_" + std::to_wstring(p.skinVariant) + L"_" + std::to_wstring(id));
    };
    if (!layer(Head) || !layer(TorsoSkin) || !layer(LegSkin)) return std::nullopt;
    Texture out;
    out.width = kCellW;
    out.height = kFrameH;
    out.rgba.assign((size_t)kCellW * kFrameH * 4, 0);
    const Rgb white{255, 255, 255};
    auto draw = [&](int id, int cx, int cy, Rgb tint) {
        if (auto& t = layer(id)) blit(out, *t, cx, cy, tint);
    };
    // Brazo de atras (laminas compuestas: fila 1, columna 2 = de pie)
    draw(ArmSkin, 2, 1, p.skinColor);
    draw(ArmUndershirt, 2, 1, p.underShirtColor);
    draw(ArmHand, 2, 1, p.skinColor);
    // Piernas (primer cuadro)
    draw(LegSkin, 0, 0, p.skinColor);
    draw(Pants, 0, 0, p.pantsColor);
    draw(Shoes, 0, 0, p.shoeColor);
    // Torso (celda 0,0)
    draw(TorsoSkin, 0, 0, p.skinColor);
    draw(Shirt, 0, 0, p.shirtColor);
    // Cabeza, ojos y pelo
    draw(Head, 0, 0, p.skinColor);
    draw(EyeWhites, 0, 0, white);
    draw(Eyes, 0, 0, p.eyeColor);
    if (auto& hair = texture(L"Player_Hair_" + std::to_wstring(p.hair + 1))) blit(out, *hair, 0, 0, p.hairColor);
    // Brazo de adelante (fila 0, columna 2) y hombro de la camisa (fila 2, columna 0)
    draw(ArmSkin, 2, 0, p.skinColor);
    draw(Undershirt, 2, 0, p.underShirtColor);
    draw(Hands, 2, 0, p.skinColor);
    draw(Shirt, 0, 2, p.shirtColor);
    return scaled(out, scale);
}

fs::path artCacheDir() {
    PWSTR local = nullptr;
    fs::path p;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &local))) p = local;
    CoTaskMemFree(local);
    return p / L"TerrariaCustomLauncher" / L"cache";
}

std::optional<fs::path> cachedPng(const std::wstring& key, const std::optional<Texture>& tex) {
    std::wstring safe;
    for (wchar_t c : key) safe.push_back(iswalnum(c) || c == L'-' || c == L'_' ? c : L'_');
    fs::path file = artCacheDir() / (safe + L".png");
    std::error_code ec;
    if (fs::exists(file, ec)) return file;
    if (!tex || !savePng(*tex, file)) return std::nullopt;
    return file;
}

std::wstring worldTagsText(const WorldInfo& w) {
    const char* size = w.width >= 8400 ? "world.size.large" : w.width >= 6400 ? "world.size.medium" : "world.size.small";
    std::wstring t = tr(size) + L" \u00b7 " + tr(("world.mode." + std::to_string(w.gameMode)).c_str()) + L" \u00b7 " +
                     tr(w.crimson ? "world.crimson" : "world.corruption");
    if (w.hardMode) t += L" \u00b7 " + tr("world.hardmode");
    return t;
}
