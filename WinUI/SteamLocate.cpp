#include "SteamLocate.h"

#include <windows.h>

#include <algorithm>
#include <fstream>
#include <iterator>

namespace {

std::wstring fromUtf8(const std::string& s) {
    if (s.empty()) return {};
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
    return w;
}

// Tokens de un archivo KeyValues de Valve: cadenas entre comillas (con escapes \\ y \") y llaves.
struct Token {
    enum Kind { Str, Open, Close } kind;
    std::string text;
};

bool tokenize(const std::string& s, std::vector<Token>& out) {
    for (size_t i = 0; i < s.size();) {
        char c = s[i];
        if (c == '"') {
            std::string v;
            ++i;
            bool closed = false;
            while (i < s.size()) {
                char d = s[i++];
                if (d == '\\' && i < s.size()) { v += s[i++]; continue; }
                if (d == '"') { closed = true; break; }
                v += d;
            }
            if (!closed) return false;
            out.push_back({Token::Str, std::move(v)});
        } else if (c == '{') { out.push_back({Token::Open, {}}); ++i; }
        else if (c == '}') { out.push_back({Token::Close, {}}); ++i; }
        else if (c == '/' && i + 1 < s.size() && s[i + 1] == '/') { while (i < s.size() && s[i] != '\n') ++i; }
        else ++i;  // espacios y saltos de linea
    }
    return true;
}

std::string readSmallFile(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    if (!f) return {};
    std::string s((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    return s.size() > (4u << 20) ? std::string() : s;
}

bool hasMarker(const fs::path& dir, const std::wstring& marker) {
    std::error_code ec;
    return fs::is_regular_file(dir / marker, ec);
}

std::wstring regString(HKEY root, const wchar_t* key, const wchar_t* value) {
    wchar_t buf[1024];
    DWORD size = sizeof(buf);
    if (RegGetValueW(root, key, value, RRF_RT_REG_SZ | RRF_RT_REG_EXPAND_SZ, nullptr, buf, &size) != ERROR_SUCCESS) return {};
    return buf;
}

// Carpetas de Steam conocidas: registro del usuario y de la maquina, sin duplicados.
std::vector<fs::path> steamRoots() {
    std::vector<fs::path> roots;
    auto add = [&](const std::wstring& p) {
        if (p.empty()) return;
        fs::path path = fs::path(p).lexically_normal();
        for (auto& r : roots)
            if (_wcsicmp(r.c_str(), path.c_str()) == 0) return;
        roots.push_back(path);
    };
    add(regString(HKEY_CURRENT_USER, L"Software\\Valve\\Steam", L"SteamPath"));
    add(regString(HKEY_LOCAL_MACHINE, L"SOFTWARE\\WOW6432Node\\Valve\\Steam", L"InstallPath"));
    add(regString(HKEY_LOCAL_MACHINE, L"SOFTWARE\\Valve\\Steam", L"InstallPath"));
    return roots;
}

std::optional<fs::path> findSteamApp(const std::wstring& appId, const std::wstring& defaultFolder, const std::wstring& marker) {
    // 1) Bibliotecas que Steam conoce (registro -> libraryfolders.vdf).
    std::vector<SteamLibrary> libs;
    for (auto& root : steamRoots()) {
        libs.push_back({root, {}});
        auto more = parseLibraryFolders(readSmallFile(root / L"steamapps" / L"libraryfolders.vdf"));
        libs.insert(libs.end(), more.begin(), more.end());
    }
    if (auto r = findAppInLibraries(libs, appId, defaultFolder, marker)) return r;

    // 2) Desinstalador de Windows: "Steam App <id>".
    std::wstring key = L"SOFTWARE\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\Steam App " + appId;
    for (HKEY root : {HKEY_LOCAL_MACHINE, HKEY_CURRENT_USER}) {
        std::wstring loc = regString(root, key.c_str(), L"InstallLocation");
        if (!loc.empty() && hasMarker(loc, marker)) return fs::path(loc);
    }
    std::wstring wow = L"SOFTWARE\\WOW6432Node\\Microsoft\\Windows\\CurrentVersion\\Uninstall\\Steam App " + appId;
    std::wstring loc = regString(HKEY_LOCAL_MACHINE, wow.c_str(), L"InstallLocation");
    if (!loc.empty() && hasMarker(loc, marker)) return fs::path(loc);

    // 3) Rutas tipicas en cada disco fijo (sin recorrer el disco).
    std::vector<SteamLibrary> guesses;
    DWORD drives = GetLogicalDrives();
    for (int d = 0; d < 26; ++d) {
        if (!(drives & (1u << d))) continue;
        std::wstring letter = std::wstring(1, wchar_t(L'A' + d)) + L":\\";
        if (GetDriveTypeW(letter.c_str()) != DRIVE_FIXED) continue;
        for (const wchar_t* sub : {L"Program Files (x86)\\Steam", L"Program Files\\Steam", L"SteamLibrary", L"Steam",
                                   L"Games\\Steam", L"Games\\SteamLibrary"})
            guesses.push_back({fs::path(letter) / sub, {}});
    }
    return findAppInLibraries(guesses, appId, defaultFolder, marker);
}

}  // namespace

std::vector<SteamLibrary> parseLibraryFolders(const std::string& vdf) {
    std::vector<Token> t;
    if (!tokenize(vdf, t)) return {};
    std::vector<SteamLibrary> libs;
    // Estructura: "libraryfolders" { "<n>" { "path" "<ruta>" ... "apps" { "<id>" "<tamano>" ... } } ... }
    size_t i = 0;
    while (i < t.size() && t[i].kind != Token::Open) ++i;
    if (i >= t.size()) return {};
    ++i;
    while (i + 1 < t.size() && t[i].kind == Token::Str && t[i + 1].kind == Token::Open) {
        i += 2;
        SteamLibrary lib;
        int depth = 1;
        while (i < t.size() && depth > 0) {
            if (t[i].kind == Token::Close) { --depth; ++i; continue; }
            if (t[i].kind == Token::Open) { ++depth; ++i; continue; }
            // clave
            const std::string& key = t[i].text;
            if (i + 1 < t.size() && t[i + 1].kind == Token::Str) {
                if (depth == 1 && key == "path") lib.path = fs::path(fromUtf8(t[i + 1].text));
                i += 2;
            } else if (i + 1 < t.size() && t[i + 1].kind == Token::Open) {
                if (depth == 1 && key == "apps") {
                    i += 2;
                    while (i + 1 < t.size() && t[i].kind == Token::Str && t[i + 1].kind == Token::Str) {
                        lib.apps.push_back(fromUtf8(t[i].text));
                        i += 2;
                    }
                    if (i < t.size() && t[i].kind == Token::Close) ++i;
                } else {
                    ++depth;
                    i += 2;
                }
            } else {
                ++i;
            }
        }
        if (!lib.path.empty()) libs.push_back(std::move(lib));
    }
    return libs;
}

std::optional<std::wstring> parseAcfInstallDir(const std::string& acf) {
    std::vector<Token> t;
    if (!tokenize(acf, t)) return std::nullopt;
    for (size_t i = 0; i + 1 < t.size(); ++i)
        if (t[i].kind == Token::Str && t[i + 1].kind == Token::Str && _stricmp(t[i].text.c_str(), "installdir") == 0 &&
            !t[i + 1].text.empty())
            return fromUtf8(t[i + 1].text);
    return std::nullopt;
}

std::optional<fs::path> findAppInLibraries(const std::vector<SteamLibrary>& libs, const std::wstring& appId,
                                           const std::wstring& defaultFolder, const std::wstring& marker) {
    auto tryLib = [&](const fs::path& lib) -> std::optional<fs::path> {
        fs::path apps = lib / L"steamapps";
        std::error_code ec;
        if (!fs::is_directory(apps, ec)) return std::nullopt;
        if (auto dir = parseAcfInstallDir(readSmallFile(apps / (L"appmanifest_" + appId + L".acf")))) {
            fs::path p = apps / L"common" / *dir;
            if (hasMarker(p, marker)) return p;
        }
        fs::path p = apps / L"common" / defaultFolder;
        if (hasMarker(p, marker)) return p;
        return std::nullopt;
    };
    // Primero donde Steam dice que esta el juego; despues el resto.
    for (int pass = 0; pass < 2; ++pass)
        for (auto& lib : libs) {
            bool listed = std::find(lib.apps.begin(), lib.apps.end(), appId) != lib.apps.end();
            if ((pass == 0) != listed) continue;
            if (auto r = tryLib(lib.path)) return r;
        }
    return std::nullopt;
}

std::optional<fs::path> findTModLoaderInstall() { return findSteamApp(L"1281930", L"tModLoader", L"tModLoader.dll"); }
std::optional<fs::path> findTerrariaInstall() { return findSteamApp(L"105600", L"Terraria", L"Terraria.exe"); }
