#include "corepch.h"
#include "Instances.h"

#include <algorithm>
#include <fstream>
#include <iterator>

#include "Core.h"
#include "ModResolver.h"
#include "SteamCmd.h"
#include "Tmod.h"
#include "Zip.h"

using namespace winrt::Windows::Data::Json;

fs::path instancesDir() { return managerRoot() / L"Instancias"; }

std::wstring safeFolderName(const std::wstring& name) {
    std::wstring s;
    for (wchar_t c : name) s.push_back((c < 32 || wcschr(L"\\/:*?\"<>|", c)) ? L'-' : c);
    while (!s.empty() && (s.back() == L' ' || s.back() == L'.')) s.pop_back();
    while (!s.empty() && s.front() == L' ') s.erase(0, 1);
    if (s.size() > 80) s.resize(80);
    while (!s.empty() && (s.back() == L' ' || s.back() == L'.')) s.pop_back();
    if (s.empty()) s = L"Modpack";
    // Nombres reservados de Windows (CON, NUL, COM1...) no sirven como carpeta.
    std::wstring up = s.substr(0, s.find(L'.'));
    std::transform(up.begin(), up.end(), up.begin(), ::towupper);
    static const wchar_t* reserved[] = {L"CON", L"PRN", L"AUX", L"NUL", L"COM1", L"COM2", L"COM3", L"COM4", L"COM5",
                                        L"COM6", L"COM7", L"COM8", L"COM9", L"LPT1", L"LPT2", L"LPT3", L"LPT4",
                                        L"LPT5", L"LPT6", L"LPT7", L"LPT8", L"LPT9"};
    for (auto r : reserved)
        if (up == r) return s + L"_";
    return s;
}

// ---------------------------------------------------------------- archivos de estado

static std::wstring readText(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    std::string s((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    if (s.size() >= 3 && (unsigned char)s[0] == 0xEF && (unsigned char)s[1] == 0xBB && (unsigned char)s[2] == 0xBF)
        s.erase(0, 3);
    return std::wstring(winrt::to_hstring(s));
}

static void writeText(const fs::path& p, const std::wstring& t) {
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    std::string u = winrt::to_string(t);
    f.write(u.data(), (std::streamsize)u.size());
}

static void writeState(const Instance& inst) {
    JsonObject o;
    o.SetNamedValue(L"incomplete", JsonValue::CreateBooleanValue(inst.incomplete));
    JsonArray missing;
    for (auto& m : inst.missingMods) missing.Append(JsonValue::CreateStringValue(m));
    o.SetNamedValue(L"missingMods", missing);
    writeText(inst.dir / L"estado.json", std::wstring(o.Stringify()));
}

static std::optional<Instance> loadInstance(const fs::path& dir) {
    std::error_code ec;
    if (!fs::exists(dir / L"pack.json", ec)) return std::nullopt;
    auto m = manifestFromJson(readText(dir / L"pack.json"));
    if (!m) return std::nullopt;
    Instance inst;
    inst.name = m->name;
    inst.dir = dir;
    inst.manifest = *m;
    for (auto it = fs::recursive_directory_iterator(dir, ec); !ec && it != fs::recursive_directory_iterator(); it.increment(ec))
        if (it->is_regular_file(ec)) inst.sizeBytes += it->file_size(ec);
    ec.clear();
    JsonObject st;
    if (JsonObject::TryParse(readText(dir / L"estado.json"), st)) try {
        if (st.HasKey(L"incomplete")) inst.incomplete = st.GetNamedBoolean(L"incomplete", false);
        if (st.HasKey(L"missingMods"))
            for (auto const& v : st.GetNamedArray(L"missingMods"))
                if (v.ValueType() == JsonValueType::String) inst.missingMods.emplace_back(v.GetString());
    } catch (...) {
        inst.incomplete = true;  // estado danado: mejor ofrecer Reparar
    }
    return inst;
}

std::vector<Instance> listInstances() {
    std::vector<Instance> list;
    std::error_code ec;
    for (auto& e : fs::directory_iterator(instancesDir(), ec))
        if (e.is_directory())
            if (auto inst = loadInstance(e.path())) list.push_back(*inst);
    std::sort(list.begin(), list.end(), [](const Instance& a, const Instance& b) { return a.name < b.name; });
    return list;
}

// ---------------------------------------------------------------- descarga de mods del Workshop

static fs::path mainSaveDir() { return worldsDir().parent_path(); }

static std::wstring tmlDirVersion() {
    return installedTmlVersion(loadConfig().tmlPath);
}

// Baja los mods del Workshop indicados y los copia a Mods de la instancia. Devuelve los IDs que fallaron.
static std::vector<std::wstring> fetchWorkshopMods(const std::vector<const PackMod*>& mods, const fs::path& modsDir,
                                                   double from, double to, const Progress& progress,
                                                   std::vector<std::wstring>* incompatible = nullptr) {
    auto report = [&](double f, const std::wstring& d) {
        if (progress) progress(from + (to - from) * f, d);
    };
    std::vector<std::wstring> failed;
    if (mods.empty()) return failed;
    std::wstring err;
    report(0, L"Preparando SteamCMD...");
    if (!ensureSteamCmd([&](double f, const std::wstring& d) { report(0.1 * f, d); }, &err)) {
        for (auto* m : mods) failed.push_back(m->workshopId);
        return failed;
    }
    std::vector<std::wstring> ids;
    for (auto* m : mods) ids.push_back(m->workshopId);
    auto result = downloadWorkshopItems(ids, [&](double f, const std::wstring& d) { report(0.1 + 0.85 * f, d); });
    std::wstring tml = tmlDirVersion();
    std::error_code ec;
    for (auto* m : mods) {
        auto it = result.ok.find(m->workshopId);
        std::optional<fs::path> file;
        if (it != result.ok.end()) file = pickWorkshopFile(it->second, tml);
        if (!file) {
            failed.push_back(m->workshopId);
            // Se bajo, pero no trae una version para esta tModLoader.
            if (it != result.ok.end() && incompatible) incompatible->push_back(m->name);
            continue;
        }
        fs::copy_file(*file, modsDir / (m->name + L".tmod"), fs::copy_options::overwrite_existing, ec);
        if (ec) failed.push_back(m->workshopId);
    }
    report(1, L"Mods listos");
    return failed;
}

static std::vector<std::wstring> changedVersions(const PackManifest& m, const fs::path& modsDir) {
    std::vector<std::wstring> changed;
    std::error_code ec;
    for (auto& mod : m.mods) {
        fs::path f = modsDir / (mod.name + L".tmod");
        if (mod.sha256.empty() || !fs::exists(f, ec)) continue;
        if (sha256File(f) != mod.sha256) {
            auto info = readTmodHeader(f);
            changed.push_back(mod.name + L" " + mod.version + L" -> " + (info ? info->version : L"?"));
        }
    }
    return changed;
}

static bool sameTmlSeries(const std::wstring& a, const std::wstring& b) {
    if (a.empty() || b.empty()) return true;  // version desconocida: no hay con que comparar
    auto cut = [](const std::wstring& v) {
        size_t d1 = v.find(L'.');
        size_t d2 = d1 == std::wstring::npos ? d1 : v.find(L'.', d1 + 1);
        return v.substr(0, d2);
    };
    return cut(a) == cut(b);
}

// ---------------------------------------------------------------- importar / reparar

std::optional<ImportReport> importPack(const fs::path& tmpack, std::optional<ExistingAction> existing,
                                       Progress progress, std::wstring* error) {
    auto report = [&](double f, const std::wstring& d) {
        if (progress) progress(f, d);
    };
    auto fail = [&](const std::wstring& e) -> std::optional<ImportReport> {
        if (error) *error = e;
        return std::nullopt;
    };
    std::error_code ec;
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    fs::path extract = fs::path(tmp) / L"GestorServidorTerraria" / (L"import-" + std::to_wstring(GetTickCount64()));
    fs::remove_all(extract, ec);

    report(0.0, L"Abriendo el modpack...");
    std::wstring err;
    auto m = readPack(tmpack, extract, &err);
    if (!m) {
        fs::remove_all(extract, ec);
        return fail(err);
    }

    fs::path dir = instancesDir() / safeFolderName(m->name);
    // Otra instancia (con otro nombre) ya usa esa carpeta: buscar una libre ("Nombre 2", "Nombre 3"...).
    for (int n = 2; n < 100; n++) {
        auto other = loadInstance(dir);
        if (!other || other->name == m->name) break;
        dir = instancesDir() / (safeFolderName(m->name) + L" " + std::to_wstring(n));
    }
    // Restos de una importacion cortada (sin pack.json): no es una instancia, se limpia.
    if (fs::exists(dir, ec) && !fs::exists(dir / L"pack.json", ec)) fs::remove_all(dir, ec);
    if (fs::exists(dir, ec)) {
        if (!existing) {
            fs::remove_all(extract, ec);
            return fail(L"EXISTE");
        }
        if (auto current = loadInstance(dir); current && instanceInUse(*current)) {
            fs::remove_all(extract, ec);
            return fail(L"EN_USO");
        }
        if (*existing == ExistingAction::Replace) {
            fs::remove_all(dir, ec);
        } else {
            fs::remove_all(dir / L"Mods", ec);
            fs::remove_all(dir / L"ModConfigs", ec);
        }
    }
    for (auto sub : {L"Mods", L"ModConfigs", L"Players", L"Worlds"}) fs::create_directories(dir / sub, ec);
    if (!fs::exists(dir / L"Mods", ec)) {
        fs::remove_all(extract, ec);
        return fail(L"No pude crear la carpeta de la instancia en " + dir.wstring());
    }
    // Resolucion, idioma y controles del juego normal (solo si la instancia aun no tiene los suyos).
    for (auto file : {L"config.json", L"input profiles.json"})
        if (!fs::exists(dir / file, ec) && fs::exists(mainSaveDir() / file, ec))
            fs::copy_file(mainSaveDir() / file, dir / file, ec);

    report(0.05, L"Copiando mods incluidos...");
    std::vector<const PackMod*> workshop;
    std::vector<std::wstring> embeddedMissing;
    for (auto& mod : m->mods) {
        if (mod.source == L"workshop") {
            workshop.push_back(&mod);
            continue;
        }
        fs::path src = extract / L"Mods" / (mod.name + L".tmod");
        ec.clear();
        if (fs::exists(src, ec)) fs::copy_file(src, dir / L"Mods" / src.filename(), fs::copy_options::overwrite_existing, ec);
        else ec = std::make_error_code(std::errc::no_such_file_or_directory);
        if (ec) embeddedMissing.push_back(mod.name);
    }

    ImportReport r;
    r.failed = fetchWorkshopMods(workshop, dir / L"Mods", 0.1, 0.9, progress, &r.incompatible);

    report(0.92, L"Copiando configuraciones...");
    if (fs::exists(extract / L"Mods" / L"enabled.json", ec)) {
        fs::copy_file(extract / L"Mods" / L"enabled.json", dir / L"Mods" / L"enabled.json",
                      fs::copy_options::overwrite_existing, ec);
    } else {
        JsonArray names;
        for (auto& mod : m->mods) names.Append(JsonValue::CreateStringValue(mod.name));
        writeText(dir / L"Mods" / L"enabled.json", std::wstring(names.Stringify()));
    }
    if (fs::exists(extract / L"ModConfigs", ec))
        fs::copy(extract / L"ModConfigs", dir / L"ModConfigs",
                 fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec);
    fs::copy_file(extract / L"pack.json", dir / L"pack.json", fs::copy_options::overwrite_existing, ec);
    fs::remove_all(extract, ec);

    r.instance.name = m->name;
    r.instance.dir = dir;
    r.instance.manifest = *m;
    for (auto& id : r.failed)
        for (auto& mod : m->mods)
            if (mod.workshopId == id) r.instance.missingMods.push_back(mod.name);
    // Los incluidos que faltan no se pueden bajar: hace falta el pack de nuevo.
    for (auto& n : embeddedMissing) r.instance.missingMods.push_back(n);
    r.instance.incomplete = !r.instance.missingMods.empty();
    writeState(r.instance);
    r.changedVersions = changedVersions(*m, dir / L"Mods");
    r.tmlMismatch = !sameTmlSeries(m->tmlVersion, tmlDirVersion());
    report(1.0, r.instance.incomplete ? L"Importado con mods faltantes" : L"Importado");
    return r;
}

ImportReport repairInstance(const Instance& inst, Progress progress) {
    ImportReport r;
    r.instance = inst;
    std::vector<const PackMod*> todo;
    for (auto& name : inst.missingMods)
        for (auto& mod : inst.manifest.mods)
            if (mod.name == name && mod.source == L"workshop") todo.push_back(&mod);
    r.failed = fetchWorkshopMods(todo, inst.dir / L"Mods", 0.0, 1.0, progress, &r.incompatible);
    r.instance.missingMods.clear();
    for (auto& id : r.failed)
        for (auto& mod : inst.manifest.mods)
            if (mod.workshopId == id) r.instance.missingMods.push_back(mod.name);
    std::error_code ec;
    for (auto& mod : inst.manifest.mods)
        if (mod.source == L"embedded" && !fs::exists(inst.dir / L"Mods" / (mod.name + L".tmod"), ec))
            r.instance.missingMods.push_back(mod.name);
    r.instance.incomplete = !r.instance.missingMods.empty();
    writeState(r.instance);
    r.changedVersions = changedVersions(inst.manifest, inst.dir / L"Mods");
    r.tmlMismatch = !sameTmlSeries(inst.manifest.tmlVersion, tmlDirVersion());
    return r;
}

// ---------------------------------------------------------------- personajes / borrar

std::vector<fs::path> mainPlayers() {
    std::vector<fs::path> list;
    std::error_code ec;
    for (auto& e : fs::directory_iterator(mainSaveDir() / L"Players", ec))
        if (e.is_regular_file() && e.path().extension() == L".plr") list.push_back(e.path());
    std::sort(list.begin(), list.end());
    return list;
}

// Si ya hay una copia en la instancia (con progreso del modpack), se guarda como <archivo>.bak-<fecha>.
static bool copyKeepingOld(const fs::path& src, const fs::path& dst) {
    std::error_code ec;
    if (fs::exists(dst, ec)) {
        SYSTEMTIME t;
        GetLocalTime(&t);
        wchar_t ts[32];
        swprintf(ts, 32, L".bak-%04d-%02d-%02d_%02d-%02d-%02d", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
        fs::rename(dst, fs::path(dst.wstring() + ts), ec);
        if (ec) return false;
    }
    fs::copy_file(src, dst, ec);
    return !ec;
}

bool copyPlayerToInstance(const fs::path& plr, const Instance& inst) {
    std::error_code ec;
    fs::create_directories(inst.dir / L"Players", ec);
    if (!copyKeepingOld(plr, inst.dir / L"Players" / plr.filename())) return false;
    fs::path tplr = fs::path(plr).replace_extension(L".tplr");
    if (fs::exists(tplr, ec) && !copyKeepingOld(tplr, inst.dir / L"Players" / tplr.filename())) return false;
    return true;
}

bool exportInstance(const Instance& inst, const fs::path& outFile, std::wstring* error) {
    std::error_code ec;
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    fs::path dir = fs::path(tmp) / L"GestorServidorTerraria" / (L"reexport-" + std::to_wstring(GetTickCount64()));
    fs::remove_all(dir, ec);
    fs::create_directories(dir / L"Mods", ec);
    std::wstring install;
    for (auto& mod : inst.manifest.mods) {
        if (mod.source == L"workshop") {
            install += mod.workshopId + L"\r\n";
            continue;
        }
        fs::copy_file(inst.dir / L"Mods" / (mod.name + L".tmod"), dir / L"Mods" / (mod.name + L".tmod"),
                      fs::copy_options::overwrite_existing, ec);
        if (ec) {
            if (error) *error = L"Falta " + mod.name + L".tmod en la instancia.";
            fs::remove_all(dir, ec);
            return false;
        }
    }
    writeText(dir / L"Mods" / L"install.txt", install);
    writeText(dir / L"Mods" / L"tmlversion.txt", inst.manifest.tmlVersion);
    fs::copy_file(inst.dir / L"Mods" / L"enabled.json", dir / L"Mods" / L"enabled.json", ec);
    if (fs::exists(inst.dir / L"ModConfigs", ec)) fs::copy(inst.dir / L"ModConfigs", dir / L"ModConfigs", fs::copy_options::recursive, ec);
    writeText(dir / L"pack.json", manifestToJson(inst.manifest));
    bool ok = zipDirectory(dir, outFile);
    fs::remove_all(dir, ec);
    if (!ok && error) *error = L"No pude crear " + outFile.wstring();
    return ok;
}

bool instanceInUse(const Instance& inst) {
    std::error_code ec;
    for (auto it = fs::recursive_directory_iterator(inst.dir, ec); !ec && it != fs::recursive_directory_iterator();
         it.increment(ec)) {
        if (!it->is_regular_file(ec)) continue;
        HANDLE h = CreateFileW(it->path().c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        if (h == INVALID_HANDLE_VALUE) {
            DWORD e = GetLastError();
            if (e == ERROR_SHARING_VIOLATION || e == ERROR_LOCK_VIOLATION) return true;
            continue;
        }
        CloseHandle(h);
    }
    return false;
}

bool isInstanceFolder(const fs::path& dir) {
    if (dir.empty()) return false;
    std::error_code ec;
    fs::path canon = fs::weakly_canonical(dir, ec);
    if (ec) return false;
    std::wstring leaf = canon.filename().wstring();
    if (leaf.empty() || leaf == L"." || leaf == L"..") return false;
    fs::path root = fs::weakly_canonical(instancesDir(), ec);
    return !ec && canon.parent_path() == root;
}

bool deleteInstance(const Instance& inst) {
    if (!isInstanceFolder(inst.dir)) return false;
    std::error_code ec;
    fs::remove_all(fs::weakly_canonical(inst.dir, ec), ec);
    return !ec && !fs::exists(inst.dir, ec);
}
