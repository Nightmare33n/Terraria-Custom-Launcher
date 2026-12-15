#include "corepch.h"
#include "ModLibrary.h"

#include <tlhelp32.h>
#include <winternl.h>

#include <algorithm>
#include <set>

#include "Core.h"
#include "GameArt.h"
#include "Instances.h"
#include "SteamCmd.h"
#include "Strings.h"
#include "Tmod.h"
#include "TmodArchive.h"

using namespace winrt::Windows::Data::Json;

// Sin version de tModLoader conocida no se descarta nada por incompatible.
static std::wstring effectiveTml(const std::wstring& tml) { return tml.empty() ? L"9999.12" : tml; }

static fs::path withoutTrailingSlash(fs::path p) {
    if (!p.has_filename() && p.has_parent_path()) p = p.parent_path();
    return p;
}

// ---------------------------------------------------------------- perfiles

fs::path steamWorkshopDir(const Config& cfg) {
    return withoutTrailingSlash(cfg.tmlPath).parent_path().parent_path() / L"workshop" / L"content" / L"1281930";
}

std::vector<ProfileUpdateItem> planProfileUpdate(const std::vector<InstalledMod>& mods,
                                                 const std::map<std::wstring, std::wstring>& nameToId) {
    std::vector<ProfileUpdateItem> plan;
    for (auto& m : mods) {
        if (m.source != ModSource::Local) continue;  // las del Workshop de Steam las actualiza Steam
        std::wstring id = m.workshopId;
        if (id.empty()) {
            auto it = nameToId.find(m.name);
            if (it != nameToId.end()) id = it->second;
        }
        if (id.empty()) continue;  // sin id no se sabe de donde bajarlo
        plan.push_back({m.name, id, m.localVersion.empty() ? m.version : m.localVersion, m.enabled});
    }
    return plan;
}

ProfileUpdateResult applyWorkshopUpdates(const ModProfile& p, const std::vector<ProfileUpdateItem>& plan,
                                         const std::map<std::wstring, fs::path>& downloaded,
                                         const std::wstring& tmlVersion) {
    ProfileUpdateResult res;
    for (auto& item : plan) {
        auto dir = downloaded.find(item.id);
        auto file = dir == downloaded.end() ? std::nullopt : pickWorkshopFile(dir->second, tmlVersion);
        auto info = file ? readTmodHeader(*file) : std::nullopt;
        if (!info || info->name != item.name) {
            res.failed.push_back(item.name);
            continue;
        }
        res.confirmed[item.id] = {info->name, info->version};  // el archivo bajado si es ese mod
        if (compareVersions(info->version, item.version) <= 0) {
            res.upToDate.push_back(item.name);
            continue;
        }
        std::wstring err;
        auto r = installTmodIntoProfile(*file, p, &err);
        if (!r) {
            res.failed.push_back(item.name + L" (" + err + L")");
            continue;
        }
        // Instalar lo activa: si estaba desactivado, se deja como estaba.
        if (!item.enabled) setModEnabled(p.modsDir / L"enabled.json", item.name, false);
        res.updated.push_back(item.name + L" " + item.version + L" -> " + info->version);
    }
    return res;
}

ProfileUpdateResult updateProfileFromWorkshop(const ModProfile& p, const std::vector<ProfileUpdateItem>& plan,
                                              const std::wstring& tmlVersion, Progress progress) {
    std::vector<std::wstring> ids;
    for (auto& i : plan) ids.push_back(i.id);
    std::wstring err;
    if (!ensureSteamCmd(progress, &err)) {
        ProfileUpdateResult r;
        for (auto& i : plan) r.failed.push_back(i.name);
        return r;
    }
    auto dl = downloadWorkshopItems(ids, progress);
    return applyWorkshopUpdates(p, plan, dl.ok, tmlVersion);
}

std::vector<ModProfile> defaultModProfiles(const Config& cfg) {
    std::vector<ModProfile> list;
    list.push_back({tr("mods.profile.main"), worldsDir().parent_path() / L"Mods", steamWorkshopDir(cfg), std::nullopt});
    for (auto& inst : listInstances()) list.push_back({inst.name, inst.dir / L"Mods", std::nullopt, inst.dir});
    return list;
}

// ---------------------------------------------------------------- listar

namespace {
struct Candidate {
    std::wstring version;
    fs::path file;
    std::wstring workshopId;
};

// Mejor .tmod (para esta tModLoader) de cada item de una carpeta del Workshop, por nombre interno.
std::map<std::wstring, Candidate> scanWorkshop(const fs::path& dir, const std::wstring& tml) {
    std::map<std::wstring, Candidate> out;
    if (dir.empty()) return out;
    std::error_code ec;
    for (auto& item : fs::directory_iterator(dir, ec)) {
        if (!item.is_directory(ec)) continue;
        auto file = pickWorkshopFile(item.path(), tml);
        if (!file) continue;
        auto info = readTmodHeader(*file);
        if (!info) continue;
        auto it = out.find(info->name);
        if (it == out.end() || compareVersions(info->version, it->second.version) > 0)
            out[info->name] = {info->version, *file, item.path().filename().wstring()};
    }
    return out;
}
}  // namespace

std::vector<InstalledMod> listInstalledMods(const ModProfile& p, const std::wstring& tmlVersion,
                                            const fs::path& referenceWorkshopDir) {
    std::wstring tml = effectiveTml(tmlVersion);
    std::error_code ec;

    // Todas las copias sueltas (compatibles o no): la mas nueva de cada mod.
    std::map<std::wstring, Candidate> local;
    for (auto& e : fs::directory_iterator(p.modsDir, ec)) {
        if (!e.is_regular_file(ec) || e.path().extension() != L".tmod") continue;
        auto info = readTmodHeader(e.path());
        if (!info) continue;
        auto it = local.find(info->name);
        if (it == local.end() || compareVersions(info->version, it->second.version) > 0)
            local[info->name] = {info->version, e.path(), L""};
    }
    auto reference = scanWorkshop(referenceWorkshopDir, tml);
    auto own = (p.workshopDir && *p.workshopDir == referenceWorkshopDir) ? reference
                                                                          : scanWorkshop(p.workshopDir.value_or(fs::path()), tml);

    std::vector<std::wstring> names;
    for (auto& [n, c] : local) names.push_back(n);
    for (auto& [n, c] : own)
        if (!local.count(n)) names.push_back(n);
    std::vector<std::wstring> missing;
    // Mismo criterio que al exportar o arrancar: lo decide ModResolver.
    auto resolved = resolveMods(names, p.modsDir, p.workshopDir.value_or(fs::path()), tml, &missing);

    auto enabledNames = readEnabledJson(p.modsDir / L"enabled.json");
    std::set<std::wstring> enabled(enabledNames.begin(), enabledNames.end());

    std::vector<InstalledMod> list;
    for (auto& r : resolved) {
        InstalledMod m;
        m.name = r.name;
        m.version = r.version;
        m.workshopId = r.workshopId;
        m.file = r.file;
        m.source = r.source;
        list.push_back(std::move(m));
    }
    for (auto& n : missing) {
        auto it = local.find(n);
        if (it == local.end()) continue;
        InstalledMod m;
        m.name = n;
        m.version = it->second.version;
        m.file = it->second.file;
        m.compatible = false;
        list.push_back(std::move(m));
    }
    for (auto& m : list) {
        if (auto it = local.find(m.name); it != local.end()) m.localVersion = it->second.version;
        if (auto ref = reference.find(m.name); ref != reference.end()) {
            if (m.workshopId.empty()) m.workshopId = ref->second.workshopId;
            if (!m.localVersion.empty() && compareVersions(ref->second.version, m.localVersion) > 0) {
                m.newerVersion = ref->second.version;
                m.newerFile = ref->second.file;
            }
        }
        m.enabled = enabled.count(m.name) > 0;
        m.displayName = tmodDisplayName(m.file);
        if (m.displayName.empty()) m.displayName = m.name;
    }
    std::sort(list.begin(), list.end(),
              [](const InstalledMod& a, const InstalledMod& b) { return lower(a.displayName) < lower(b.displayName); });
    return list;
}

// ---------------------------------------------------------------- enabled.json

static std::string jsonEscape(const std::wstring& s) {
    std::string u = winrt::to_string(s), out;
    for (char c : u) {
        if (c == '"' || c == '\\') out.push_back('\\');
        out.push_back(c);
    }
    return out;
}

std::string formatEnabledJson(const std::vector<std::wstring>& names, bool trailingNewline) {
    std::string out;
    if (names.empty()) {
        out = "[]";
    } else {
        out = "[\r\n";
        for (size_t i = 0; i < names.size(); i++)
            out += "  \"" + jsonEscape(names[i]) + "\"" + (i + 1 < names.size() ? ",\r\n" : "\r\n");
        out += "]";
    }
    if (trailingNewline) out += "\r\n";
    return out;
}

// Escribe aparte y reemplaza: nunca queda un archivo a medias.
static bool replaceFileContents(const fs::path& file, const std::string& data) {
    fs::path tmp = file;
    tmp += L".tmp";
    if (!writeFile(tmp, data)) return false;
    if (!MoveFileExW(tmp.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        std::error_code ec;
        fs::remove(tmp, ec);
        return false;
    }
    return true;
}

bool setModEnabled(const fs::path& enabledJson, const std::wstring& name, bool enable) {
    std::error_code ec;
    std::vector<std::wstring> names;
    bool trailing = false;
    if (fs::exists(enabledJson, ec)) {
        std::string text = readFile(enabledJson);
        trailing = !text.empty() && text.back() == '\n';
        if (text.size() >= 3 && (unsigned char)text[0] == 0xEF) text.erase(0, 3);
        JsonArray arr;
        // Un enabled.json danado no se pisa (podria ser del usuario a medio editar).
        if (text.find_first_not_of(" \r\n\t") != std::string::npos &&
            !JsonArray::TryParse(winrt::to_hstring(text), arr))
            return false;
        for (auto const& v : arr)
            if (v.ValueType() == JsonValueType::String) names.emplace_back(v.GetString());
    }
    auto it = std::find(names.begin(), names.end(), name);
    if (enable && it == names.end()) names.push_back(name);
    if (!enable) names.erase(std::remove(names.begin(), names.end(), name), names.end());
    return replaceFileContents(enabledJson, formatEnabledJson(names, trailing));
}

// ---------------------------------------------------------------- procesos

static std::wstring normPath(std::wstring s) {
    s = lower(s);
    std::replace(s.begin(), s.end(), L'/', L'\\');
    while (!s.empty() && (s.back() == L'\\' || s.back() == L' ')) s.pop_back();
    return s;
}

bool commandLineUsesProfile(const std::wstring& cmdLine, const std::optional<fs::path>& saveDir) {
    std::wstring c = lower(cmdLine);
    if (c.find(L"tmodloader.dll") == std::wstring::npos) return false;
    const std::wstring flag = L"-tmlsavedirectory";
    size_t at = c.find(flag);
    if (at == std::wstring::npos) return !saveDir;
    if (!saveDir) return false;
    size_t i = at + flag.size();
    while (i < c.size() && c[i] == L' ') i++;
    std::wstring value;
    if (i < c.size() && c[i] == L'"') {
        size_t end = c.find(L'"', i + 1);
        value = c.substr(i + 1, end == std::wstring::npos ? std::wstring::npos : end - i - 1);
    } else {
        size_t end = c.find(L' ', i);
        value = c.substr(i, end == std::wstring::npos ? std::wstring::npos : end - i);
    }
    return normPath(value) == normPath(saveDir->wstring());
}

std::vector<std::wstring> runningCommandLines() {
    std::vector<std::wstring> out;
    using QueryFn = LONG(NTAPI*)(HANDLE, ULONG, PVOID, ULONG, PULONG);
    auto query = (QueryFn)GetProcAddress(GetModuleHandleW(L"ntdll.dll"), "NtQueryInformationProcess");
    if (!query) return out;
    const ULONG kProcessCommandLineInformation = 60;  // Windows 8.1+
    HANDLE snap = CreateToolhelp32Snapshot(TH32CS_SNAPPROCESS, 0);
    if (snap == INVALID_HANDLE_VALUE) return out;
    PROCESSENTRY32W pe{};
    pe.dwSize = sizeof(pe);
    for (BOOL ok = Process32FirstW(snap, &pe); ok; ok = Process32NextW(snap, &pe)) {
        HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pe.th32ProcessID);
        if (!h) continue;
        ULONG len = 0;
        query(h, kProcessCommandLineInformation, nullptr, 0, &len);
        if (len > sizeof(UNICODE_STRING) && len < (1u << 20)) {
            std::vector<BYTE> buf(len);
            if (query(h, kProcessCommandLineInformation, buf.data(), len, &len) >= 0) {
                auto* us = (UNICODE_STRING*)buf.data();
                if (us->Buffer && us->Length) out.emplace_back(us->Buffer, us->Length / sizeof(wchar_t));
            }
        }
        CloseHandle(h);
    }
    CloseHandle(snap);
    return out;
}

bool profileInUse(const ModProfile& p) {
    for (auto& c : runningCommandLines())
        if (commandLineUsesProfile(c, p.saveDir)) return true;
    return false;
}

// ---------------------------------------------------------------- instalar

static std::wstring nowStamp() {
    SYSTEMTIME t;
    GetLocalTime(&t);
    wchar_t buf[32];
    swprintf(buf, 32, L"%04d-%02d-%02d_%02d-%02d-%02d", t.wYear, t.wMonth, t.wDay, t.wHour, t.wMinute, t.wSecond);
    return buf;
}

fs::path modsBackupDir(const ModProfile& p) {
    return withoutTrailingSlash(p.modsDir).parent_path() / L"Respaldo_mods" / nowStamp();
}

static bool moveFile(const fs::path& from, const fs::path& to) {
    std::error_code ec;
    fs::rename(from, to, ec);
    if (!ec) return true;
    ec.clear();
    fs::copy_file(from, to, fs::copy_options::overwrite_existing, ec);
    if (ec) return false;
    fs::remove(from, ec);
    return !ec;
}

std::optional<ModInstallResult> installTmodIntoProfile(const fs::path& tmod, const ModProfile& p, std::wstring* error) {
    auto fail = [&](const std::wstring& e) -> std::optional<ModInstallResult> {
        if (error) *error = e;
        return std::nullopt;
    };
    auto info = readTmodHeader(tmod);
    if (!info) return fail(tr("mods.err.badtmod") + tmod.filename().wstring());
    if (profileInUse(p)) return fail(tr("mods.err.inuse"));
    std::error_code ec;
    fs::create_directories(p.modsDir, ec);

    ModInstallResult r;
    r.name = info->name;
    r.version = info->version;
    fs::path dest = p.modsDir / (info->name + L".tmod");
    std::vector<fs::path> same;
    std::wstring best;
    for (auto& e : fs::directory_iterator(p.modsDir, ec)) {
        if (!e.is_regular_file(ec) || e.path().extension() != L".tmod") continue;
        auto h = readTmodHeader(e.path());
        if (!h || h->name != info->name) continue;
        same.push_back(e.path());
        if (best.empty() || compareVersions(h->version, best) > 0) best = h->version;
    }

    if (!same.empty() && compareVersions(best, info->version) >= 0) {
        r.alreadyInstalled = true;  // igual o mas nueva: no se baja de version
    } else {
        // Primero la copia nueva al lado (por si el origen es una de las que se mueven).
        fs::path staged = dest;
        staged += L".nuevo";
        fs::copy_file(tmod, staged, fs::copy_options::overwrite_existing, ec);
        if (ec) return fail(tr("mods.err.copy") + dest.wstring());
        std::vector<fs::path> toMove = same;
        if (fs::exists(dest, ec) && std::find(same.begin(), same.end(), dest) == same.end()) toMove.push_back(dest);
        if (!toMove.empty()) {
            fs::path backup = modsBackupDir(p);
            for (int n = 2; fs::exists(backup, ec) && n < 100; n++)
                backup = modsBackupDir(p).wstring() + L"-" + std::to_wstring(n);
            fs::create_directories(backup, ec);
            for (auto& f : toMove) {
                if (!moveFile(f, backup / f.filename())) {
                    fs::remove(staged, ec);
                    return fail(tr("mods.err.backup") + f.filename().wstring());
                }
            }
            r.backupDir = backup;
        }
        if (!MoveFileExW(staged.c_str(), dest.c_str(), MOVEFILE_REPLACE_EXISTING)) {
            fs::remove(staged, ec);
            return fail(tr("mods.err.copy") + dest.wstring());
        }
    }
    if (!setModEnabled(p.modsDir / L"enabled.json", info->name, true)) return fail(tr("mods.err.enabled"));
    return r;
}

// ---------------------------------------------------------------- cache del Workshop

fs::path workshopCachePath() { return artCacheDir() / L"workshop.json"; }
fs::path modIconCacheDir() { return artCacheDir() / L"icons"; }

WorkshopCache loadWorkshopCache(const fs::path& file) {
    WorkshopCache cache;
    std::error_code ec;
    if (!fs::exists(file, ec)) return cache;
    JsonObject o;
    if (!JsonObject::TryParse(winrt::to_hstring(readFile(file)), o)) return cache;
    for (auto const& kv : o) {
        if (kv.Value().ValueType() != JsonValueType::Object) continue;
        auto e = kv.Value().GetObject();
        cache[std::wstring(kv.Key())] = {std::wstring(e.GetNamedString(L"name", L"")),
                                         std::wstring(e.GetNamedString(L"version", L""))};
    }
    return cache;
}

bool saveWorkshopCache(const fs::path& file, const WorkshopCache& cache) {
    JsonObject o;
    for (auto& [id, e] : cache) {
        JsonObject v;
        v.SetNamedValue(L"name", JsonValue::CreateStringValue(e.name));
        v.SetNamedValue(L"version", JsonValue::CreateStringValue(e.version));
        o.SetNamedValue(id, v);
    }
    std::error_code ec;
    fs::create_directories(file.parent_path(), ec);
    return replaceFileContents(file, winrt::to_string(o.Stringify()));
}

static bool digitsOnly(const std::wstring& s) {
    return !s.empty() && s.size() <= 20 && std::all_of(s.begin(), s.end(), [](wchar_t c) { return c >= L'0' && c <= L'9'; });
}

WorkshopCache workshopCacheFromFolder(const fs::path& workshopDir, const std::wstring& tmlVersion) {
    WorkshopCache cache;
    std::error_code ec;
    for (auto& item : fs::directory_iterator(workshopDir, ec)) {
        std::wstring id = item.path().filename().wstring();
        if (!item.is_directory(ec) || !digitsOnly(id)) continue;
        auto file = pickWorkshopFile(item.path(), effectiveTml(tmlVersion));
        if (!file) continue;
        if (auto info = readTmodHeader(*file)) cache[id] = {info->name, info->version};
    }
    return cache;
}

std::optional<ModInstallResult> installWorkshopItem(const std::wstring& id, const ModProfile& p,
                                                    const std::wstring& tmlVersion, const fs::path& cacheFile,
                                                    Progress progress, std::wstring* error) {
    auto fail = [&](const std::wstring& e) -> std::optional<ModInstallResult> {
        if (error) *error = e;
        return std::nullopt;
    };
    auto report = [&](double f, const std::wstring& d) {
        if (progress) progress(f, d);
    };
    if (!digitsOnly(id)) return fail(tr("mods.err.download"));
    if (profileInUse(p)) return fail(tr("mods.err.inuse"));
    report(0, tr("lg.prepsteamcmd"));
    std::wstring err;
    if (!ensureSteamCmd([&](double f, const std::wstring& d) { report(0.2 * f, d); }, &err)) return fail(err);
    report(0.2, trf("mods.downloading", {id}));
    auto dl = downloadWorkshopItems({id}, [&](double f, const std::wstring& d) { report(0.2 + 0.7 * f, d); });
    auto it = dl.ok.find(id);
    if (it == dl.ok.end()) return fail(tr("mods.err.download"));
    auto file = pickWorkshopFile(it->second, effectiveTml(tmlVersion));
    if (!file) return fail(tr("mods.err.notml"));
    report(0.92, tr("mods.installing"));
    auto r = installTmodIntoProfile(*file, p, error);
    if (!r) return std::nullopt;
    auto cache = loadWorkshopCache(cacheFile);
    if (auto info = readTmodHeader(*file)) cache[id] = {info->name, info->version};
    saveWorkshopCache(cacheFile, cache);
    report(1, tr("mods.installed"));
    return r;
}
