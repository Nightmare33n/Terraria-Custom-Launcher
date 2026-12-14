#include "corepch.h"
#include "Strings.h"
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
    inst.sizeBytes = treeSizeNoFollow(dir);  // sin contar dos veces los mundos (union Servidor\Worlds)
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
    report(0, tr("lg.prepsteamcmd"));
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
    report(1, tr("lg.modsready"));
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

    report(0.0, tr("lg.openingpack"));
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
    if (fs::exists(dir, ec) && !fs::exists(dir / L"pack.json", ec)) removeTreeNoFollow(dir);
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
            removeTreeNoFollow(dir);  // nunca a traves de la union Servidor\Worlds
        } else {
            fs::remove_all(dir / L"Mods", ec);
            fs::remove_all(dir / L"ModConfigs", ec);
        }
    }
    for (auto sub : {L"Mods", L"ModConfigs", L"Players", L"Worlds"}) fs::create_directories(dir / sub, ec);
    if (!fs::exists(dir / L"Mods", ec)) {
        fs::remove_all(extract, ec);
        return fail(tr("lg.mkdirfail") + dir.wstring());
    }
    // Resolucion, idioma y controles del juego normal (solo si la instancia aun no tiene los suyos).
    for (auto file : {L"config.json", L"input profiles.json"})
        if (!fs::exists(dir / file, ec) && fs::exists(mainSaveDir() / file, ec))
            fs::copy_file(mainSaveDir() / file, dir / file, ec);

    report(0.05, tr("lg.copyembedded"));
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

    report(0.92, tr("lg.copyconfigs"));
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
    report(1.0, r.instance.incomplete ? tr("lg.importedmissing") : tr("lg.imported"));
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

std::vector<fs::path> mainPlayers() { return playersIn(mainSaveDir()); }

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
            if (error) *error = tr("lg.missingfile") + mod.name + L".tmod" + tr("lg.ininstance");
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
    if (!ok && error) *error = tr("lg.cantcreate") + outFile.wstring();
    return ok;
}

bool instanceInUse(const Instance& inst) {
    bool used = false;
    forEachFileNoFollow(inst.dir, [&](const fs::path& p) {
        HANDLE h = CreateFileW(p.c_str(), GENERIC_READ, 0, nullptr, OPEN_EXISTING, 0, nullptr);
        if (h == INVALID_HANDLE_VALUE) {
            DWORD e = GetLastError();
            used = e == ERROR_SHARING_VIOLATION || e == ERROR_LOCK_VIOLATION;
            return !used;
        }
        CloseHandle(h);
        return true;
    });
    return used;
}

bool isInstanceFolder(const fs::path& dir) { return isInstanceFolderIn(dir, instancesDir()); }

bool deleteInstance(const Instance& inst) { return deleteInstance(inst, instancesDir()); }

// ---------------------------------------------------------------- lado servidor (feat/instancias)

fs::path serverSaveDir(const Instance& inst) { return inst.dir / L"Servidor"; }

bool hasServerSide(const Instance& inst) {
    std::error_code ec;
    return !isReparsePoint(serverSaveDir(inst)) && fs::is_directory(serverSaveDir(inst) / L"Mods", ec);
}

fs::path hostSaveDir(const Instance& inst) { return hasServerSide(inst) ? serverSaveDir(inst) : inst.dir; }

bool createServerSide(const Instance& inst, bool copyClientMods, std::wstring* error) {
    auto fail = [&](const std::wstring& e) {
        if (error) *error = e;
        return false;
    };
    std::error_code ec;
    fs::path srv = serverSaveDir(inst);
    if (isReparsePoint(srv) || fs::exists(srv, ec)) return fail(tr("inst.err.exists"));
    fs::create_directories(inst.dir / L"Worlds", ec);
    fs::create_directories(srv / L"Mods", ec);
    fs::create_directories(srv / L"ModConfigs", ec);
    if (!fs::is_directory(srv / L"Mods", ec) || !fs::is_directory(inst.dir / L"Worlds", ec)) {
        removeTreeNoFollow(srv);
        return fail(tr("lg.mkdirfail") + srv.wstring());
    }
    if (copyClientMods) {
        bool ok = true;
        for (auto& e : fs::directory_iterator(inst.dir / L"Mods", ec)) {
            std::error_code ec2;
            if (!e.is_regular_file(ec2)) continue;
            auto name = e.path().filename().wstring();
            if (lower(e.path().extension().wstring()) != L".tmod" && lower(name) != L"enabled.json") continue;
            fs::copy_file(e.path(), srv / L"Mods" / name, fs::copy_options::overwrite_existing, ec2);
            if (ec2) ok = false;
        }
        ec.clear();
        if (fs::is_directory(inst.dir / L"ModConfigs", ec))
            fs::copy(inst.dir / L"ModConfigs", srv / L"ModConfigs",
                     fs::copy_options::recursive | fs::copy_options::overwrite_existing, ec);
        if (!ok || ec) {
            removeTreeNoFollow(srv);
            return fail(tr("inst.err.copy"));
        }
    }
    if (!createJunction(srv / L"Worlds", inst.dir / L"Worlds")) {
        removeTreeNoFollow(srv);
        return fail(tr("inst.err.junction"));
    }
    return true;
}

bool ensureServerWorldsLink(const Instance& inst) {
    if (!hasServerSide(inst)) return false;
    std::error_code ec;
    fs::path link = serverSaveDir(inst) / L"Worlds";
    fs::path want = inst.dir / L"Worlds";
    fs::create_directories(want, ec);
    if (auto t = junctionTarget(link)) {
        if (fs::equivalent(*t, want, ec) && !ec) return true;
        if (!removeJunction(link)) return false;  // apuntaba a otro sitio: solo se quita la union
    } else if (isReparsePoint(link)) {
        return false;  // otro tipo de enlace: no se toca
    }
    // Una carpeta real con contenido no se pisa (createJunction se niega).
    return createJunction(link, want);
}

bool saveDirBelongsTo(const fs::path& saveDir, const fs::path& instDir) {
    if (saveDir.empty() || instDir.empty()) return false;
    std::wstring s = lower(saveDir.lexically_normal().wstring());
    std::wstring i = lower(instDir.lexically_normal().wstring());
    while (s.size() > 3 && s.back() == L'\\') s.pop_back();
    while (i.size() > 3 && i.back() == L'\\') i.pop_back();
    return s == i || s == lower((fs::path(i) / L"Servidor").wstring());
}

bool isInstanceFolderIn(const fs::path& dir, const fs::path& root) {
    if (dir.empty() || root.empty()) return false;
    std::error_code ec;
    fs::path canon = fs::weakly_canonical(dir, ec);
    if (ec) return false;
    std::wstring leaf = canon.filename().wstring();
    if (leaf.empty() || leaf == L"." || leaf == L"..") return false;
    fs::path r = fs::weakly_canonical(root, ec);
    return !ec && !r.empty() && canon.parent_path() == r;
}

bool isServerSideFolder(const fs::path& dir, const fs::path& root) {
    if (dir.empty() || root.empty()) return false;
    std::error_code ec;
    fs::path canon = fs::weakly_canonical(dir, ec);
    if (ec || canon.filename() != L"Servidor") return false;
    return isInstanceFolderIn(canon.parent_path(), root);
}

bool deleteServerSide(const Instance& inst, const fs::path& root) {
    fs::path srv = serverSaveDir(inst).lexically_normal();
    if (!isServerSideFolder(srv, root)) return false;
    std::error_code ec;
    if (!isReparsePoint(srv) && !fs::exists(srv, ec)) return true;
    // Primero la union de mundos (solo el enlace: los mundos son del cliente).
    fs::path worlds = srv / L"Worlds";
    if (junctionTarget(worlds)) {
        if (!removeJunction(worlds)) return false;
    } else if (!isReparsePoint(worlds) && fs::is_directory(worlds, ec) && !fs::is_empty(worlds, ec)) {
        return false;  // carpeta real con mundos propios del servidor: no se pierden sin querer
    }
    return removeTreeNoFollow(srv);
}

bool deleteServerSide(const Instance& inst) { return deleteServerSide(inst, instancesDir()); }

bool deleteInstance(const Instance& inst, const fs::path& root) {
    if (!isInstanceFolderIn(inst.dir, root)) return false;
    // Ruta tal cual (sin resolver enlaces): si fuera una union, solo se quita el enlace.
    fs::path dir = inst.dir.lexically_normal();
    std::error_code ec;
    return removeTreeNoFollow(dir) && !fs::exists(dir, ec) && !isReparsePoint(dir);
}

std::vector<fs::path> playersIn(const fs::path& saveDir) {
    std::vector<fs::path> list;
    std::error_code ec;
    for (auto& e : fs::directory_iterator(saveDir / L"Players", ec)) {
        std::error_code ec2;
        if (e.is_regular_file(ec2) && lower(e.path().extension().wstring()) == L".plr") list.push_back(e.path());
    }
    std::sort(list.begin(), list.end());
    return list;
}

size_t countModsIn(const fs::path& modsDir) {
    size_t n = 0;
    std::error_code ec;
    for (auto& e : fs::directory_iterator(modsDir, ec)) {
        std::error_code ec2;
        if (e.is_regular_file(ec2) && lower(e.path().extension().wstring()) == L".tmod") n++;
    }
    return n;
}
