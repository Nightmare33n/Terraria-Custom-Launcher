#include "corepch.h"
#include "Pack.h"

#include <fstream>
#include <iterator>

#include "Core.h"
#include "ModResolver.h"
#include "Tmod.h"
#include "Zip.h"

using namespace winrt::Windows::Data::Json;

// ---------------------------------------------------------------- JSON

static std::wstring str(const JsonObject& o, const wchar_t* key) {
    if (!o.HasKey(key)) return L"";
    auto v = o.GetNamedValue(key);
    return v.ValueType() == JsonValueType::String ? std::wstring(v.GetString()) : L"";
}

static double num(const JsonObject& o, const wchar_t* key, double def) {
    if (!o.HasKey(key)) return def;
    auto v = o.GetNamedValue(key);
    return v.ValueType() == JsonValueType::Number ? v.GetNumber() : def;
}

std::wstring manifestToJson(const PackManifest& m) {
    JsonObject o;
    o.SetNamedValue(L"format", JsonValue::CreateNumberValue(m.format));
    o.SetNamedValue(L"name", JsonValue::CreateStringValue(m.name));
    o.SetNamedValue(L"version", JsonValue::CreateStringValue(m.version));
    o.SetNamedValue(L"tmlVersion", JsonValue::CreateStringValue(m.tmlVersion));
    o.SetNamedValue(L"createdAt", JsonValue::CreateStringValue(m.createdAt));
    JsonArray mods;
    for (auto& mod : m.mods) {
        JsonObject j;
        j.SetNamedValue(L"name", JsonValue::CreateStringValue(mod.name));
        j.SetNamedValue(L"version", JsonValue::CreateStringValue(mod.version));
        j.SetNamedValue(L"source", JsonValue::CreateStringValue(mod.source));
        if (!mod.workshopId.empty()) j.SetNamedValue(L"workshopId", JsonValue::CreateStringValue(mod.workshopId));
        j.SetNamedValue(L"sha256", JsonValue::CreateStringValue(mod.sha256));
        j.SetNamedValue(L"size", JsonValue::CreateNumberValue((double)mod.size));
        mods.Append(j);
    }
    o.SetNamedValue(L"mods", mods);
    return std::wstring(o.Stringify());
}

// Nombre interno de mod de tML: letras, numeros y _ (evita rutas como ..\ o C:\ al armar <nombre>.tmod).
static bool validModName(const std::wstring& n) {
    if (n.empty() || n.size() > 64) return false;
    for (wchar_t c : n)
        if (!((c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z') || (c >= L'0' && c <= L'9') || c == L'_')) return false;
    return true;
}

// ID del Workshop: solo digitos (va en la linea de comandos de SteamCMD).
static bool validWorkshopId(const std::wstring& id) {
    if (id.empty() || id.size() > 20) return false;
    for (wchar_t c : id)
        if (c < L'0' || c > L'9') return false;
    return true;
}

std::optional<PackManifest> manifestFromJson(const std::wstring& json) {
    JsonObject o;
    if (!JsonObject::TryParse(json, o)) return std::nullopt;
    PackManifest m;
    m.format = (int)num(o, L"format", 0);
    if (m.format != 1) return std::nullopt;
    m.name = str(o, L"name");
    m.version = str(o, L"version");
    m.tmlVersion = str(o, L"tmlVersion");
    m.createdAt = str(o, L"createdAt");
    if (m.name.empty() || !o.HasKey(L"mods") || o.GetNamedValue(L"mods").ValueType() != JsonValueType::Array)
        return std::nullopt;
    for (auto const& v : o.GetNamedArray(L"mods")) {
        if (v.ValueType() != JsonValueType::Object) return std::nullopt;
        auto j = v.GetObject();
        PackMod mod;
        mod.name = str(j, L"name");
        mod.version = str(j, L"version");
        mod.source = str(j, L"source");
        mod.workshopId = str(j, L"workshopId");
        mod.sha256 = str(j, L"sha256");
        mod.size = (uint64_t)num(j, L"size", 0);
        bool validSource = (mod.source == L"embedded" && (mod.workshopId.empty() || validWorkshopId(mod.workshopId))) ||
                           (mod.source == L"workshop" && validWorkshopId(mod.workshopId));
        if (!validModName(mod.name) || !validSource) return std::nullopt;
        m.mods.push_back(mod);
    }
    return m;
}

// ---------------------------------------------------------------- archivos

static bool writeText(const fs::path& p, const std::wstring& text) {
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    std::string u = winrt::to_string(text);
    f.write(u.data(), (std::streamsize)u.size());
    return (bool)f;
}

static std::wstring readText(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    std::string s((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    if (s.size() >= 3 && (unsigned char)s[0] == 0xEF && (unsigned char)s[1] == 0xBB && (unsigned char)s[2] == 0xBF)
        s.erase(0, 3);
    return std::wstring(winrt::to_hstring(s));
}

static std::wstring nowIso() {
    SYSTEMTIME t;
    GetLocalTime(&t);
    wchar_t buf[32];
    swprintf(buf, 32, L"%04d-%02d-%02dT%02d:%02d:%02d", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    return buf;
}

static fs::path freshTempDir(const wchar_t* prefix) {
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    fs::path dir = fs::path(tmp) / L"GestorServidorTerraria" / (std::wstring(prefix) + std::to_wstring(GetTickCount64()));
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    return dir;
}

// ---------------------------------------------------------------- exportar / leer

bool exportPack(const std::wstring& name, const fs::path& outFile, Progress progress, std::wstring* error) {
    auto report = [&](double f, const std::wstring& d) {
        if (progress) progress(f, d);
    };
    auto fail = [&](const std::wstring& e) {
        if (error) *error = e;
        return false;
    };

    Config cfg = loadConfig();
    fs::path tml = cfg.tmlPath;
    fs::path workshop = tml.parent_path().parent_path() / L"workshop" / L"content" / L"1281930";
    fs::path mainDir = worldsDir().parent_path();
    fs::path enabledFile = mainDir / L"Mods" / L"enabled.json";

    auto names = readEnabledJson(enabledFile);
    if (names.empty()) return fail(L"No hay mods activados (o no se pudo leer enabled.json).");
    std::wstring tmlVersion = installedTmlVersion(tml);
    std::vector<std::wstring> missing;
    auto mods = resolveMods(names, mainDir / L"Mods", workshop, tmlVersion, &missing);
    if (!missing.empty()) {
        std::wstring list;
        for (auto& m : missing) list += (list.empty() ? L"" : L", ") + m;
        return fail(L"No encontre estos mods activados: " + list);
    }

    fs::path tmp = freshTempDir(L"export-");
    std::error_code ec;
    fs::create_directories(tmp / L"Mods", ec);
    fs::create_directories(tmp / L"ModConfigs", ec);

    PackManifest m;
    m.name = name;
    m.version = L"1";
    m.tmlVersion = tmlVersion;
    m.createdAt = nowIso();
    std::wstring install;
    for (size_t i = 0; i < mods.size(); i++) {
        auto& r = mods[i];
        report(0.75 * i / mods.size(), L"Revisando " + r.name);
        PackMod pm;
        pm.name = r.name;
        pm.version = r.version;
        pm.sha256 = sha256File(r.file);
        pm.size = fs::file_size(r.file, ec);
        if (r.source == ModSource::Workshop) {
            pm.source = L"workshop";
            pm.workshopId = r.workshopId;
            install += r.workshopId + L"\r\n";
        } else {
            pm.source = L"embedded";
            fs::copy_file(r.file, tmp / L"Mods" / (r.name + L".tmod"), fs::copy_options::overwrite_existing, ec);
            if (ec) {
                fs::remove_all(tmp, ec);
                return fail(L"No pude copiar " + r.name + L".tmod");
            }
        }
        m.mods.push_back(pm);
    }

    report(0.8, L"Copiando configuraciones");
    fs::copy_file(enabledFile, tmp / L"Mods" / L"enabled.json", fs::copy_options::overwrite_existing, ec);
    writeText(tmp / L"Mods" / L"install.txt", install);
    writeText(tmp / L"Mods" / L"tmlversion.txt", tmlVersion);
    if (fs::exists(mainDir / L"ModConfigs", ec))
        fs::copy(mainDir / L"ModConfigs", tmp / L"ModConfigs", fs::copy_options::recursive, ec);
    writeText(tmp / L"pack.json", manifestToJson(m));

    report(0.85, L"Comprimiendo");
    bool zipped = zipDirectory(tmp, outFile);
    fs::remove_all(tmp, ec);
    if (!zipped) return fail(L"No pude crear el archivo " + outFile.wstring());
    report(1.0, L"Listo");
    return true;
}

std::optional<PackManifest> readPack(const fs::path& tmpack, const fs::path& extractDir, std::wstring* error) {
    auto fail = [&](const std::wstring& e) -> std::optional<PackManifest> {
        if (error) *error = e;
        return std::nullopt;
    };
    if (!unzipTo(tmpack, extractDir)) return fail(L"No pude abrir el archivo (no es un .tmpack valido).");
    std::error_code ec;
    if (!fs::exists(extractDir / L"pack.json", ec)) return fail(L"El archivo no tiene pack.json.");
    auto m = manifestFromJson(readText(extractDir / L"pack.json"));
    if (!m) return fail(L"pack.json danado o de una version que no entiendo.");
    return m;
}
