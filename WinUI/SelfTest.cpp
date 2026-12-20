#include "corepch.h"
#include "SelfTest.h"

#include <fstream>
#include <mutex>

#include "Core.h"
#include "Tmod.h"
#include "ModResolver.h"
#include "Pack.h"
#include "Zip.h"
#include "SteamCmd.h"
#include "Instances.h"
#include "Launch.h"
#include "FileAssoc.h"
#include "Strings.h"
#include "ConsoleMirror.h"
#include "Updater.h"
#include "Memory.h"
#include "SteamLocate.h"
#include <thread>
#include "Xnb.h"
#include "GameFiles.h"
#include "GameArt.h"
#include "Ddns.h"
#include <algorithm>
#include <iterator>

// ---------------------------------------------------------------- runner

std::vector<SelfTestCase>& selfTestRegistry() {
    static std::vector<SelfTestCase> tests;
    return tests;
}

static std::vector<std::wstring>* g_failures = nullptr;

void selfTestFail(int line, const char* expr, const std::wstring& detail) {
    std::wstring e(expr, expr + strlen(expr));
    if (g_failures) g_failures->push_back(L"linea " + std::to_wstring(line) + L": " + e + L" -- " + detail);
}

fs::path selfTestTempDir(const std::wstring& name) {
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    // Por proceso: varias copias del proyecto pueden correr pruebas a la vez sin pisarse.
    fs::path dir = fs::path(tmp) / L"GestorServidorTerraria" / L"selftest" / std::to_wstring(GetCurrentProcessId()) / name;
    std::error_code ec;
    fs::remove_all(dir, ec);
    fs::create_directories(dir, ec);
    return dir;
}

static std::string utf8(const std::wstring& w) {
    if (w.empty()) return {};
    int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
    std::string s(n, '\0');
    WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr);
    return s;
}

int runSelfTests(const std::wstring& filter, const fs::path& outPath) {
    winrt::init_apartment(winrt::apartment_type::multi_threaded);
    std::ofstream out(outPath, std::ios::binary | std::ios::trunc);
    int passed = 0, failed = 0;
    for (auto& t : selfTestRegistry()) {
        std::wstring name(t.name, t.name + strlen(t.name));
        bool exclude = !filter.empty() && filter[0] == L'-';  // "-x": todos menos los que contienen x
        if (exclude && name.find(filter.substr(1)) != std::wstring::npos) continue;
        if (!exclude && !filter.empty() && filter != L"all" && name.find(filter) == std::wstring::npos) continue;
        std::vector<std::wstring> failures;
        g_failures = &failures;
        try {
            t.fn();
        } catch (const winrt::hresult_error& e) {
            failures.push_back(L"excepcion WinRT: " + std::wstring(e.message()));
        } catch (const std::exception& e) {
            std::string m = e.what();
            failures.push_back(L"excepcion: " + std::wstring(m.begin(), m.end()));
        } catch (...) {
            failures.push_back(L"excepcion desconocida");
        }
        g_failures = nullptr;
        if (failures.empty()) {
            passed++;
            out << "PASS " << utf8(name) << "\n";
        } else {
            failed++;
            for (auto& f : failures) out << "FAIL " << utf8(name) << ": " << utf8(f) << "\n";
        }
        out.flush();
    }
    out << passed << " passed, " << failed << " failed\n";
    return (failed == 0 && passed > 0) ? 0 : 1;
}

// ---------------------------------------------------------------- rutas usadas por los tests

static const fs::path kWorkshop = L"C:\\Program Files (x86)\\Steam\\steamapps\\workshop\\content\\1281930";
static fs::path mainModsDir() { return worldsDir().parent_path() / L"Mods"; }

// ---------------------------------------------------------------- Task 1: Tmod

TEST(tmod_header_workshop) {
    auto info = readTmodHeader(kWorkshop / L"2824688072" / L"2026.6" / L"CalamityMod.tmod");
    CHECK(info.has_value(), L"no se leyo la cabecera");
    if (!info) return;
    CHECK(info->name == L"CalamityMod", info->name);
    CHECK(info->version == L"2.2.4", info->version);
    CHECK(info->tmlVersion.rfind(L"2026.6", 0) == 0, info->tmlVersion);
}

TEST(tmod_header_local) {
    auto info = readTmodHeader(mainModsDir() / L"ColoredDamageTypes.tmod");
    CHECK(info.has_value(), L"no se leyo la cabecera");
    if (!info) return;
    CHECK(info->name == L"ColoredDamageTypes", info->name);
    CHECK(info->version == L"1.8.5", info->version);
}

TEST(tmod_header_invalid) {
    fs::path f = selfTestTempDir(L"tmod_invalid") / L"no_es_tmod.tmod";
    std::ofstream(f, std::ios::binary) << "esto no es un tmod";
    CHECK(!readTmodHeader(f).has_value(), L"acepto un archivo que no es .tmod");
    CHECK(!readTmodHeader(f.parent_path() / L"no_existe.tmod").has_value(), L"acepto un archivo inexistente");
}

TEST(sha256_known) {
    fs::path f = selfTestTempDir(L"sha256") / L"abc.txt";
    std::ofstream(f, std::ios::binary) << "abc";
    std::wstring h = sha256File(f);
    CHECK(h == L"ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad", h);
}

// ---------------------------------------------------------------- Task 2: ModResolver

static const fs::path kTml = L"C:\\Program Files (x86)\\Steam\\steamapps\\common\\tModLoader";

static const ResolvedMod* findMod(const std::vector<ResolvedMod>& mods, const std::wstring& name) {
    for (auto& m : mods)
        if (m.name == name) return &m;
    return nullptr;
}

static std::vector<ResolvedMod> resolveReal(std::vector<std::wstring>* missing) {
    auto names = readEnabledJson(mainModsDir() / L"enabled.json");
    return resolveMods(names, mainModsDir(), kWorkshop, installedTmlVersion(kTml), missing);
}

TEST(resolve_versions) {
    CHECK(compareVersions(L"1.2.10", L"1.2.9") > 0, L"1.2.10 > 1.2.9");
    CHECK(compareVersions(L"2.0", L"2.0.0") == 0, L"2.0 == 2.0.0");
    CHECK(compareVersions(L"1.3.11.2", L"1.3.15.1") < 0, L"1.3.11.2 < 1.3.15.1");
    CHECK(installedTmlVersion(kTml) == L"2026.10.3.1", installedTmlVersion(kTml));
    CHECK(!readEnabledJson(mainModsDir() / L"enabled.json").empty(), L"enabled.json vacio");
}

TEST(resolve_count) {
    std::vector<std::wstring> missing;
    auto mods = resolveReal(&missing);
    // Uno por cada mod activado (el usuario puede activar/desactivar: se compara con su enabled.json).
    size_t enabled = readEnabledJson(mainModsDir() / L"enabled.json").size();
    CHECK(mods.size() == enabled, std::to_wstring(mods.size()) + L" de " + std::to_wstring(enabled));
    CHECK(missing.empty(), missing.empty() ? L"" : missing[0]);
}

TEST(resolve_workshop) {
    auto mods = resolveReal(nullptr);
    auto m = findMod(mods, L"CalamityMod");
    CHECK(m != nullptr, L"falta CalamityMod");
    if (!m) return;
    CHECK(m->source == ModSource::Workshop, L"deberia ser Workshop");
    CHECK(m->workshopId == L"2824688072", m->workshopId);
    CHECK(m->version == L"2.2.4", m->version);
    CHECK(m->file.parent_path().filename() == L"2026.6", m->file.wstring());
    auto picked = pickWorkshopFile(kWorkshop / L"2824688072", L"2026.10.3.1");
    CHECK(picked && *picked == m->file, L"pickWorkshopFile no coincide");
}

TEST(resolve_local_wins) {
    auto mods = resolveReal(nullptr);
    // Remnants: copia local 1.5.44.3 y Workshop 2.1.0.4 -> gana la mas nueva (Workshop).
    auto p = findMod(mods, L"Remnants");
    CHECK(p && p->source == ModSource::Workshop && p->version == L"2.1.0.4", p ? p->version : L"falta");
    // ColoredDamageTypes solo existe suelto -> Local.
    auto c = findMod(mods, L"ColoredDamageTypes");
    CHECK(c && c->source == ModSource::Local, L"ColoredDamageTypes deberia ser Local");
    auto w = findMod(mods, L"WombatQOL");
    CHECK(w && w->source == ModSource::Workshop && w->version == L"1.3.15.1", w ? w->version : L"falta");
    auto i = findMod(mods, L"InfernumModeMusic");  // la carpeta mas nueva no es la de version de mod mas alta
    CHECK(i && i->version == L"2.0.1.8", i ? i->version : L"falta");
}

TEST(resolve_split) {
    auto mods = resolveReal(nullptr);
    // Sueltos en Mods\ y sin suscripcion en el Workshop (copias bajadas a mano el 2026-12-13).
    std::vector<std::wstring> expectedLocal = {L"CalamityFlamethrowers", L"ColoredDamageTypes", L"ParticleLibrary",
                                               L"PetsOverhaul", L"RainOverhaul", L"ShorterRespawn",
                                               L"StructureHelper", L"SummonersAssociation"};
    int ws = 0, local = 0;
    for (auto& m : mods) (m.source == ModSource::Workshop ? ws : local)++;
    CHECK(ws + local == (int)mods.size() && ws >= 25, std::to_wstring(ws));
    for (auto& n : expectedLocal) {
        auto m = findMod(mods, n);
        CHECK(m && m->source == ModSource::Local, n);
    }
}

TEST(resolve_missing) {
    std::vector<std::wstring> missing;
    auto mods = resolveMods({L"CalamityMod", L"NoExiste"}, mainModsDir(), kWorkshop, L"2026.10.3.1", &missing);
    CHECK(mods.size() == 1, std::to_wstring(mods.size()));
    CHECK(missing.size() == 1 && missing[0] == L"NoExiste", L"NoExiste deberia faltar");
}

// ---------------------------------------------------------------- Task 3: Zip + Pack

static std::string slurp(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    return std::string((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
}

TEST(pack_zip_roundtrip) {
    fs::path base = selfTestTempDir(L"zip");
    fs::create_directories(base / L"src" / L"sub");
    std::ofstream(base / L"src" / L"a.txt", std::ios::binary) << "hola";
    std::ofstream(base / L"src" / L"sub" / L"b.txt", std::ios::binary) << "mundo";
    CHECK(zipDirectory(base / L"src", base / L"x.zip"), L"zipDirectory fallo");
    CHECK(unzipTo(base / L"x.zip", base / L"dst"), L"unzipTo fallo");
    CHECK(slurp(base / L"dst" / L"a.txt") == "hola", L"a.txt distinto");
    CHECK(slurp(base / L"dst" / L"sub" / L"b.txt") == "mundo", L"sub/b.txt distinto");
}

TEST(pack_json_roundtrip) {
    PackManifest m;
    m.name = L"Calamity con amigos ñ";
    m.version = L"3";
    m.tmlVersion = L"2026.10.3.1";
    m.createdAt = L"2026-12-13T02:10:00";
    m.mods.push_back({L"CalamityMod", L"2.2.4", L"workshop", L"2824688072", L"ab12", 120300000});
    m.mods.push_back({L"SkippysWaves", L"1.0.5", L"embedded", L"", L"cd34", 98900000});
    auto back = manifestFromJson(manifestToJson(m));
    CHECK(back.has_value(), L"no se pudo leer el JSON generado");
    if (!back) return;
    CHECK(back->format == 1 && back->name == m.name && back->version == m.version, back->name);
    CHECK(back->tmlVersion == m.tmlVersion && back->createdAt == m.createdAt, back->tmlVersion);
    CHECK(back->mods.size() == 2, std::to_wstring(back->mods.size()));
    if (back->mods.size() != 2) return;
    for (int i = 0; i < 2; i++) {
        auto &a = m.mods[i], &b = back->mods[i];
        CHECK(a.name == b.name && a.version == b.version && a.source == b.source && a.workshopId == b.workshopId &&
                  a.sha256 == b.sha256 && a.size == b.size,
              b.name);
    }
}

TEST(pack_json_invalid) {
    CHECK(!manifestFromJson(L"{\"format\": 99, \"name\": \"x\", \"mods\": []}").has_value(), L"acepto format 99");
    CHECK(!manifestFromJson(L"esto no es json").has_value(), L"acepto basura");
    CHECK(!manifestFromJson(L"{\"format\": 1}").has_value(), L"acepto manifiesto sin nombre ni mods");
}

TEST(pack_json_malicious) {
    auto mk = [](const std::wstring& name, const std::wstring& source, const std::wstring& id) {
        return L"{\"format\":1,\"name\":\"x\",\"mods\":[{\"name\":\"" + name + L"\",\"version\":\"1\",\"source\":\"" +
               source + L"\",\"workshopId\":\"" + id + L"\"}]}";
    };
    CHECK(manifestFromJson(mk(L"CalamityMod", L"workshop", L"2824688072")).has_value(), L"rechazo un mod valido");
    CHECK(manifestFromJson(mk(L"Mod_2", L"embedded", L"")).has_value(), L"rechazo un nombre con _ y numeros");
    CHECK(!manifestFromJson(mk(L"..\\\\..\\\\Mods\\\\CalamityMod", L"embedded", L"")).has_value(), L"acepto ..\\ en el nombre");
    CHECK(!manifestFromJson(mk(L"C:\\\\x", L"embedded", L"")).has_value(), L"acepto ruta absoluta");
    CHECK(!manifestFromJson(mk(L"a b", L"embedded", L"")).has_value(), L"acepto espacio en el nombre");
    CHECK(!manifestFromJson(mk(L"X", L"workshop", L"123 +quit")).has_value(), L"acepto id con comandos");
    CHECK(!manifestFromJson(mk(L"X", L"workshop", L"abc")).has_value(), L"acepto id no numerico");
    CHECK(!manifestFromJson(mk(L"X", L"workshop", L"123456789012345678901")).has_value(), L"acepto id de 21 digitos");
}

TEST(pack_export_real) {
    std::string enabledBefore = slurp(mainModsDir() / L"enabled.json");
    fs::path base = selfTestTempDir(L"export");
    std::wstring err;
    double lastProgress = -1;
    bool ok = exportPack(L"ZZPrueba Export ñ", base / L"ZZPrueba Export ñ.tmpack",
                         [&](double f, const std::wstring&) { lastProgress = f; }, &err);
    CHECK(ok, L"exportPack fallo: " + err);
    if (!ok) return;
    CHECK(lastProgress >= 0.99, L"el progreso no llego al final");
    auto m = readPack(base / L"ZZPrueba Export ñ.tmpack", base / L"extraido", &err);
    CHECK(m.has_value(), L"readPack fallo: " + err);
    if (!m) return;
    CHECK(m->name == L"ZZPrueba Export ñ", m->name);
    CHECK(m->tmlVersion == L"2026.10.3.1", m->tmlVersion);
    auto real = resolveReal(nullptr);
    int realLocal = 0;
    for (auto& r : real) realLocal += r.source == ModSource::Local;
    CHECK(m->mods.size() == real.size(), std::to_wstring(m->mods.size()));
    int embedded = 0;
    for (auto& mod : m->mods) embedded += mod.source == L"embedded";
    CHECK(embedded == realLocal, std::to_wstring(embedded) + L" vs " + std::to_wstring(realLocal));
    std::string install = slurp(base / L"extraido" / L"Mods" / L"install.txt");
    CHECK(std::count(install.begin(), install.end(), '\n') == (long long)(real.size() - realLocal), L"install.txt: una linea por mod del Workshop");
    CHECK(slurp(base / L"extraido" / L"Mods" / L"tmlversion.txt") == "2026.10.3.1", L"tmlversion.txt");
    CHECK(slurp(base / L"extraido" / L"Mods" / L"enabled.json") == enabledBefore, L"enabled.json del pack distinto");
    int tmods = 0;
    std::error_code ec;
    for (auto& e : fs::directory_iterator(base / L"extraido" / L"Mods", ec)) tmods += e.path().extension() == L".tmod";
    CHECK(tmods == embedded, std::to_wstring(tmods));
    CHECK(fs::exists(base / L"extraido" / L"ModConfigs" / L"BAM_BAMServerConfig.json"), L"faltan ModConfigs");
    for (auto& mod : m->mods)
        if (mod.name == L"SkippysWaves")
            CHECK(mod.sha256 == sha256File(mainModsDir() / L"SkippysWaves.tmod"), L"hash de SkippysWaves");
    CHECK(slurp(mainModsDir() / L"enabled.json") == enabledBefore, L"exportar cambio el enabled.json normal");
    fs::remove_all(base, ec);
}

// ---------------------------------------------------------------- Task 4: SteamCMD

TEST(steamcmd_download_small) {
    std::wstring err;
    CHECK(managerRoot().filename() == L"TerrariaServerManager", managerRoot().wstring());
    bool ok = ensureSteamCmd(nullptr, &err);
    CHECK(ok, L"ensureSteamCmd: " + err);
    if (!ok) return;
    CHECK(fs::exists(steamCmdDir() / L"steamcmd.exe"), L"falta steamcmd.exe");
    double last = -1;
    auto r = downloadWorkshopItems({L"3312585151"}, [&](double f, const std::wstring&) { last = f; });
    CHECK(r.failed.empty(), L"fallo la descarga de 3312585151");
    CHECK(r.ok.count(L"3312585151") == 1, L"no esta en ok");
    if (!r.ok.count(L"3312585151")) return;
    auto file = pickWorkshopFile(r.ok[L"3312585151"], L"2026.10.3.1");
    CHECK(file.has_value(), L"no hay .tmod compatible en " + r.ok[L"3312585151"].wstring());
    if (file) {
        auto info = readTmodHeader(*file);
        CHECK(info && info->name == L"MultiplayerCursors", L"el .tmod no es MultiplayerCursors");
    }
    CHECK(last >= 0.99, L"progreso no llego al final");
}

TEST(steamcmd_bad_id) {
    auto start = GetTickCount64();
    auto r = downloadWorkshopItems({L"1"}, nullptr);
    CHECK(r.ok.empty(), L"el id 1 no deberia descargarse");
    CHECK(r.failed.size() == 1 && r.failed[0] == L"1", L"el id 1 deberia estar en failed");
    CHECK(GetTickCount64() - start < 180000, L"tardo mas de 3 minutos");
}

// ---------------------------------------------------------------- Task 5: Instancias

static std::string g_enabledAtImportStart;
static std::string g_modsListAtImportStart;

static std::string listDir(const fs::path& d) {
    std::string s;
    std::error_code ec;
    for (auto& e : fs::directory_iterator(d, ec)) s += winrt::to_string(e.path().filename().wstring()) + "|";
    return s;
}

// Pack de prueba: MultiplayerCursors (Workshop) + ShorterRespawn (incrustado) + ModConfigs\Prueba.json.
static fs::path makeTestPack(const std::wstring& packName, const std::wstring& tmlVersion,
                             const std::wstring& extraBadId = L"") {
    fs::path base = selfTestTempDir(L"pack-" + std::to_wstring(GetTickCount64()));
    fs::path src = base / L"src";
    fs::create_directories(src / L"Mods");
    fs::create_directories(src / L"ModConfigs");
    PackManifest m;
    m.name = packName;
    m.version = L"1";
    m.tmlVersion = tmlVersion;
    m.createdAt = L"2026-12-13T03:00:00";
    auto cached = pickWorkshopFile(steamCmdDir() / L"steamapps" / L"workshop" / L"content" / L"1281930" / L"3312585151",
                                   L"2026.10.3.1");
    m.mods.push_back({L"MultiplayerCursors", L"1.1.2", L"workshop", L"3312585151", cached ? sha256File(*cached) : L"", 0});
    fs::copy_file(mainModsDir() / L"ShorterRespawn.tmod", src / L"Mods" / L"ShorterRespawn.tmod");
    m.mods.push_back({L"ShorterRespawn", L"1.2", L"embedded", L"", sha256File(src / L"Mods" / L"ShorterRespawn.tmod"), 0});
    std::string enabled = "[\r\n  \"MultiplayerCursors\",\r\n  \"ShorterRespawn\"";
    std::string install = "3312585151\r\n";
    if (!extraBadId.empty()) {
        m.mods.push_back({L"ModFalso", L"1.0", L"workshop", extraBadId, L"", 0});
        enabled += ",\r\n  \"ModFalso\"";
        install += winrt::to_string(extraBadId) + "\r\n";
    }
    enabled += "\r\n]";
    std::ofstream(src / L"Mods" / L"enabled.json", std::ios::binary) << enabled;
    std::ofstream(src / L"Mods" / L"install.txt", std::ios::binary) << install;
    std::ofstream(src / L"Mods" / L"tmlversion.txt", std::ios::binary) << winrt::to_string(tmlVersion);
    std::ofstream(src / L"ModConfigs" / L"Prueba.json", std::ios::binary) << "{\"x\":1}";
    std::ofstream(src / L"pack.json", std::ios::binary) << winrt::to_string(manifestToJson(m));
    fs::path pack = base / L"prueba.tmpack";
    zipDirectory(src, pack);
    return pack;
}

static std::optional<Instance> findInstance(const std::wstring& name) {
    for (auto& i : listInstances())
        if (i.name == name) return i;
    return std::nullopt;
}

TEST(import_basic) {
    g_enabledAtImportStart = slurp(mainModsDir() / L"enabled.json");
    g_modsListAtImportStart = listDir(mainModsDir());
    CHECK(instancesDir() == managerRoot() / L"Instancias", instancesDir().wstring());
    std::wstring name = L"ZZPrueba Ñandú: 1/2";
    auto pack = makeTestPack(name, L"2026.10.3.1");
    std::wstring err;
    auto r = importPack(pack, std::nullopt, nullptr, &err);
    CHECK(r.has_value(), L"importPack: " + err);
    if (!r) return;
    auto& inst = r->instance;
    CHECK(inst.name == name, inst.name);
    CHECK(inst.dir.parent_path() == instancesDir(), inst.dir.wstring());
    CHECK(inst.dir.filename().wstring().find_first_of(L"\\/:*?\"<>|") == std::wstring::npos, inst.dir.wstring());
    CHECK(fs::exists(inst.dir / L"Mods" / L"MultiplayerCursors.tmod"), L"falta MultiplayerCursors.tmod");
    CHECK(fs::exists(inst.dir / L"Mods" / L"ShorterRespawn.tmod"), L"falta ShorterRespawn.tmod");
    CHECK(readEnabledJson(inst.dir / L"Mods" / L"enabled.json").size() == 2, L"enabled.json de la instancia");
    CHECK(fs::exists(inst.dir / L"ModConfigs" / L"Prueba.json"), L"faltan ModConfigs");
    CHECK(fs::exists(inst.dir / L"Players") && fs::exists(inst.dir / L"Worlds"), L"faltan Players/Worlds");
    CHECK(fs::exists(inst.dir / L"config.json"), L"falta config.json copiado");
    CHECK(!inst.incomplete && r->failed.empty(), L"no deberia estar incompleta");
    CHECK(r->changedVersions.empty(), r->changedVersions.empty() ? L"" : r->changedVersions[0]);
    CHECK(!r->tmlMismatch, L"no deberia avisar de version de tML");
    auto listed = findInstance(name);
    CHECK(listed && listed->manifest.mods.size() == 2, L"listInstances no la muestra");
}

TEST(import_exists) {
    std::wstring name = L"ZZPrueba Existe";
    auto pack = makeTestPack(name, L"2026.10.3.1");
    std::wstring err;
    auto first = importPack(pack, std::nullopt, nullptr, &err);
    CHECK(first.has_value(), L"primera importacion: " + err);
    if (!first) return;
    fs::path dir = first->instance.dir;
    std::ofstream(dir / L"Worlds" / L"x.wld") << "mundo";
    std::ofstream(dir / L"Players" / L"y.plr") << "pj";
    err.clear();
    CHECK(!importPack(pack, std::nullopt, nullptr, &err).has_value() && err == L"EXISTE", L"esperaba EXISTE: " + err);
    CHECK(importPack(pack, ExistingAction::Update, nullptr, &err).has_value(), L"Update: " + err);
    CHECK(fs::exists(dir / L"Worlds" / L"x.wld") && fs::exists(dir / L"Players" / L"y.plr"), L"Update borro mundos/personajes");
    CHECK(importPack(pack, ExistingAction::Replace, nullptr, &err).has_value(), L"Replace: " + err);
    CHECK(!fs::exists(dir / L"Worlds" / L"x.wld") && !fs::exists(dir / L"Players" / L"y.plr"), L"Replace no limpio");
}

TEST(import_tml_mismatch) {
    auto pack = makeTestPack(L"ZZPrueba TmlVieja", L"2025.1.1.1");
    std::wstring err;
    auto r = importPack(pack, std::nullopt, nullptr, &err);
    CHECK(r.has_value(), L"importPack: " + err);
    CHECK(r && r->tmlMismatch, L"deberia avisar de version de tML");
}

TEST(import_failed_mod) {
    auto pack = makeTestPack(L"ZZPrueba Falla", L"2026.10.3.1", L"1");
    std::wstring err;
    auto r = importPack(pack, std::nullopt, nullptr, &err);
    CHECK(r.has_value(), L"importPack: " + err);
    if (!r) return;
    CHECK(r->instance.incomplete, L"deberia quedar incompleta");
    CHECK(r->failed.size() == 1 && r->failed[0] == L"1", L"failed deberia ser {1}");
    CHECK(r->instance.missingMods.size() == 1 && r->instance.missingMods[0] == L"ModFalso", L"missingMods");
    CHECK(fs::exists(r->instance.dir / L"Mods" / L"MultiplayerCursors.tmod"), L"el resto deberia estar");
    auto listed = findInstance(L"ZZPrueba Falla");
    CHECK(listed && listed->incomplete, L"listInstances deberia marcarla incompleta");
    if (!listed) return;
    auto rep = repairInstance(*listed, nullptr);
    CHECK(rep.failed.size() == 1 && rep.instance.incomplete, L"reparar no puede arreglar el id 1");
    CHECK(fs::exists(listed->dir / L"Mods" / L"ShorterRespawn.tmod"), L"reparar borro mods");
}

TEST(import_players) {
    auto inst = findInstance(L"ZZPrueba Existe");
    CHECK(inst.has_value(), L"falta la instancia Prueba Existe");
    auto players = mainPlayers();
    CHECK(!players.empty(), L"no encontre personajes del juego normal");
    if (!inst || players.empty()) return;
    CHECK(copyPlayerToInstance(players[0], *inst), L"copyPlayerToInstance fallo");
    CHECK(fs::exists(inst->dir / L"Players" / players[0].filename()), L"no se copio el .plr");
    CHECK(fs::exists(players[0]), L"el original deberia seguir");
}

TEST(import_export_instance) {
    auto pack = makeTestPack(L"ZZPrueba Reexport", L"2026.10.3.1");
    std::wstring err;
    auto r = importPack(pack, ExistingAction::Replace, nullptr, &err);
    CHECK(r.has_value(), L"importPack: " + err);
    if (!r) return;
    fs::path out = selfTestTempDir(L"reexport") / L"re.tmpack";
    CHECK(exportInstance(r->instance, out, &err), L"exportInstance: " + err);
    auto m = readPack(out, out.parent_path() / L"x", &err);
    CHECK(m.has_value(), L"readPack: " + err);
    if (!m) return;
    CHECK(m->name == L"ZZPrueba Reexport" && m->mods.size() == 2, m->name);
    CHECK(fs::exists(out.parent_path() / L"x" / L"Mods" / L"ShorterRespawn.tmod"), L"falta el mod incrustado");
    CHECK(!fs::exists(out.parent_path() / L"x" / L"Mods" / L"MultiplayerCursors.tmod"), L"no debe incrustar mods del Workshop");
    CHECK(slurp(out.parent_path() / L"x" / L"Mods" / L"install.txt") == "3312585151\r\n", L"install.txt");
    CHECK(fs::exists(out.parent_path() / L"x" / L"ModConfigs" / L"Prueba.json"), L"faltan ModConfigs");
    CHECK(readEnabledJson(out.parent_path() / L"x" / L"Mods" / L"enabled.json").size() == 2, L"enabled.json");
}

TEST(import_missing_embedded) {
    // Pack que declara un mod incluido que no viene en el archivo.
    fs::path base = selfTestTempDir(L"missing-embedded");
    fs::create_directories(base / L"src" / L"Mods");
    PackManifest m;
    m.name = L"ZZPrueba Fantasma";
    m.version = L"1";
    m.tmlVersion = L"2026.10.3.1";
    m.mods.push_back({L"Fantasma", L"1.0", L"embedded", L"", L"abc", 0});
    std::ofstream(base / L"src" / L"pack.json", std::ios::binary) << winrt::to_string(manifestToJson(m));
    zipDirectory(base / L"src", base / L"f.tmpack");
    std::wstring err;
    auto r = importPack(base / L"f.tmpack", ExistingAction::Replace, nullptr, &err);
    CHECK(r.has_value(), L"importPack: " + err);
    if (!r) return;
    CHECK(r->instance.incomplete, L"deberia quedar incompleta");
    CHECK(std::find(r->instance.missingMods.begin(), r->instance.missingMods.end(), L"Fantasma") != r->instance.missingMods.end(),
          L"Fantasma deberia estar en missingMods");
}

TEST(import_in_use_and_players) {
    auto pack = makeTestPack(L"ZZPrueba EnUso", L"2026.10.3.1");
    std::wstring err;
    auto r = importPack(pack, ExistingAction::Replace, nullptr, &err);
    CHECK(r.has_value(), L"importPack: " + err);
    if (!r) return;
    CHECK(!instanceInUse(r->instance), L"no deberia estar en uso");
    HANDLE h = CreateFileW((r->instance.dir / L"Mods" / L"ShorterRespawn.tmod").c_str(), GENERIC_READ, FILE_SHARE_READ,
                           nullptr, OPEN_EXISTING, 0, nullptr);
    CHECK(h != INVALID_HANDLE_VALUE, L"no pude abrir el .tmod");
    CHECK(instanceInUse(r->instance), L"con un archivo abierto deberia estar en uso");
    err.clear();
    CHECK(!importPack(pack, ExistingAction::Replace, nullptr, &err).has_value() && err == L"EN_USO",
          L"Reemplazar una instancia en uso deberia negarse: " + err);
    CHECK(fs::exists(r->instance.dir / L"Mods" / L"MultiplayerCursors.tmod"), L"no debe borrar nada si esta en uso");
    if (h != INVALID_HANDLE_VALUE) CloseHandle(h);
    CHECK(!instanceInUse(r->instance), L"al cerrar ya no deberia estar en uso");
    CHECK(fs::exists(r->instance.dir / L"pack.json"), L"la comprobacion no debe mover la instancia");

    // Copiar dos veces un personaje no debe perder la copia anterior.
    auto players = mainPlayers();
    if (players.empty()) return;
    fs::path inInst = r->instance.dir / L"Players" / players[0].filename();
    CHECK(copyPlayerToInstance(players[0], r->instance), L"primera copia");
    std::ofstream(inInst, std::ios::binary | std::ios::trunc) << "progreso en el modpack";
    CHECK(copyPlayerToInstance(players[0], r->instance), L"segunda copia");
    bool kept = false;
    std::error_code ec;
    for (auto& e : fs::directory_iterator(r->instance.dir / L"Players", ec))
        if (e.path().filename().wstring().find(L".bak") != std::wstring::npos && slurp(e.path()) == "progreso en el modpack")
            kept = true;
    CHECK(kept, L"la copia anterior del personaje deberia quedar como .bak");
}

TEST(import_leftover_folder) {
    // Carpeta a medias de una importacion cortada (sin pack.json): no debe bloquear la siguiente.
    fs::path leftover = instancesDir() / L"ZZPrueba Resto";
    fs::create_directories(leftover / L"Mods");
    std::ofstream(leftover / L"Mods" / L"basura.tmod") << "x";
    std::wstring err;
    auto r = importPack(makeTestPack(L"ZZPrueba Resto", L"2026.10.3.1"), std::nullopt, nullptr, &err);
    CHECK(r.has_value(), L"importPack: " + err);
    CHECK(!fs::exists(leftover / L"Mods" / L"basura.tmod"), L"deberia limpiar la carpeta a medias");
}

TEST(minor_delete_guard) {
    // Nunca llamar deleteInstance con rutas peligrosas en un test: si la proteccion fallara, borraria de verdad.
    CHECK(!isInstanceFolder(instancesDir() / L"."), L"Instancias\\. no es una instancia");
    CHECK(!isInstanceFolder(instancesDir() / L".."), L"Instancias\\.. no es una instancia");
    CHECK(!isInstanceFolder(instancesDir() / L"a" / L".." / L".."), L"a\\..\\.. no es una instancia");
    CHECK(!isInstanceFolder(instancesDir()), L"Instancias misma no es una instancia");
    CHECK(!isInstanceFolder(mainModsDir()), L"la carpeta Mods normal no es una instancia");
    CHECK(!isInstanceFolder(L""), L"ruta vacia");
    CHECK(isInstanceFolder(instancesDir() / L"Algo"), L"Instancias\\Algo si lo es");
    CHECK(!isInstanceFolder(instancesDir() / L"Algo" / L"Mods"), L"subcarpeta de una instancia no lo es");
}

TEST(minor_folder_names) {
    CHECK(safeFolderName(L"CON") != L"CON", L"CON es un nombre reservado");
    CHECK(safeFolderName(L"nul") != L"nul", L"nul es un nombre reservado");
    CHECK(safeFolderName(L"COM1") != L"COM1", L"COM1 es un nombre reservado");
    CHECK(safeFolderName(std::wstring(300, L'a')).size() <= 80, L"nombre demasiado largo");
    std::wstring err;
    auto a = importPack(makeTestPack(L"ZZPrueba A:B", L"2026.10.3.1"), ExistingAction::Replace, nullptr, &err);
    auto b = importPack(makeTestPack(L"ZZPrueba A/B", L"2026.10.3.1"), ExistingAction::Replace, nullptr, &err);
    CHECK(a && b, L"dos packs distintos con la misma carpeta: " + err);
    if (a && b) CHECK(a->instance.dir != b->instance.dir, L"deberian quedar en carpetas distintas");
}

TEST(minor_unicode_zip) {
    fs::path base = selfTestTempDir(L"unicode-\u0142\u65e5\u672c");
    fs::create_directories(base / L"src" / L"Mods");
    std::ofstream(base / L"src" / L"Mods" / L"a.txt", std::ios::binary) << "x";
    CHECK(zipDirectory(base / L"src", base / L"p\u0142.tmpack"), L"zip en ruta no latina");
    CHECK(unzipTo(base / L"p\u0142.tmpack", base / L"dst"), L"unzip en ruta no latina");
    CHECK(slurp(base / L"dst" / L"Mods" / L"a.txt") == "x", L"contenido distinto");
}

TEST(minor_empty_tml_and_size) {
    std::wstring err;
    auto r = importPack(makeTestPack(L"ZZPrueba SinTml", L""), ExistingAction::Replace, nullptr, &err);
    CHECK(r.has_value(), L"importPack: " + err);
    if (!r) return;
    CHECK(!r->tmlMismatch, L"sin version en el pack no deberia avisar de diferencia");
    std::optional<Instance> listed;
    for (auto& i : listInstances())
        if (i.name == L"ZZPrueba SinTml") listed = i;
    CHECK(listed && listed->sizeBytes > 1000, L"la instancia deberia informar su tamano");
}

TEST(minor_config_legacy_key) {
    Config c;
    c.connection = L"ip";
    std::string text = serializeConfig(c);
    CHECK(text.find("conexion=ip") != std::string::npos, L"falta conexion");
    CHECK(text.find("lobby_steam=off") != std::string::npos, L"la version de consola necesita lobby_steam=off");
    c.connection = L"steam-private";
    CHECK(serializeConfig(c).find("lobby_steam=private") != std::string::npos, L"lobby_steam=private");
    CHECK(parseConfig(serializeConfig(c)).connection == L"steam-private", L"ida y vuelta");
}

TEST(minor_steamcmd_progress_and_cancel) {
    double maxProgress = 0;
    auto r = downloadWorkshopItems({L"3312585151", L"1"}, [&](double f, const std::wstring&) { maxProgress = std::max(maxProgress, f); });
    CHECK(maxProgress <= 1.0001, L"el progreso paso de 100%");
    // Cancelar una descarga grande (CalamityModMusic, ~190 MB) debe cortar en segundos.
    // Quitar solo la copia en cache de ese item (dentro de la carpeta de SteamCMD de la app) para que baje de verdad.
    std::error_code ec;
    fs::path cached = steamCmdDir() / L"steamapps" / L"workshop" / L"content" / L"1281930" / L"2824688266";
    if (cached.parent_path().filename() == L"1281930" && cached.wstring().find(L"TerrariaServerManager\\steamcmd") != std::wstring::npos)
        fs::remove_all(cached, ec);
    std::thread canceller([] {
        Sleep(4000);
        cancelDownloads();
    });
    auto start = GetTickCount64();
    auto big = downloadWorkshopItems({L"2824688266"}, nullptr);
    canceller.join();
    CHECK(GetTickCount64() - start < 30000, L"cancelar tardo demasiado");
    CHECK(big.failed.size() == 1, L"la descarga cancelada deberia quedar como fallida");
}

TEST(import_main_untouched) {
    CHECK(slurp(mainModsDir() / L"enabled.json") == g_enabledAtImportStart, L"cambio el enabled.json normal");
    CHECK(listDir(mainModsDir()) == g_modsListAtImportStart, L"cambio la carpeta Mods normal");
    for (auto& i : listInstances())
        if (i.name.rfind(L"ZZPrueba", 0) == 0) CHECK(deleteInstance(i), L"no pude borrar " + i.name);
    for (auto& i : listInstances()) CHECK(i.name.rfind(L"ZZPrueba", 0) != 0, L"quedo " + i.name);
    CHECK(!isInstanceFolder(mainModsDir()), L"deleteInstance aceptaria una carpeta fuera de Instancias");
}

// ---------------------------------------------------------------- Task 6: servidor en instancias

TEST(server_config_migration) {
    CHECK(parseConfig("lobby_steam=off\n").connection == L"ip", L"off -> ip");
    CHECK(parseConfig("lobby_steam=friends\n").connection == L"steam-friends", L"friends -> steam-friends");
    CHECK(parseConfig("lobby_steam=private\n").connection == L"steam-private", L"private -> steam-private");
    CHECK(parseConfig("conexion=ip\nlobby_steam=friends\n").connection == L"ip", L"conexion manda sobre lobby_steam");
    CHECK(parseConfig("prioridad_alta=0\n").highPriority == false, L"prioridad_alta=0");
    CHECK(parseConfig("").highPriority == true, L"prioridad alta por defecto");
    CHECK(parseConfig("puerto=7790\r\n").port == 7790, L"puerto con CRLF");
    fs::path inst = L"C:\\x\\Instancias\\Algo";
    CHECK(enabledJsonPath(inst) == inst / L"Mods" / L"enabled.json", enabledJsonPath(inst).wstring());
    CHECK(enabledJsonPath() == mainModsDir() / L"enabled.json", enabledJsonPath().wstring());
}

TEST(server_instance) {
    std::string enabledBefore = slurp(mainModsDir() / L"enabled.json");
    std::wstring err;
    auto r = importPack(makeTestPack(L"ZZPrueba Servidor", L"2026.10.3.1"), ExistingAction::Replace, nullptr, &err);
    CHECK(r.has_value(), L"importPack: " + err);
    if (!r) return;
    fs::path inst = r->instance.dir;

    Config cfg = loadConfig();
    cfg.connection = L"ip";
    cfg.port = 7790;
    cfg.highPriority = true;
    ServerOptions opts;
    opts.saveDir = inst;
    opts.createWorld = true;
    opts.worldName = L"PruebaMundo";
    opts.worldSize = 1;
    opts.difficulty = 1;
    opts.world = inst / L"Worlds" / L"PruebaMundo.wld";

    Server server;
    std::atomic<bool> started{false};
    std::vector<std::wstring> lines;
    std::mutex linesMutex;
    server.onStarted = [&] { started = true; };
    server.onLog = [&](const std::wstring& l) {
        std::lock_guard<std::mutex> lock(linesMutex);
        lines.push_back(l);
    };
    CHECK(server.start(cfg, opts), L"start fallo");
    for (int i = 0; i < 600 && !started && server.running(); i++) Sleep(1000);
    CHECK(started, L"el servidor no arranco en 10 minutos");
    CHECK(server.priorityClass() == ABOVE_NORMAL_PRIORITY_CLASS, std::to_wstring(server.priorityClass()));
    CHECK(fs::exists(opts.world), L"no se creo el mundo en la instancia");
    if (server.running()) server.send(L"exit");
    CHECK(server.waitExit(180000), L"no se cerro con exit");
    for (int i = 0; i < 90 && server.running(); i++) Sleep(1000);
    CHECK(server.leftoverProcesses() == 0, L"quedaron procesos del servidor vivos");
    if (server.running()) server.kill();
    fs::path log = server.logFile();
    server.cleanup();

    // El log del servidor debe mostrar la instancia y solo sus mods.
    CHECK(!log.empty(), L"no se detecto el log del servidor");
    std::string text = slurp(log);
    CHECK(text.find("-tmlsavedirectory") != std::string::npos, L"server.log no muestra -tmlsavedirectory");
    CHECK(text.find("Adding Content: MultiplayerCursors") != std::string::npos, L"no cargo MultiplayerCursors");
    CHECK(text.find("Adding Content: CalamityMod") == std::string::npos, L"cargo mods del Workshop normal");
    CHECK(slurp(mainModsDir() / L"enabled.json") == enabledBefore, L"cambio el enabled.json normal");
    deleteInstance(r->instance);
}

TEST(server_client_cmdline) {
    Config cfg;
    Instance inst;
    inst.name = L"Mi Pack";
    inst.dir = L"C:\\Users\\x\\Documents\\TerrariaServerManager\\Instancias\\Mi Pack";
    std::wstring cmd = clientCommandLine(cfg, inst);
    CHECK(cmd.rfind(L"\"" + (fs::path(cfg.tmlPath) / L"dotnet" / L"dotnet.exe").wstring() + L"\" tModLoader.dll", 0) == 0, cmd);
    CHECK(cmd.find(L"-tmlsavedirectory \"" + inst.dir.wstring() + L"\"") != std::wstring::npos, cmd);
    CHECK(cmd.find(L"-steamworkshopfolder none") != std::wstring::npos, cmd);
    CHECK(cmd.find(L"-server") == std::wstring::npos, cmd);
}

TEST(server_main_profile) {
    std::string enabledBefore = slurp(mainModsDir() / L"enabled.json");
    fs::path tmp = selfTestTempDir(L"main-profile");
    auto worlds = listWorlds();  // cualquier mundo real sirve: se usa una copia temporal
    CHECK(!worlds.empty(), L"no hay mundos para copiar");
    if (worlds.empty()) return;
    fs::path src = fs::path(worlds[0]).replace_extension(L"");
    fs::copy_file(fs::path(src).replace_extension(L".wld"), tmp / L"PruebaMain.wld");
    fs::copy_file(fs::path(src).replace_extension(L".twld"), tmp / L"PruebaMain.twld");
    Config cfg = loadConfig();
    cfg.connection = L"ip";
    cfg.port = 7791;
    cfg.highPriority = false;  // prueba pesada: no competir con otros programas
    ServerOptions opts;
    opts.world = tmp / L"PruebaMain.wld";
    Server server;
    std::atomic<bool> started{false};
    server.onStarted = [&] { started = true; };
    CHECK(server.start(cfg, opts), L"start fallo");
    for (int i = 0; i < 600 && !started && server.running(); i++) Sleep(1000);
    CHECK(started, L"el servidor no arranco");
    if (server.running()) server.send(L"exit");
    CHECK(server.waitExit(240000), L"no se cerro con exit");
    for (int i = 0; i < 90 && server.running(); i++) Sleep(1000);
    CHECK(server.leftoverProcesses() == 0, L"quedaron procesos del servidor vivos (submundos)");
    if (server.running()) server.kill();
    fs::path log = server.logFile();
    server.cleanup();
    CHECK(!log.empty(), L"no se detecto el log del servidor");
    std::string text = slurp(log);
    CHECK(text.find("Adding Content: CalamityMod (") != std::string::npos, L"el perfil normal no cargo Calamity");
    CHECK(text.find("-tmlsavedirectory") == std::string::npos, L"el perfil normal no debe usar -tmlsavedirectory");
    CHECK(slurp(mainModsDir() / L"enabled.json") == enabledBefore, L"cambio el enabled.json normal");
    std::error_code ec;
    fs::remove_all(tmp, ec);
}

// ---------------------------------------------------------------- Task 7: mundos por perfil

TEST(profile_worlds_and_backups) {
    fs::path worlds = selfTestTempDir(L"profile-worlds") / L"Worlds";
    fs::create_directories(worlds);
    std::ofstream(worlds / L"Uno.wld") << "a";
    std::ofstream(worlds / L"Uno.twld") << "b";
    std::ofstream(worlds / L"nota.txt") << "c";
    auto list = listWorldsIn(worlds);
    CHECK(list.size() == 1 && list[0].filename() == L"Uno.wld", std::to_wstring(list.size()));
    CHECK(backupWorld(worlds / L"Uno.wld", 5), L"backupWorld fallo");
    std::error_code ec;
    int found = 0;
    for (auto& e : fs::recursive_directory_iterator(worlds / L"Respaldos" / L"Uno", ec))
        found += e.path().filename() == L"Uno.wld" || e.path().filename() == L"Uno.twld";
    CHECK(found == 2, L"el respaldo deberia quedar en Worlds\\Respaldos\\Uno de esa carpeta");
}

// ---------------------------------------------------------------- Task 9: asociacion de archivos

static std::wstring regDefault(const std::wstring& key) {
    wchar_t buf[2048];
    DWORD size = sizeof(buf);
    if (RegGetValueW(HKEY_CURRENT_USER, key.c_str(), nullptr, RRF_RT_REG_SZ, nullptr, buf, &size) != ERROR_SUCCESS)
        return L"";
    return buf;
}

TEST(assoc_registry) {
    registerTmpackAssociation();
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    CHECK(regDefault(L"Software\\Classes\\.tmpack") == L"TerrariaCustomLauncher.tmpack", regDefault(L"Software\\Classes\\.tmpack"));
    std::wstring cmd = regDefault(L"Software\\Classes\\TerrariaCustomLauncher.tmpack\\shell\\open\\command");
    CHECK(cmd.find(exe) != std::wstring::npos, cmd);
    CHECK(cmd.find(L"\"%1\"") != std::wstring::npos, cmd);
}

TEST(assoc_args) {
    wchar_t a0[] = L"app.exe", a1[] = L"C:\\x\\Mi Pack.tmpack", a2[] = L"--otra", a3[] = L"C:\\x\\no.zip";
    wchar_t* argv1[] = {a0, a1};
    auto f = tmpackFromArgs(2, argv1);
    CHECK(f && *f == fs::path(L"C:\\x\\Mi Pack.tmpack"), L"no detecto el .tmpack");
    wchar_t* argv2[] = {a0, a2, a3};
    CHECK(!tmpackFromArgs(3, argv2).has_value(), L"detecto algo que no es .tmpack");
    wchar_t up[] = L"C:\\x\\PACK.TMPACK";
    wchar_t* argv3[] = {a0, up};
    CHECK(tmpackFromArgs(2, argv3).has_value(), L"la extension deberia ignorar mayusculas");
}

// ---------------------------------------------------------------- Launcher v1 / Task 1: idiomas

TEST(i18n_complete) {
    auto keys = allKeys();
    CHECK(keys.size() >= 10, std::to_wstring(keys.size()));
    for (auto k : keys)
        for (Lang l : {Lang::Es, Lang::En, Lang::Ja}) {
            std::wstring text = trIn(k, l);
            std::wstring wk(k, k + strlen(k));
            CHECK(!text.empty() && text != wk, L"falta traduccion de " + wk);
        }
}

TEST(i18n_format_and_codes) {
    setLanguage(Lang::Es);
    CHECK(tr("app.title") == L"Terraria Custom Launcher", tr("app.title"));
    CHECK(trf("test.format", {L"Ana", L"3"}) == L"Ana tiene 3", trf("test.format", {L"Ana", L"3"}));
    setLanguage(Lang::Ja);
    CHECK(tr("nav.server") == L"サーバー", tr("nav.server"));
    CHECK(tr("no.existe") == L"no.existe", L"una clave inexistente debe devolver la clave");
    CHECK(languageFromCode(L"ja") == Lang::Ja && languageFromCode(L"es") == Lang::Es && languageFromCode(L"en") == Lang::En,
          L"codigos");
    CHECK(languageCode(Lang::Ja) == L"ja", languageCode(Lang::Ja));
    CHECK(languageFromCode(L"") == systemLanguage(), L"vacio = idioma del sistema");
    setLanguage(Lang::Es);
}

// ---------------------------------------------------------------- Launcher v1 / Task 2: ajustes

TEST(settings_config_roundtrip) {
    Config c;
    CHECK(c.theme == L"system" && c.language.empty() && c.checkUpdates, L"valores por defecto");
    c.theme = L"oled";
    c.language = L"ja";
    c.checkUpdates = false;
    Config back = parseConfig(serializeConfig(c));
    CHECK(back.theme == L"oled", back.theme);
    CHECK(back.language == L"ja", back.language);
    CHECK(!back.checkUpdates, L"buscar_actualizaciones=0");
    CHECK(parseConfig("tema=rosa\n").theme == L"system", L"tema desconocido -> system");
    CHECK(parseConfig("idioma=fr\n").language.empty(), L"idioma desconocido -> sistema");
}

// ---------------------------------------------------------------- Launcher v1 / Task 3: consola espejo

TEST(console_classify) {
    struct Case {
        const wchar_t* line;
        LineKind kind;
        const wchar_t* player;
    };
    Case cases[] = {
        {L"Dina Boluarte has joined.", LineKind::Join, L"Dina Boluarte"},
        {L"Dina Boluarte has left.", LineKind::Leave, L"Dina Boluarte"},
        {L"Pepe se ha unido.", LineKind::Join, L"Pepe"},
        {L"Pepe se ha ido.", LineKind::Leave, L"Pepe"},
        {L"<Dina Boluarte> hola a todos", LineKind::Chat, L"Dina Boluarte"},
        {L"Server started", LineKind::Started, nullptr},
        {L"Servidor iniciado", LineKind::Started, nullptr},
        {L"An error occurred while loading CalamityFlamethrowers v3.3", LineKind::Error, nullptr},
        {L"System.NullReferenceException: Object reference not set", LineKind::Error, nullptr},
        {L"Warning: config could not be loaded", LineKind::Warning, nullptr},
        {L"Listening on port 7777", LineKind::Normal, nullptr},
        {L"Settling liquids 45%", LineKind::Normal, nullptr},
        {L": ", LineKind::Normal, nullptr},
        {L"", LineKind::Normal, nullptr},
    };
    for (auto& c : cases) {
        LineKind k = classifyLine(c.line);
        CHECK(k == c.kind, std::wstring(L"tipo de: ") + c.line + L" -> " + std::to_wstring((int)k));
        auto p = playerFromLine(c.line, k);
        if (c.player) CHECK(p && *p == c.player, std::wstring(L"jugador de: ") + c.line);
        else CHECK(!p, std::wstring(L"no deberia haber jugador en: ") + c.line);
    }
}

TEST(server_console_mirror_live) {
    std::wstring err;
    auto r = importPack(makeTestPack(L"ZZPrueba Espejo", L"2026.10.3.1"), ExistingAction::Replace, nullptr, &err);
    CHECK(r.has_value(), L"importPack: " + err);
    if (!r) return;
    Config cfg = loadConfig();
    cfg.connection = L"ip";
    cfg.port = 7792;
    cfg.highPriority = false;
    ServerOptions opts;
    opts.saveDir = r->instance.dir;
    opts.createWorld = true;
    opts.worldName = L"Espejo";
    opts.worldSize = 1;
    opts.world = r->instance.dir / L"Worlds" / L"Espejo.wld";
    Server server;
    std::mutex m;
    std::vector<std::wstring> lines;
    server.onConsoleLine = [&](const std::wstring& l) {
        std::lock_guard<std::mutex> lock(m);
        lines.push_back(l);
    };
    auto has = [&](const std::wstring& needle) {
        std::lock_guard<std::mutex> lock(m);
        for (auto& l : lines)
            if (l.find(needle) != std::wstring::npos) return true;
        return false;
    };
    CHECK(server.start(cfg, opts), L"start fallo");
    for (int i = 0; i < 300 && !has(L"Server started") && server.running(); i++) Sleep(1000);
    CHECK(has(L"Server started"), L"el espejo no mostro 'Server started'");
    CHECK(has(L"Listening on port 7792"), L"el espejo no mostro el puerto");
    server.send(L"help");
    for (int i = 0; i < 20 && !has(L"playing"); i++) Sleep(1000);
    CHECK(has(L"playing"), L"el espejo no mostro la respuesta a help");
    server.send(L"exit");
    CHECK(server.waitExit(180000), L"no se cerro");
    for (int i = 0; i < 90 && server.running(); i++) Sleep(1000);
    if (server.running()) server.kill();
    server.cleanup();
    deleteInstance(r->instance);
}

// ---------------------------------------------------------------- Launcher v1 / Task 4: actualizaciones

TEST(update_parse_and_compare) {
    std::wstring json = LR"({"tag_name":"v1.2.0","name":"1.2.0","body":"- Consola nueva\n- Temas",
        "assets":[{"name":"TerrariaCustomLauncher-v1.2.0-win-x64.zip","browser_download_url":"https://example.com/a.zip"},
                  {"name":"TerrariaCustomLauncher-v1.2.0-win-x64.zip.sha256","browser_download_url":"https://example.com/a.zip.sha256"}]})";
    auto r = parseLatestRelease(json);
    CHECK(r.has_value(), L"no se leyo el release");
    if (r) {
        CHECK(r->version == L"1.2.0", r->version);
        CHECK(r->zipUrl == L"https://example.com/a.zip", r->zipUrl);
        CHECK(r->shaUrl == L"https://example.com/a.zip.sha256", r->shaUrl);
        CHECK(r->notes.find(L"Consola nueva") != std::wstring::npos, r->notes);
    }
    CHECK(!parseLatestRelease(LR"({"tag_name":"v1.2.0","assets":[]})").has_value(), L"sin assets no sirve");
    CHECK(!parseLatestRelease(L"basura").has_value(), L"basura");
    CHECK(isNewer(L"1.2.0", L"1.1.9"), L"1.2.0 > 1.1.9");
    CHECK(isNewer(L"1.0.10", L"1.0.9"), L"1.0.10 > 1.0.9");
    CHECK(!isNewer(L"1.0.0", L"1.0.0"), L"igual");
    CHECK(!isNewer(L"0.9.9", L"1.0.0"), L"menor");
    CHECK(isNewer(L"v1.1", L"1.0.5"), L"con v");
}

TEST(update_tag_url_fallback) {
    auto r = releaseFromTagUrl(L"https://github.com/Nightmare33n/Terraria-Custom-Launcher/releases/tag/v1.2.3");
    CHECK(r.has_value(), L"no se leyo la URL de la etiqueta");
    if (r) {
        CHECK(r->version == L"1.2.3", r->version);
        CHECK(r->zipUrl == L"https://github.com/Nightmare33n/Terraria-Custom-Launcher/releases/download/v1.2.3/TerrariaCustomLauncher-v1.2.3-win-x64.zip", r->zipUrl);
        CHECK(r->shaUrl == r->zipUrl + L".sha256", r->shaUrl);
    }
    CHECK(!releaseFromTagUrl(L"https://github.com/Nightmare33n/Terraria-Custom-Launcher/releases").has_value(), L"sin etiqueta");
    CHECK(!releaseFromTagUrl(L"https://github.com/otro/repo/releases/tag/v9.9.9").has_value(), L"otro repo");
    CHECK(!releaseFromTagUrl(L"https://github.com/Nightmare33n/Terraria-Custom-Launcher/releases/tag/v1.0/../x").has_value(), L"version rara");
}

// Consulta real a GitHub (solo lectura): la release publicada debe leerse.
TEST(update_live_fetch) {
    std::wstring err;
    auto r = fetchLatestRelease(&err);
    CHECK(r.has_value(), L"no se pudo leer la release: " + err);
    if (r) CHECK(!r->zipUrl.empty() && !r->shaUrl.empty(), L"faltan assets");
    // Igual que la app: desde un hilo en segundo plano.
    std::wstring err2;
    bool ok2 = false;
    std::thread([&] { ok2 = fetchLatestRelease(&err2).has_value(); }).join();
    CHECK(ok2, L"desde hilo: " + err2);
    // Plan B (sin la API): debe dar la misma version y URLs que existen.
    std::wstring err3;
    auto w = fetchLatestReleaseFromWeb(&err3);
    CHECK(w.has_value(), L"plan B: " + err3);
    if (w && r) CHECK(w->version == r->version && w->zipUrl == r->zipUrl && w->shaUrl == r->shaUrl, L"plan B distinto: " + w->zipUrl);
}

static fs::path makeFakeRelease(const fs::path& base, bool goodHash, ReleaseInfo& rel) {
    fs::create_directories(base / L"build");
    std::ofstream(base / L"build" / L"a.txt", std::ios::binary) << "version 2";
    std::ofstream(base / L"build" / L"nuevo.txt", std::ios::binary) << "nuevo";
    fs::path zip = base / L"rel.zip";
    zipDirectory(base / L"build", zip);
    std::string sha = goodHash ? winrt::to_string(sha256File(zip)) : std::string(64, '0');
    std::ofstream(base / L"rel.zip.sha256", std::ios::binary) << sha << "  rel.zip\n";
    rel.version = L"9.9.9";
    rel.zipUrl = L"file:///" + zip.generic_wstring();
    rel.shaUrl = L"file:///" + (base / L"rel.zip.sha256").generic_wstring();
    return zip;
}

TEST(update_stage_and_bad_hash) {
    fs::path base = selfTestTempDir(L"update-stage");
    ReleaseInfo rel;
    makeFakeRelease(base / L"ok", true, rel);
    fs::path staging;
    std::wstring err;
    CHECK(downloadAndStage(rel, staging, nullptr, &err), L"downloadAndStage: " + err);
    CHECK(slurp(staging / L"a.txt") == "version 2", L"staging sin el archivo nuevo");

    ReleaseInfo bad;
    makeFakeRelease(base / L"bad", false, bad);
    fs::path staging2;
    CHECK(!downloadAndStage(bad, staging2, nullptr, &err), L"acepto un hash incorrecto");
    CHECK(staging2.empty() || !fs::exists(staging2 / L"a.txt"), L"dejo archivos con hash incorrecto");
}

TEST(update_apply_script_temp) {
    // Todo en carpetas temporales: "app" falsa con su exe, staging con la version nueva.
    fs::path base = selfTestTempDir(L"update-apply");
    fs::path app = base / L"App";
    fs::create_directories(app);
    std::ofstream(app / L"TerrariaCustomLauncher.exe", std::ios::binary) << "exe viejo";
    std::ofstream(app / L"a.txt", std::ios::binary) << "version 1";
    std::ofstream(app / L"servidor-personal.txt", std::ios::binary) << "no tocar";
    fs::path staging = base / L"staging";
    fs::create_directories(staging);
    std::ofstream(staging / L"a.txt", std::ios::binary) << "version 2";
    std::ofstream(staging / L"TerrariaCustomLauncher.exe", std::ios::binary) << "exe nuevo";
    CHECK(looksLikeAppDir(app), L"la carpeta falsa tiene el exe");
    CHECK(!looksLikeAppDir(base), L"una carpeta sin el exe no es la app");
    CHECK(!looksLikeAppDir(mainModsDir()), L"la carpeta Mods no es la app");
    // pid de un proceso que ya termino
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    wchar_t cmd[] = L"cmd.exe /c exit";
    CreateProcessW(nullptr, cmd, nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);
    WaitForSingleObject(pi.hProcess, 10000);
    fs::path script = writeApplyScript(staging, app, pi.dwProcessId, L"");
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    CHECK(fs::exists(script), L"no se escribio el script");
    CHECK(launchApplyScript(script), L"no se lanzo el script");
    for (int i = 0; i < 60 && slurp(app / L"a.txt") != "version 2"; i++) Sleep(500);
    CHECK(slurp(app / L"a.txt") == "version 2", L"no se aplico la actualizacion");
    CHECK(slurp(app / L"TerrariaCustomLauncher.exe") == "exe nuevo", L"no se reemplazo el exe");
    CHECK(slurp(app / L"servidor-personal.txt") == "no tocar", L"borro o cambio un archivo que no venia en la actualizacion");
}

TEST(update_apply_kills_leftover_app) {
    // Una copia vieja de la app colgada (sin ventana) bloquea su exe: el actualizador debe cerrarla y copiar igual.
    fs::path base = selfTestTempDir(L"update-leftover");
    fs::path app = base / L"App";
    fs::create_directories(app);
    wchar_t sys[MAX_PATH];
    GetSystemDirectoryW(sys, MAX_PATH);
    fs::copy_file(fs::path(sys) / L"ping.exe", app / L"TerrariaCustomLauncher.exe", fs::copy_options::overwrite_existing);
    fs::path staging = base / L"update-1" / L"staging";
    fs::create_directories(staging);
    std::ofstream(staging / L"TerrariaCustomLauncher.exe", std::ios::binary) << "exe nuevo";
    std::wstring zc = L"\"" + (app / L"TerrariaCustomLauncher.exe").wstring() + L"\" -n 300 127.0.0.1";
    std::vector<wchar_t> zb(zc.begin(), zc.end());
    zb.push_back(0);
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION zombie{};
    CHECK(CreateProcessW(nullptr, zb.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &zombie),
          L"no se pudo lanzar la copia colgada");
    PROCESS_INFORMATION dead{};
    wchar_t cmd[] = L"cmd.exe /c exit";
    CreateProcessW(nullptr, cmd, nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &dead);
    WaitForSingleObject(dead.hProcess, 10000);
    fs::path script = writeApplyScript(staging, app, dead.dwProcessId, L"");
    CloseHandle(dead.hThread);
    CloseHandle(dead.hProcess);
    CHECK(launchApplyScript(script), L"no se lanzo el script");
    for (int i = 0; i < 90 && slurp(app / L"TerrariaCustomLauncher.exe") != "exe nuevo"; i++) Sleep(500);
    bool zombieGone = WaitForSingleObject(zombie.hProcess, 5000) == WAIT_OBJECT_0;
    if (!zombieGone) TerminateProcess(zombie.hProcess, 0);
    CloseHandle(zombie.hThread);
    CloseHandle(zombie.hProcess);
    CHECK(zombieGone, L"no cerro la copia colgada de la app");
    CHECK(slurp(app / L"TerrariaCustomLauncher.exe") == "exe nuevo", L"no reemplazo el exe bloqueado");
    fs::path log = script;
    log.replace_extension(L".log");
    for (int i = 0; i < 20 && slurp(log).find("copiado: True") == std::string::npos; i++) Sleep(250);
    CHECK(slurp(log).find("copiado: True") != std::string::npos, L"el actualizador no dejo registro: " + log.wstring());
    CHECK(!fs::exists(staging), L"no limpio la carpeta descargada");
}

TEST(exit_watchdog_ends_hung_process) {
    // Si la app se cuelga al cerrarse, el vigilante la termina sola: no queda "zombi" bloqueando archivos.
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    std::wstring c = L"\"" + std::wstring(exe) + L"\" --vigilante-salida 1500 -";
    std::vector<wchar_t> b(c.begin(), c.end());
    b.push_back(0);
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    CHECK(CreateProcessW(nullptr, b.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi),
          L"no se pudo lanzar");
    bool ended = WaitForSingleObject(pi.hProcess, 8000) == WAIT_OBJECT_0;
    if (!ended) TerminateProcess(pi.hProcess, 9);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    CHECK(ended, L"el proceso colgado no termino solo");
}

// ---------------------------------------------------------------- Launcher v1 / Task 6: XNB

TEST(xnb_textures) {
    fs::path img = terrariaImagesDir();
    CHECK(fs::exists(img / L"UI" / L"IconCorruption.xnb"), L"no encontre Terraria\\Content\\Images: " + img.wstring());
    auto icon = loadXnbTexture(img / L"UI" / L"IconCorruption.xnb");
    CHECK(icon.has_value(), L"no se pudo leer IconCorruption.xnb");
    if (icon) {
        CHECK(icon->width >= 16 && icon->width <= 256 && icon->height >= 16 && icon->height <= 256,
              std::to_wstring(icon->width) + L"x" + std::to_wstring(icon->height));
        CHECK(icon->rgba.size() == (size_t)icon->width * icon->height * 4, L"tamano de pixeles");
        size_t opaque = 0;
        for (size_t i = 3; i < icon->rgba.size(); i += 4) opaque += icon->rgba[i] > 200;
        CHECK(opaque > icon->rgba.size() / 4 / 4, L"casi todo transparente: decodificacion mala");
        fs::path png = selfTestTempDir(L"xnb") / L"IconCorruption.png";
        CHECK(savePng(*icon, png) && fs::file_size(png) > 100, L"no se guardo el PNG");
    }
    auto head = loadXnbTexture(img / L"Player_0_0.xnb");  // hoja de sprites del jugador: 40 px de ancho
    CHECK(head && head->width == 40 && (head->height + 2) % 56 == 0,  // cuadros de 54 px + 2 de separacion
          head ? std::to_wstring(head->width) + L"x" + std::to_wstring(head->height) : L"no se leyo Player_0_0");
    CHECK(!loadXnbTexture(selfTestTempDir(L"xnb-bad") / L"no.xnb").has_value(), L"archivo inexistente");
}

// ---------------------------------------------------------------- Launcher v1 / Task 7: .wld y .plr (solo lectura)

TEST(gamefiles_worlds) {
    auto worlds = listWorlds();
    CHECK(!worlds.empty(), L"no hay mundos");
    for (auto& w : worlds) {
        auto info = readWorldInfo(w);
        CHECK(info.has_value(), L"no se leyo " + w.filename().wstring());
        if (!info) continue;
        CHECK(!info->name.empty(), L"nombre vacio en " + w.filename().wstring());
        CHECK(info->width == 4200 || info->width == 6400 || info->width == 8400, w.filename().wstring() + L" ancho " + std::to_wstring(info->width));
        CHECK(info->height == 1200 || info->height == 1800 || info->height == 2400, w.filename().wstring() + L" alto " + std::to_wstring(info->height));
        CHECK(info->gameMode >= 0 && info->gameMode <= 3, w.filename().wstring() + L" modo " + std::to_wstring(info->gameMode));
    }
    CHECK(!readWorldInfo(mainModsDir() / L"enabled.json").has_value(), L"acepto un archivo que no es mundo");
}

TEST(gamefiles_players) {
    std::error_code ec;
    int n = 0;
    for (auto& e : fs::directory_iterator(worldsDir().parent_path() / L"Players", ec)) {
        if (e.path().extension() != L".plr") continue;
        n++;
        auto p = readPlayerInfo(e.path());
        CHECK(p.has_value(), L"no se leyo " + e.path().filename().wstring());
        if (!p) continue;
        CHECK(!p->name.empty(), L"nombre vacio");
        CHECK(p->difficulty >= 0 && p->difficulty <= 3, p->name + L" dificultad " + std::to_wstring(p->difficulty));
        CHECK(p->playTimeTicks >= 0, p->name + L" tiempo negativo");
        CHECK(p->lifeMax >= 100 && p->lifeMax <= 2000, p->name + L" vida " + std::to_wstring(p->lifeMax));
        CHECK(p->manaMax >= 20 && p->manaMax <= 1000, p->name + L" mana " + std::to_wstring(p->manaMax));
        CHECK(p->skinVariant >= 0 && p->skinVariant <= 11, p->name + L" piel " + std::to_wstring(p->skinVariant));
        CHECK(p->hair >= 0 && p->hair < 200, p->name + L" pelo " + std::to_wstring(p->hair));
    }
    CHECK(n > 0, L"no hay personajes");
    CHECK(!readPlayerInfo(mainModsDir() / L"enabled.json").has_value(), L"acepto un archivo que no es personaje");
}

// ---------------------------------------------------------------- Launcher v1 / Task 8: imagenes

TEST(art_world_icons) {
    WorldInfo w;
    CHECK(worldIconName(w) == L"IconCorruption", worldIconName(w));
    w.crimson = true;
    CHECK(worldIconName(w) == L"IconCrimson", worldIconName(w));
    w.hardMode = true;
    CHECK(worldIconName(w) == L"IconHallowCrimson", worldIconName(w));
    w.forTheWorthy = true;
    CHECK(worldIconName(w) == L"IconHallowCrimsonFTW", worldIconName(w));
    WorldInfo d;
    d.drunk = true;
    CHECK(worldIconName(d) == L"IconCorruptionCrimson", worldIconName(d));
    WorldInfo z;
    z.zenith = true;
    CHECK(worldIconName(z) == L"IconEverything", worldIconName(z));
    WorldInfo nt;
    nt.noTraps = true;
    CHECK(worldIconName(nt) == L"IconCorruptionTraps", worldIconName(nt));
    // Todos los nombres posibles existen en la instalacion de Terraria
    for (auto name : {L"IconCorruption", L"IconHallowCrimsonFTW", L"IconCorruptionCrimson", L"IconEverything", L"IconCrimsonTraps"})
        CHECK(fs::exists(terrariaImagesDir() / L"UI" / (std::wstring(name) + L".xnb")), name);
    auto t = renderWorldIcon(w, 2);
    CHECK(t && t->width >= 32 && t->height >= 32, L"no se dibujo el icono");
    auto png = cachedPng(L"zztest-icon", t);
    CHECK(png && fs::exists(*png), L"no se guardo en cache");
    CHECK(png && png->parent_path() == artCacheDir(), L"cache en otra carpeta");
}

TEST(art_player_portrait) {
    PlayerInfo p;
    p.name = L"Prueba";
    p.hair = 0;
    p.skinVariant = 0;
    p.hairColor = {215, 90, 55};
    p.skinColor = {255, 125, 90};
    p.eyeColor = {105, 90, 75};
    p.shirtColor = {175, 165, 140};
    p.underShirtColor = {160, 180, 215};
    p.pantsColor = {255, 230, 175};
    p.shoeColor = {160, 105, 60};
    auto t = renderPlayerPortrait(p, 3);
    CHECK(t && t->width == 120 && t->height == 162, t ? std::to_wstring(t->width) + L"x" + std::to_wstring(t->height) : L"no se dibujo");
    if (!t) return;
    size_t opaque = 0;
    for (size_t i = 3; i < t->rgba.size(); i += 4) opaque += t->rgba[i] > 0;
    CHECK(opaque > 1000, L"retrato casi vacio");
    auto png = cachedPng(L"zztest-portrait", t);
    CHECK(png && fs::exists(*png), L"no se guardo");
    p.skinVariant = 99;  // variante inexistente: no debe romper
    CHECK(!renderPlayerPortrait(p, 3) || true, L"");
}

// ---------------------------------------------------------------- Revision final

TEST(fix_chat_not_join) {
    std::wstring line = L"<Eve> Bob has joined.";
    LineKind k = classifyLine(line);
    CHECK(k == LineKind::Chat, L"un chat que imita una entrada debe ser Chat");
    auto p = playerFromLine(line, k);
    CHECK(p && *p == L"Eve", L"el jugador es quien escribio");
    CHECK(classifyLine(L"<Eve> Bob has left.") == LineKind::Chat, L"salida falsa por chat");
}

TEST(fix_update_config_keeps_other_keys) {
    Config before = loadConfig();
    Config c = before;
    c.checkUpdates = false;
    c.theme = L"oled";
    saveConfig(c);
    updateConfig([](Config& x) { x.port = 7799; });
    Config after = loadConfig();
    CHECK(after.port == 7799, L"no guardo el cambio");
    CHECK(!after.checkUpdates && after.theme == L"oled", L"piso ajustes que no le tocaban");
    saveConfig(before);  // dejar la configuracion de pruebas como estaba
}

TEST(fix_xnb_malformed_frames) {
    // Cabecera XNB comprimida con un cuadro de 0xFFFF bytes (XNA nunca usa > 0x8000) y basura.
    fs::path f = selfTestTempDir(L"xnb-malformed") / L"malo.xnb";
    std::vector<uint8_t> d = {'X', 'N', 'B', 'w', 5, 0x80, 0, 0, 0, 0, 0xFF, 0xFF, 0x00, 0x00};
    for (int b = 0; b < 3; b++) {
        d.insert(d.end(), {0xFF, 0x9C, 0x40, 0x00, 0x20});  // cuadro 40000, bloque 32
        for (int i = 0; i < 32; i++) d.push_back((uint8_t)(i * 37 + b));
    }
    uint32_t total = (uint32_t)d.size();
    memcpy(&d[6], &total, 4);
    std::ofstream(f, std::ios::binary).write((const char*)d.data(), d.size());
    CHECK(!loadXnbTexture(f).has_value(), L"acepto un XNB malformado");
}

TEST(firewall_check_readonly) {
    fs::path dotnet = fs::path(loadConfig().tmlPath) / L"dotnet" / L"dotnet.exe";
    CHECK(firewallAllowsInbound(dotnet), L"el servidor de tModLoader deberia estar permitido (regla creada por el usuario)");
    CHECK(!firewallAllowsInbound(L"C:\\no\\existe\\programa.exe"), L"un programa sin reglas no esta permitido");
}

// ---------------------------------------------------------------- DNS dinamico (DuckDNS)

TEST(ddns_secret_roundtrip) {
    std::wstring token = L"a1b2c3d4-1111-2222-3333-444455556666";
    std::wstring stored = protectSecret(token);
    CHECK(!stored.empty(), L"no se cifro");
    CHECK(stored.find(token) == std::wstring::npos && stored.find(L"a1b2c3d4") == std::wstring::npos, L"el token se ve en claro");
    CHECK(unprotectSecret(stored) == token, L"no se descifro igual");
    CHECK(unprotectSecret(L"basura!!") .empty(), L"basura deberia dar vacio");
}

TEST(ddns_parse_and_domain) {
    auto a = parseDuckResponse("OK\n203.0.113.7\n\nUPDATED");
    CHECK(a.ok && a.ip == L"203.0.113.7" && a.changed, L"UPDATED");
    auto b = parseDuckResponse("OK\n203.0.113.7\n\nNOCHANGE");
    CHECK(b.ok && !b.changed, L"NOCHANGE");
    CHECK(!parseDuckResponse("KO").ok, L"KO");
    CHECK(!parseDuckResponse("<html>error</html>").ok, L"basura");
    CHECK(normalizeDuckDomain(L"Nightmare.duckdns.org") == std::optional<std::wstring>(L"nightmare"), L"normalizar");
    CHECK(normalizeDuckDomain(L"mi-servidor") == std::optional<std::wstring>(L"mi-servidor"), L"con guion");
    CHECK(!normalizeDuckDomain(L"mal nombre").has_value() && !normalizeDuckDomain(L"").has_value() && !normalizeDuckDomain(L"a&b=c").has_value(), L"invalidos");
    CHECK(duckUpdatePath(L"nightmare", L"tok") == L"/update?domains=nightmare&token=tok&verbose=true", duckUpdatePath(L"nightmare", L"tok"));
}

TEST(ddns_config_roundtrip) {
    Config c;
    c.ddnsEnabled = true;
    c.ddnsDomain = L"nightmare";
    c.ddnsTokenStored = protectSecret(L"tok-123");
    Config b = parseConfig(serializeConfig(c));
    CHECK(b.ddnsEnabled && b.ddnsDomain == L"nightmare", L"dominio");
    CHECK(unprotectSecret(b.ddnsTokenStored) == L"tok-123", L"token");
    CHECK(serializeConfig(c).find("tok-123") == std::string::npos, L"token en claro en servidor.ini");
}

TEST(ddns_live_bad_token) {
    // Token inventado: DuckDNS debe responder KO (no se manda nada del usuario).
    auto r = updateDuckDns(L"zz-prueba-inexistente", L"00000000-0000-0000-0000-000000000000");
    CHECK(!r.ok, L"un token falso no deberia funcionar");
    CHECK(!r.error.empty(), L"deberia explicar el error");
}

// ---------------------------------------------------------------- Deteccion de tModLoader/Terraria

TEST(steam_parse_libraryfolders) {
    std::string vdf = R"("libraryfolders"
{
	"0"
	{
		"path"		"C:\\Program Files (x86)\\Steam"
		"label"		""
		"apps"
		{
			"228980"		"370147130"
			"105600"		"512345"
		}
	}
	"1"
	{
		"path"		"D:\\SteamLibrary"
		"apps"
		{
			"1281930"		"1234"
		}
	}
})";
    auto libs = parseLibraryFolders(vdf);
    CHECK(libs.size() == 2, std::to_wstring(libs.size()));
    if (libs.size() == 2) {
        CHECK(libs[0].path == fs::path(L"C:\\Program Files (x86)\\Steam"), libs[0].path.wstring());
        CHECK(libs[1].path == fs::path(L"D:\\SteamLibrary"), libs[1].path.wstring());
        CHECK(libs[0].apps.size() == 2 && libs[0].apps[1] == L"105600", L"apps 0");
        CHECK(libs[1].apps.size() == 1 && libs[1].apps[0] == L"1281930", L"apps 1");
    }
    CHECK(parseLibraryFolders("basura {{ \"").empty(), L"basura");
}

TEST(steam_parse_acf) {
    std::string acf = "\"AppState\"\n{\n\t\"appid\"\t\t\"1281930\"\n\t\"name\"\t\t\"tModLoader\"\n\t\"installdir\"\t\t\"tModLoader\"\n}\n";
    auto d = parseAcfInstallDir(acf);
    CHECK(d && *d == L"tModLoader", d ? *d : L"(nada)");
    CHECK(!parseAcfInstallDir("\"AppState\"{}").has_value(), L"sin installdir");
}

TEST(steam_find_in_fake_libraries) {
    fs::path base = selfTestTempDir(L"steam-locate");
    // lib1: Steam dice que el juego esta, pero no hay manifest ni carpeta. lib2: instalado con otro nombre de carpeta.
    fs::create_directories(base / L"lib1" / L"steamapps" / L"common");
    fs::create_directories(base / L"lib2" / L"steamapps" / L"common" / L"tML Raro");
    std::ofstream(base / L"lib2" / L"steamapps" / L"appmanifest_1281930.acf") << "\"AppState\"\n{\n\t\"installdir\"\t\t\"tML Raro\"\n}\n";
    std::ofstream(base / L"lib2" / L"steamapps" / L"common" / L"tML Raro" / L"tModLoader.dll") << "x";
    std::vector<SteamLibrary> libs = {{base / L"lib1", {L"1281930"}}, {base / L"lib2", {}}};
    auto r = findAppInLibraries(libs, L"1281930", L"tModLoader", L"tModLoader.dll");
    CHECK(r && *r == base / L"lib2" / L"steamapps" / L"common" / L"tML Raro", r ? r->wstring() : L"(nada)");
    // Sin manifest: prueba la carpeta por defecto.
    fs::create_directories(base / L"lib3" / L"steamapps" / L"common" / L"tModLoader");
    std::ofstream(base / L"lib3" / L"steamapps" / L"common" / L"tModLoader" / L"tModLoader.dll") << "x";
    auto r3 = findAppInLibraries({{base / L"lib3", {}}}, L"1281930", L"tModLoader", L"tModLoader.dll");
    CHECK(r3 && *r3 == base / L"lib3" / L"steamapps" / L"common" / L"tModLoader", r3 ? r3->wstring() : L"(nada)");
    // Carpeta sin el archivo marcador: no cuenta.
    fs::create_directories(base / L"lib4" / L"steamapps" / L"common" / L"tModLoader");
    CHECK(!findAppInLibraries({{base / L"lib4", {L"1281930"}}}, L"1281930", L"tModLoader", L"tModLoader.dll").has_value(),
          L"sin marcador");
}

// Solo lectura: en esta PC tModLoader y Terraria estan en la biblioteca de Steam por defecto.
TEST(steam_find_real_install) {
    auto t = findTModLoaderInstall();
    CHECK(t && fs::exists(*t / L"tModLoader.dll"), t ? t->wstring() : L"no encontro tModLoader");
    auto g = findTerrariaInstall();
    CHECK(g && fs::exists(*g / L"Terraria.exe"), g ? g->wstring() : L"no encontro Terraria");
}

TEST(steam_fix_bad_tml_path) {
    Config c;
    c.tmlPath = L"C:\\NoExiste\\tModLoader";
    CHECK(resolveTmlPath(c), L"deberia corregir la ruta");
    CHECK(fs::exists(fs::path(c.tmlPath) / L"tModLoader.dll"), c.tmlPath);
    std::wstring good = c.tmlPath;
    CHECK(!resolveTmlPath(c) && c.tmlPath == good, L"una ruta buena no se toca");
}

// Solo en una carpeta temporal: nunca el enabled.json real.
TEST(fix_enabled_restore_once) {
    fs::path f = selfTestTempDir(L"enabled-restore") / L"enabled.json";
    std::string before = "[\"A\",\"B\"]";
    writeFile(f, before);
    std::string snap = before;
    CHECK(!restoreEnabledIfChanged(f, snap), L"sin cambios no repone");
    CHECK(snap.empty(), L"la foto se descarta tras revisar");
    // tModLoader desactiva B al arrancar: se repone.
    snap = before;
    writeFile(f, "[\"A\"]");
    CHECK(restoreEnabledIfChanged(f, snap), L"deberia reponer");
    CHECK(readFile(f) == before, L"no repuso");
    // Despues el usuario activa C en su juego: ya no se toca.
    writeFile(f, "[\"A\",\"B\",\"C\"]");
    CHECK(!restoreEnabledIfChanged(f, snap), L"no debe tocar cambios del usuario");
    CHECK(readFile(f) == "[\"A\",\"B\",\"C\"]", L"borro el cambio del usuario");
}

// ---- feat/quick
#include "Sharing.h"

static NetAdapter quickAdapter(const std::wstring& name, unsigned long type, const std::wstring& ip, bool gw = true,
                               bool up = true, bool loop = false) {
    NetAdapter a;
    a.name = name;
    a.type = type;
    a.ipv4 = ip;
    a.hasGateway = gw;
    a.up = up;
    a.isLoopback = loop;
    return a;
}

TEST(quick_share_best_ipv4) {
    CHECK(!bestLocalIpv4({}).has_value(), L"sin adaptadores");
    CHECK(!bestLocalIpv4({quickAdapter(L"Loopback Pseudo-Interface 1", 24, L"127.0.0.1", true, true, true)}).has_value(),
          L"loopback no cuenta");
    CHECK(!bestLocalIpv4({quickAdapter(L"Ethernet", 6, L"192.168.1.10", true, false)}).has_value(), L"apagado no cuenta");
    CHECK(!bestLocalIpv4({quickAdapter(L"Ethernet", 6, L"192.168.1.10", false)}).has_value(), L"sin puerta de enlace no cuenta");
    CHECK(!bestLocalIpv4({quickAdapter(L"Ethernet", 6, L"")}).has_value(), L"sin IPv4 no cuenta");
    CHECK(!bestLocalIpv4({quickAdapter(L"Ethernet", 6, L"169.254.3.4")}).has_value(), L"APIPA no cuenta");

    auto one = bestLocalIpv4({quickAdapter(L"Ethernet", 6, L"192.168.1.10")});
    CHECK(one && *one == L"192.168.1.10", one ? *one : L"nada");

    // Varios: el fisico gana aunque el virtual venga primero.
    auto hv = bestLocalIpv4({quickAdapter(L"vEthernet (Default Switch) Hyper-V Virtual Ethernet Adapter", 6, L"172.20.0.1"),
                             quickAdapter(L"Realtek PCIe GbE Family Controller", 6, L"192.168.1.20")});
    CHECK(hv && *hv == L"192.168.1.20", hv ? *hv : L"nada");
    auto vb = bestLocalIpv4({quickAdapter(L"VirtualBox Host-Only Ethernet Adapter", 6, L"192.168.56.1"),
                             quickAdapter(L"Intel(R) Wi-Fi 6 AX201", 71, L"10.0.0.5")});
    CHECK(vb && *vb == L"10.0.0.5", vb ? *vb : L"nada");
    auto vpn = bestLocalIpv4({quickAdapter(L"TAP-Windows Adapter V9 (VPN)", 53, L"10.8.0.2"),
                              quickAdapter(L"WireGuard Tunnel", 131, L"10.9.0.2"),
                              quickAdapter(L"Wi-Fi", 71, L"192.168.0.7")});
    CHECK(vpn && *vpn == L"192.168.0.7", vpn ? *vpn : L"nada");
    // Ethernet y Wi-Fi reales a la vez: el primero de la lista (orden de Windows).
    auto both = bestLocalIpv4({quickAdapter(L"Wi-Fi", 71, L"192.168.0.7"), quickAdapter(L"Ethernet", 6, L"192.168.0.8")});
    CHECK(both && *both == L"192.168.0.7", both ? *both : L"nada");
    // Si solo hay uno virtual, mejor eso que nada.
    auto onlyV = bestLocalIpv4({quickAdapter(L"Hyper-V Virtual Ethernet Adapter", 6, L"172.20.0.1"),
                                quickAdapter(L"Ethernet", 6, L"192.168.1.30", false)});
    CHECK(onlyV && *onlyV == L"172.20.0.1", onlyV ? *onlyV : L"nada");
}

TEST(quick_share_text) {
    setLanguage(Lang::Es);
    std::wstring t = buildShareText(L"nightmare.duckdns.org", L"1.2.3.4", 7777, L"ip");
    CHECK(t == L"Únete a mi servidor: nightmare.duckdns.org:7777", t);
    t = buildShareText(L"", L"1.2.3.4", 7778, L"ip");
    CHECK(t == L"Únete a mi servidor: 1.2.3.4:7778", t);
    t = buildShareText(L"", L"", 7777, L"ip");
    CHECK(t.empty(), L"sin direccion no hay texto: " + t);
    // Lobby de Steam: ademas, entrar desde el perfil de Steam (sin puerto).
    t = buildShareText(L"nightmare.duckdns.org", L"1.2.3.4", 7777, L"steam-friends");
    CHECK(t == L"Únete a mi servidor: nightmare.duckdns.org:7777\n" + tr("share.steamjoin"), t);
    t = buildShareText(L"", L"", 7777, L"steam-private");
    CHECK(t == tr("share.steamjoin"), t);
    CHECK(tr("share.steamjoin") != L"share.steamjoin", L"falta la clave share.steamjoin");
    setLanguage(Lang::En);
    t = buildShareText(L"", L"5.6.7.8", 7777, L"ip");
    CHECK(t == L"Join my server: 5.6.7.8:7777", t);
    setLanguage(Lang::Es);
}

// Reiniciar: mismo mundo, perfil y opciones, pero nunca volver a crear el mundo.
TEST(quick_restart_options) {
    ServerOptions o;
    o.world = L"C:\\x\\Mundo.wld";
    o.saveDir = fs::path(L"C:\\x\\Instancia");
    o.createWorld = true;
    o.worldName = L"Mundo";
    o.worldSize = 3;
    o.difficulty = 2;
    ServerOptions r = restartOptions(o);
    CHECK(r.world == o.world, r.world.wstring());
    CHECK(r.saveDir && *r.saveDir == *o.saveDir, L"perfil");
    CHECK(!r.createWorld, L"no debe volver a crear el mundo");
    ServerOptions plain;
    plain.world = L"C:\\y\\Otro.wld";
    CHECK(restartOptions(plain).world == plain.world && !restartOptions(plain).saveDir, L"sin perfil");
}

// ---- feat/instancias
// Todo en carpetas temporales: las uniones solo apuntan a otras carpetas temporales de la prueba.

static Instance instFake(const fs::path& root, const std::wstring& name) {
    Instance inst;
    inst.name = name;
    inst.dir = root / name;
    for (auto sub : {L"Mods", L"ModConfigs", L"Worlds", L"Players"}) fs::create_directories(inst.dir / sub);
    writeFile(inst.dir / L"Mods" / L"A.tmod", "tmod-a");
    writeFile(inst.dir / L"Mods" / L"enabled.json", "[\"A\"]");
    writeFile(inst.dir / L"ModConfigs" / L"A_Cfg.json", "{}");
    writeFile(inst.dir / L"Worlds" / L"Mundo.wld", "wld");
    writeFile(inst.dir / L"Worlds" / L"Mundo.twld", "twld");
    writeFile(inst.dir / L"Players" / L"Heroe.plr", "plr");
    return inst;
}

TEST(inst_junction_roundtrip) {
    fs::path base = selfTestTempDir(L"inst-junction");
    fs::create_directories(base / L"target");
    writeFile(base / L"target" / L"dato.txt", "hola");
    fs::path link = base / L"link";
    CHECK(createJunction(link, base / L"target"), L"createJunction fallo");
    auto t = junctionTarget(link);
    CHECK(t && fs::equivalent(*t, base / L"target"), t ? t->wstring() : L"(sin destino)");
    CHECK(isReparsePoint(link), L"la union deberia ser punto de reanalisis");
    CHECK(readFile(link / L"dato.txt") == "hola", L"no se ve el archivo a traves de la union");
    CHECK(!junctionTarget(base / L"target").has_value(), L"una carpeta normal no es union");
    CHECK(!isReparsePoint(base / L"target"), L"carpeta normal");
    CHECK(!removeJunction(base / L"target"), L"removeJunction no debe tocar carpetas normales");
    CHECK(fs::exists(base / L"target" / L"dato.txt"), L"removeJunction borro una carpeta normal");
    CHECK(removeJunction(link), L"removeJunction fallo");
    CHECK(!fs::exists(link), L"la union sigue");
    CHECK(readFile(base / L"target" / L"dato.txt") == "hola", L"quitar la union borro el destino");
    // No se crea sobre una carpeta con contenido ni hacia un destino inexistente.
    fs::create_directories(base / L"lleno");
    writeFile(base / L"lleno" / L"x.txt", "x");
    CHECK(!createJunction(base / L"lleno", base / L"target"), L"no debe pisar una carpeta con archivos");
    CHECK(fs::exists(base / L"lleno" / L"x.txt"), L"piso la carpeta");
    CHECK(!createJunction(base / L"link2", base / L"no-existe"), L"destino inexistente");
    CHECK(!fs::exists(base / L"link2"), L"dejo restos");
    // Carpeta vacia: se convierte en union.
    fs::create_directories(base / L"vacia");
    CHECK(createJunction(base / L"vacia", base / L"target") && junctionTarget(base / L"vacia"), L"carpeta vacia");
    removeTreeNoFollow(base);
}

TEST(inst_remove_tree_never_follows_junctions) {
    fs::path base = selfTestTempDir(L"inst-removetree");
    fs::create_directories(base / L"afuera");
    writeFile(base / L"afuera" / L"mundo.wld", "precioso");
    fs::create_directories(base / L"arbol" / L"sub" / L"subsub");
    writeFile(base / L"arbol" / L"a.txt", "a");
    writeFile(base / L"arbol" / L"sub" / L"subsub" / L"b.txt", "b");
    SetFileAttributesW((base / L"arbol" / L"a.txt").c_str(), FILE_ATTRIBUTE_READONLY);
    CHECK(createJunction(base / L"arbol" / L"sub" / L"Worlds", base / L"afuera"), L"createJunction");
    CHECK(treeSizeNoFollow(base / L"arbol") == 2, L"el tamano no debe contar lo de la union: " +
                                                       std::to_wstring(treeSizeNoFollow(base / L"arbol")));
    int files = 0;
    forEachFileNoFollow(base / L"arbol", [&](const fs::path&) { files++; return true; });
    CHECK(files == 2, L"forEachFileNoFollow entro en la union: " + std::to_wstring(files));
    CHECK(removeTreeNoFollow(base / L"arbol"), L"removeTreeNoFollow fallo");
    CHECK(!fs::exists(base / L"arbol"), L"el arbol sigue");
    CHECK(readFile(base / L"afuera" / L"mundo.wld") == "precioso", L"BORRO EL DESTINO DE LA UNION");
    CHECK(removeTreeNoFollow(base / L"no-existe"), L"algo que no existe ya esta borrado");
    removeTreeNoFollow(base);
}

TEST(inst_srvside_create) {
    fs::path root = selfTestTempDir(L"inst-create") / L"Instancias";
    Instance inst = instFake(root, L"Pack");
    CHECK(!hasServerSide(inst), L"todavia no tiene servidor");
    CHECK(hostSaveDir(inst) == inst.dir, L"sin servidor se hostea con la carpeta del cliente");
    std::wstring err;
    CHECK(createServerSide(inst, true, &err), L"createServerSide: " + err);
    fs::path srv = serverSaveDir(inst);
    CHECK(srv == inst.dir / L"Servidor", srv.wstring());
    CHECK(hasServerSide(inst), L"hasServerSide");
    CHECK(hostSaveDir(inst) == srv, L"con servidor se hostea con Servidor");
    CHECK(readFile(srv / L"Mods" / L"A.tmod") == "tmod-a", L"no copio los mods");
    CHECK(readFile(srv / L"Mods" / L"enabled.json") == "[\"A\"]", L"no copio enabled.json");
    CHECK(fs::exists(srv / L"ModConfigs" / L"A_Cfg.json"), L"no copio ModConfigs");
    CHECK(!fs::exists(srv / L"Players"), L"el servidor no tiene personajes");
    auto t = junctionTarget(srv / L"Worlds");
    CHECK(t && fs::equivalent(*t, inst.dir / L"Worlds"), L"Worlds deberia ser union a los mundos del cliente");
    CHECK(readFile(srv / L"Worlds" / L"Mundo.wld") == "wld", L"el servidor no ve los mundos");
    // Un mundo nuevo del servidor aparece en el cliente (y al reves).
    writeFile(srv / L"Worlds" / L"Nuevo.wld", "nuevo");
    CHECK(fs::exists(inst.dir / L"Worlds" / L"Nuevo.wld"), L"el cliente no ve el mundo creado por el servidor");
    CHECK(listWorldsIn(srv / L"Worlds").size() == listWorldsIn(inst.dir / L"Worlds").size(), L"listas distintas");
    // Los mods del servidor son independientes.
    writeFile(srv / L"Mods" / L"SoloServidor.tmod", "s");
    CHECK(!fs::exists(inst.dir / L"Mods" / L"SoloServidor.tmod"), L"los mods del servidor no son del cliente");
    CHECK(countModsIn(srv / L"Mods") == 2 && countModsIn(inst.dir / L"Mods") == 1, L"countModsIn");
    // Otra vez: ya existe.
    CHECK(!createServerSide(inst, true, &err), L"no debe crearse dos veces");
    // Sin copiar mods: Mods vacio (pero existe).
    Instance inst2 = instFake(root, L"Pack2");
    CHECK(createServerSide(inst2, false, &err), L"sin copiar: " + err);
    CHECK(fs::is_directory(serverSaveDir(inst2) / L"Mods") && countModsIn(serverSaveDir(inst2) / L"Mods") == 0,
          L"Mods del servidor deberia estar vacio");
    // Instancia sin carpeta Worlds todavia: se crea para poder enlazarla.
    Instance inst3 = instFake(root, L"Pack3");
    fs::remove_all(inst3.dir / L"Worlds");
    CHECK(createServerSide(inst3, false, &err) && fs::is_directory(inst3.dir / L"Worlds"), L"sin Worlds: " + err);
    removeTreeNoFollow(root.parent_path());
}

TEST(inst_srvside_delete_keeps_shared_worlds) {
    fs::path root = selfTestTempDir(L"inst-delsrv") / L"Instancias";
    Instance inst = instFake(root, L"Pack");
    std::wstring err;
    CHECK(createServerSide(inst, true, &err), L"createServerSide: " + err);
    CHECK(deleteServerSide(inst, root), L"deleteServerSide fallo");
    CHECK(!fs::exists(serverSaveDir(inst)), L"Servidor sigue");
    CHECK(!hasServerSide(inst), L"hasServerSide tras borrar");
    CHECK(readFile(inst.dir / L"Worlds" / L"Mundo.wld") == "wld", L"BORRO LOS MUNDOS COMPARTIDOS");
    CHECK(fs::exists(inst.dir / L"Worlds" / L"Mundo.twld"), L"BORRO EL .twld");
    CHECK(fs::exists(inst.dir / L"Mods" / L"A.tmod") && fs::exists(inst.dir / L"Players" / L"Heroe.plr"),
          L"toco el cliente");
    // Fuera de root: se niega (todo sigue en la carpeta temporal).
    fs::path other = selfTestTempDir(L"inst-delsrv-otro") / L"Instancias";
    CHECK(createServerSide(inst, false, &err), L"recrear: " + err);
    CHECK(!deleteServerSide(inst, other), L"deberia negarse fuera de su carpeta Instancias");
    CHECK(fs::exists(serverSaveDir(inst) / L"Mods"), L"borro pese a la guarda");
    // Si Servidor\Worlds es una carpeta real con mundos (no la union), no se borra: serian mundos unicos.
    removeJunction(serverSaveDir(inst) / L"Worlds");
    fs::create_directories(serverSaveDir(inst) / L"Worlds");
    writeFile(serverSaveDir(inst) / L"Worlds" / L"Unico.wld", "u");
    CHECK(!deleteServerSide(inst, root), L"no debe borrar mundos reales del servidor");
    CHECK(fs::exists(serverSaveDir(inst) / L"Worlds" / L"Unico.wld"), L"borro un mundo unico");
    removeTreeNoFollow(root.parent_path());
    removeTreeNoFollow(other.parent_path());
}

TEST(inst_delete_instance_never_follows_junctions) {
    fs::path base = selfTestTempDir(L"inst-delinst");
    fs::path root = base / L"Instancias";
    Instance inst = instFake(root, L"Pack");
    std::wstring err;
    CHECK(createServerSide(inst, true, &err), L"createServerSide: " + err);
    // Una union extra dentro de la instancia hacia algo de fuera (no debe tocarse).
    fs::create_directories(base / L"Afuera");
    writeFile(base / L"Afuera" / L"Ajeno.wld", "ajeno");
    CHECK(createJunction(inst.dir / L"Extra", base / L"Afuera"), L"union extra");
    CHECK(deleteInstance(inst, root), L"deleteInstance fallo");
    CHECK(!fs::exists(inst.dir), L"la instancia sigue");
    CHECK(readFile(base / L"Afuera" / L"Ajeno.wld") == "ajeno", L"BORRO ALGO FUERA DE LA INSTANCIA");
    CHECK(fs::exists(root), L"borro la carpeta Instancias");
    // Guarda: fuera de root se niega.
    Instance inst2 = instFake(base / L"OtraParte", L"Pack");
    CHECK(!deleteInstance(inst2, root), L"deberia negarse fuera de root");
    CHECK(fs::exists(inst2.dir / L"Worlds" / L"Mundo.wld"), L"borro pese a la guarda");
    removeTreeNoFollow(base);
}

TEST(inst_ensure_worlds_link_repoints) {
    fs::path base = selfTestTempDir(L"inst-ensure");
    Instance inst = instFake(base / L"Instancias", L"Pack");
    std::wstring err;
    CHECK(createServerSide(inst, false, &err), L"createServerSide: " + err);
    // Simula que la union apunta a un sitio viejo (instancia movida).
    fs::create_directories(base / L"Viejo");
    writeFile(base / L"Viejo" / L"Viejo.wld", "v");
    removeJunction(serverSaveDir(inst) / L"Worlds");
    CHECK(createJunction(serverSaveDir(inst) / L"Worlds", base / L"Viejo"), L"union vieja");
    CHECK(ensureServerWorldsLink(inst), L"ensureServerWorldsLink");
    auto t = junctionTarget(serverSaveDir(inst) / L"Worlds");
    CHECK(t && fs::equivalent(*t, inst.dir / L"Worlds"), L"no reapunto la union");
    CHECK(fs::exists(base / L"Viejo" / L"Viejo.wld"), L"borro el destino viejo");
    // Falta la union: se crea.
    removeJunction(serverSaveDir(inst) / L"Worlds");
    CHECK(ensureServerWorldsLink(inst) && junctionTarget(serverSaveDir(inst) / L"Worlds"), L"no la recreo");
    // Sin lado servidor: no hace nada.
    Instance inst2 = instFake(base / L"Instancias", L"Pack2");
    CHECK(!ensureServerWorldsLink(inst2) && !fs::exists(serverSaveDir(inst2)), L"creo Servidor sin pedirlo");
    removeTreeNoFollow(base);
}

// Guardas puras: nunca se llama a una funcion de borrado con estas rutas.
TEST(inst_guards_pure) {
    fs::path root = instancesDir();
    CHECK(isServerSideFolder(root / L"Algo" / L"Servidor", root), L"Instancias\\Algo\\Servidor si");
    CHECK(!isServerSideFolder(root / L"Servidor", root), L"Instancias\\Servidor no");
    CHECK(!isServerSideFolder(root / L"Algo", root), L"una instancia no es su servidor");
    CHECK(!isServerSideFolder(root / L"Algo" / L"Mods", root), L"Mods no");
    CHECK(!isServerSideFolder(root / L"Algo" / L"Servidor" / L"Worlds", root), L"Servidor\\Worlds no");
    CHECK(!isServerSideFolder(root / L"Algo" / L"Servidor" / L"..", root), L"Servidor\\.. no");
    CHECK(!isServerSideFolder(root / L".." / L"Servidor", root), L"..\\Servidor no");
    CHECK(!isServerSideFolder(worldsDir().parent_path(), root), L"la carpeta normal no");
    CHECK(!isServerSideFolder(L"", root), L"vacia no");
    CHECK(!isServerSideFolder(root / L"Algo" / L"Servidor", L""), L"root vacio no");
    CHECK(isInstanceFolderIn(root / L"Algo", root), L"instancia si");
    CHECK(!isInstanceFolderIn(root, root), L"root no");
    CHECK(!isInstanceFolderIn(root / L"..", root), L".. no");
    CHECK(!isInstanceFolderIn(root / L"Algo" / L"Servidor", root), L"subcarpeta no");
    CHECK(!isInstanceFolderIn(root / L"Algo", L""), L"root vacio no");
    CHECK(isInstanceFolderIn(fs::path(L"C:\\t\\I\\X"), L"C:\\t\\I"), L"root inyectado");
    CHECK(isInstanceFolder(root / L"Algo") && !isInstanceFolder(root / L"Algo" / L"Servidor"), L"guarda original");
}

TEST(inst_save_dir_belongs) {
    fs::path inst = L"C:\\x\\Instancias\\Pack";
    CHECK(saveDirBelongsTo(inst, inst), L"cliente");
    CHECK(saveDirBelongsTo(inst / L"Servidor", inst), L"servidor");
    CHECK(!saveDirBelongsTo(L"C:\\x\\Instancias\\Pack2", inst), L"otra instancia");
    CHECK(!saveDirBelongsTo(L"C:\\x\\Instancias\\Pack2\\Servidor", inst), L"servidor de otra");
    CHECK(!saveDirBelongsTo(inst / L"Mods", inst), L"Mods no");
    CHECK(!saveDirBelongsTo(L"", inst), L"vacio");
}

TEST(inst_players_in) {
    fs::path base = selfTestTempDir(L"inst-players");
    fs::create_directories(base / L"Players");
    writeFile(base / L"Players" / L"B.plr", "b");
    writeFile(base / L"Players" / L"A.plr", "a");
    writeFile(base / L"Players" / L"A.tplr", "a");
    writeFile(base / L"Players" / L"A.plr.bak", "a");
    auto list = playersIn(base);
    CHECK(list.size() == 2 && list[0].filename() == L"A.plr" && list[1].filename() == L"B.plr",
          std::to_wstring(list.size()));
    CHECK(playersIn(base / L"no-existe").empty(), L"carpeta inexistente");
}

// ---- feat/mods

#include "TmodArchive.h"

// Cadena .NET (largo 7 bits + UTF-8).
static std::string netStr(const std::string& s) {
    std::string out;
    uint32_t n = (uint32_t)s.size();
    do {
        uint8_t b = n & 0x7F;
        n >>= 7;
        if (n) b |= 0x80;
        out.push_back((char)b);
    } while (n);
    return out + s;
}

static std::string int32le(uint32_t v) {
    std::string s(4, '\0');
    for (int i = 0; i < 4; i++) s[i] = (char)((v >> (8 * i)) & 0xFF);
    return s;
}

struct FakeTmodFile {
    std::string path, data;
    uint32_t size;  // sin comprimir
};

// .tmod sintetico con el mismo formato que tModLoader 1.4.
static void writeFakeTmod(const fs::path& f, const std::string& name, const std::string& version,
                          const std::string& tml, const std::vector<FakeTmodFile>& files) {
    std::string body = netStr(name) + netStr(version) + int32le((uint32_t)files.size());
    for (auto& e : files) body += netStr(e.path) + int32le(e.size) + int32le((uint32_t)e.data.size());
    for (auto& e : files) body += e.data;
    std::string all = "TMOD" + netStr(tml) + std::string(20 + 256, '\0') + int32le((uint32_t)body.size()) + body;
    std::ofstream(f, std::ios::binary | std::ios::trunc).write(all.data(), (std::streamsize)all.size());
}

static const char kPngSig[] = "\x89PNG\r\n\x1a\n";

static std::string fakeInfo(const std::string& displayName) {
    // author, version, displayName como las escribe BuildProperties; termina con una etiqueta vacia.
    return netStr("author") + netStr("Yo") + netStr("version") + netStr("1.0") + netStr("displayName") +
           netStr(displayName) + netStr("");
}

TEST(mods_inflate_vectors) {
    std::string out;
    // fijo (Huffman estatico)
    const char fixed[] = "\xcb\xc8\xcf\x49\x54\xc8\x80\x13\xb9\xa5\x79\x29\xf9\x00";
    CHECK(inflateRaw((const uint8_t*)fixed, sizeof(fixed) - 1, out, 20) && out == "hola hola hola mundo",
          L"fijo: " + std::wstring(out.begin(), out.end()));
    // sin comprimir (bloque almacenado)
    const char stored[] = "\x01\x14\x00\xeb\xff\x68\x6f\x6c\x61\x20\x68\x6f\x6c\x61\x20\x68\x6f\x6c\x61\x20\x6d\x75\x6e\x64\x6f";
    out.clear();
    CHECK(inflateRaw((const uint8_t*)stored, sizeof(stored) - 1, out) && out == "hola hola hola mundo", L"almacenado");
    // dinamico
    const char dyn[] =
        "\x25\x8b\x89\x09\x00\x30\x0c\x02\x57\xc9\x6a\x77\xa6\xfb\xaf\x50\x4b\x05\x11\x3f\x3c\xe3\x0a\x27\xc8\x04\xd4"
        "\xd9\xca\x94\x6b\xe4\xb5\xcf\x40\x52\xdd\x46\x69\xde\xe9\xc7\xf4\xd2\xce\x0b";
    out.clear();
    std::string expected =
        "abe bdbaaecaba caabbb daab aabdbcbadbaa aabaacc aadcbacbcbcaaaaaaaa abbaacb";
    CHECK(inflateRaw((const uint8_t*)dyn, sizeof(dyn) - 1, out, expected.size()) && out == expected,
          L"dinamico: " + std::wstring(out.begin(), out.end()));
    // tamano esperado distinto o datos cortados: falla sin colgarse
    out.clear();
    CHECK(!inflateRaw((const uint8_t*)fixed, sizeof(fixed) - 1, out, 19), L"tamano distinto deberia fallar");
    out.clear();
    CHECK(!inflateRaw((const uint8_t*)dyn, 10, out), L"datos cortados deberian fallar");
    out.clear();
    const char junk[] = "\xff\xff\xff\xff\xff\xff";
    CHECK(!inflateRaw((const uint8_t*)junk, 6, out), L"basura deberia fallar");
}

TEST(mods_chat_tags_and_info) {
    CHECK(stripChatTags(L"[c/FF0000:Cala][c/00FF00:mity] Mod") == L"Calamity Mod", stripChatTags(L"[c/FF0000:Cala][c/00FF00:mity] Mod"));
    CHECK(stripChatTags(L"[i:29] Vida [i/s5:12]extra") == L" Vida extra", stripChatTags(L"[i:29] Vida [i/s5:12]extra"));
    CHECK(stripChatTags(L"Sin [etiquetas") == L"Sin [etiquetas", L"corchete suelto se conserva");
    CHECK(displayNameFromInfo(fakeInfo("Mi Mod")) == L"Mi Mod", displayNameFromInfo(fakeInfo("Mi Mod")));
    CHECK(displayNameFromInfo(netStr("author") + netStr("x")) == L"", L"sin displayName");
    CHECK(displayNameFromInfo("") == L"", L"vacio");
}

TEST(mods_tmod_synthetic) {
    fs::path dir = selfTestTempDir(L"mods_tmod_synth");
    const char fixed[] = "\xcb\xc8\xcf\x49\x54\xc8\x80\x13\xb9\xa5\x79\x29\xf9\x00";
    std::string png = std::string(kPngSig, 8) + "datos";
    writeFakeTmod(dir / L"Falso.tmod", "Falso", "1.2.3", "2026.6.3.4",
                  {{"Falso.dll", "MZ1234", 6},
                   {"notas.txt", std::string(fixed, 14), 20},
                   {"Info", fakeInfo("[c/FFAA00:Falso] Mod"), (uint32_t)fakeInfo("[c/FFAA00:Falso] Mod").size()},
                   {"icon.png", png, (uint32_t)png.size()}});
    auto entries = readTmodEntries(dir / L"Falso.tmod");
    CHECK(entries && entries->size() == 4, L"tabla de archivos");
    if (entries && entries->size() == 4) CHECK((*entries)[3].path == L"icon.png" && (*entries)[1].compressedSize == 14, L"rutas/largos");
    auto notas = readTmodEntry(dir / L"Falso.tmod", L"notas.txt");
    CHECK(notas && *notas == "hola hola hola mundo", L"entrada comprimida");
    auto dll = readTmodEntry(dir / L"Falso.tmod", L"Falso.dll");
    CHECK(dll && *dll == "MZ1234", L"entrada sin comprimir");
    CHECK(!readTmodEntry(dir / L"Falso.tmod", L"no.txt"), L"entrada inexistente");
    CHECK(tmodDisplayName(dir / L"Falso.tmod") == L"Falso Mod", tmodDisplayName(dir / L"Falso.tmod"));
    auto icon = cachedModIcon(dir / L"Falso.tmod", L"Falso-1.2.3", dir / L"cache");
    CHECK(icon && fs::exists(*icon) && slurp(*icon) == png, L"icono en cache");
    // archivo cortado: no se cuelga ni devuelve basura
    std::string all = slurp(dir / L"Falso.tmod");
    std::ofstream(dir / L"Corto.tmod", std::ios::binary).write(all.data(), (std::streamsize)all.size() - 10);
    CHECK(!readTmodEntry(dir / L"Corto.tmod", L"icon.png"), L"entrada cortada");
    std::ofstream(dir / L"Basura.tmod", std::ios::binary) << "TMOD\x05hola";
    CHECK(!readTmodEntries(dir / L"Basura.tmod"), L"basura");
    // sin icono
    writeFakeTmod(dir / L"SinIcono.tmod", "SinIcono", "1.0", "2026.6.3.4", {{"Info", fakeInfo("X"), (uint32_t)fakeInfo("X").size()}});
    CHECK(!cachedModIcon(dir / L"SinIcono.tmod", L"SinIcono-1.0", dir / L"cache"), L"sin icono");
}

// Solo lectura: mods reales del usuario y del Workshop.
TEST(mods_tmod_real_icons) {
    fs::path local = mainModsDir() / L"ColoredDamageTypes.tmod";
    auto entries = readTmodEntries(local);
    CHECK(entries && entries->size() >= 4, L"tabla de ColoredDamageTypes");
    auto info = readTmodEntry(local, L"Info");  // Info va comprimido
    CHECK(info && info->size() == 2017, info ? std::to_wstring(info->size()) : L"sin Info");
    CHECK(tmodDisplayName(local) == L"Colored Damage Types", tmodDisplayName(local));
    auto icon = readTmodEntry(local, L"icon.png");
    CHECK(icon && icon->size() == 8443 && icon->compare(0, 8, kPngSig, 8) == 0, L"icon.png local");
    fs::path cal = kWorkshop / L"2824688072" / L"2026.6" / L"CalamityMod.tmod";
    auto calIcon = readTmodEntry(cal, L"icon.png");
    CHECK(calIcon && calIcon->compare(0, 8, kPngSig, 8) == 0, L"icon.png de CalamityMod");
    CHECK(!tmodDisplayName(cal).empty(), L"nombre de CalamityMod");
}

#include "Workshop.h"

// Igual que la pagina real: el JSON va dentro de una cadena, con las comillas internas escapadas.
static const char kWorkshopSample[] =
    R"(<script>window.x = {"loaderData":["{\"queries\":[{\"state\":{\"data\":{\"results\":[{\"publishedfileid\":\"\"},)"
    R"({\"publishedfileid\":\"2760520795\",\"creator\":\"76561198110858189\",\"consumer_appid\":1281930,\"file_type\":0,)"
    R"(\"preview_url\":\"https:\\/\\/images.steamusercontent.com\\/ugc\\/7416\\/14AA\\/\",\"title\":\"Particle Library\",)"
    R"(\"short_description\":\"Say \\\"hi\\\" caf\\u00e9 ñand\\\\more\",\"workshop_accepted\":false,)"
    R"(\"tags\":[{\"tag\":\"library\",\"display_name\":\"Library\"}],\"subscriptions\":989748,\"favorited\":1},)"
    R"({\"publishedfileid\":\"3398127341\",\"consumer_appid\":1281930,\"preview_url\":\"https://img/b.png\",)"
    R"(\"title\":\"Bloodshed+ || Better Blood\",\"short_description\":\"Blood\"},)"
    R"({\"publishedfileid\":\"2760520795\",\"title\":\"Repetido\"},)"
    R"({\"publishedfileid\":\"111\",\"consumer_appid\":105600,\"title\":\"Otro juego\"}]}}}]}"]};</script>)";

TEST(mods_workshop_parse_escaped) {
    auto items = parseWorkshopSearch(kWorkshopSample);
    CHECK(items.size() == 2, std::to_wstring(items.size()));
    if (items.size() < 2) return;
    CHECK(items[0].id == L"2760520795", items[0].id);
    CHECK(items[0].title == L"Particle Library", items[0].title);
    CHECK(items[0].previewUrl == L"https://images.steamusercontent.com/ugc/7416/14AA/", items[0].previewUrl);
    CHECK(items[0].description == L"Say \"hi\" café ñand\\more", items[0].description);
    CHECK(items[0].subscriptions == 989748, std::to_wstring(items[0].subscriptions));
    CHECK(items[1].id == L"3398127341" && items[1].title == L"Bloodshed+ || Better Blood", items[1].title);
    CHECK(items[1].subscriptions == -1 && items[1].previewUrl == L"https://img/b.png", items[1].previewUrl);
}

TEST(mods_workshop_parse_plain_and_junk) {
    std::string plain =
        R"({"results":[{"publishedfileid":"42","consumer_appid":1281930,"preview_url":"https://x/y.jpg",)"
        R"("title":"Mod \"A\"","short_description":"dé","subscriptions":7}]})";
    auto items = parseWorkshopSearch(plain);
    CHECK(items.size() == 1 && items[0].id == L"42" && items[0].title == L"Mod \"A\"" &&
              items[0].description == L"dé" && items[0].subscriptions == 7,
          items.empty() ? L"vacio" : items[0].title);
    CHECK(parseWorkshopSearch("").empty(), L"vacio");
    CHECK(parseWorkshopSearch("<html>sin resultados</html>").empty(), L"sin resultados");
    // cortado a la mitad: no se cuelga
    std::string cut(kWorkshopSample, 300);
    parseWorkshopSearch(cut);
    CHECK(parseWorkshopSearch(R"(\"publishedfileid\":\"12a\")").empty(), L"id no numerico");
}

TEST(mods_workshop_browse_path) {
    CHECK(workshopBrowsePath(L"") == L"/workshop/browse/?appid=1281930&browsesort=trend&section=readytouseitems",
          workshopBrowsePath(L""));
    CHECK(workshopBrowsePath(L"   ") == workshopBrowsePath(L""), L"solo espacios = populares");
    CHECK(workshopBrowsePath(L"calamity mod") ==
              L"/workshop/browse/?appid=1281930&searchtext=calamity%20mod&browsesort=textsearch&section=readytouseitems",
          workshopBrowsePath(L"calamity mod"));
    CHECK(workshopBrowsePath(L"ñ&=#") ==
              L"/workshop/browse/?appid=1281930&searchtext=%C3%B1%26%3D%23&browsesort=textsearch&section=readytouseitems",
          workshopBrowsePath(L"ñ&=#"));
}

// Una sola consulta real (solo lectura) al Workshop.
TEST(mods_workshop_live_search) {
    std::wstring err;
    auto items = fetchWorkshopSearch(L"Particle Library", &err);
    CHECK(items.has_value(), L"fallo la consulta: " + err);
    if (!items) return;
    bool found = false;
    for (auto& it : *items)
        if (it.id == L"2760520795") found = it.previewUrl.rfind(L"https://", 0) == 0 && !it.title.empty();
    CHECK(found, L"no aparecio Particle Library (" + std::to_wstring(items->size()) + L" resultados)");
}

#include "ModLibrary.h"

static const InstalledMod* findInstalled(const std::vector<InstalledMod>& mods, const std::wstring& name) {
    for (auto& m : mods)
        if (m.name == name) return &m;
    return nullptr;
}

static void fakeMod(const fs::path& f, const std::string& name, const std::string& version,
                    const std::string& tml = "2026.6.3.4") {
    std::error_code ec;
    fs::create_directories(f.parent_path(), ec);
    std::string info = fakeInfo("[c/FFFFFF:" + name + "] Bonito");
    writeFakeTmod(f, name, version, tml, {{"Info", info, (uint32_t)info.size()}});
}

TEST(mods_enabled_json_format_and_toggle) {
    CHECK(formatEnabledJson({L"A", L"B"}, true) == "[\r\n  \"A\",\r\n  \"B\"\r\n]\r\n", L"formato con salto final");
    CHECK(formatEnabledJson({L"A"}, false) == "[\r\n  \"A\"\r\n]", L"formato sin salto final");
    CHECK(formatEnabledJson({}, false) == "[]", L"vacio");
    CHECK(formatEnabledJson({L"a\"b\\c"}, false) == "[\r\n  \"a\\\"b\\\\c\"\r\n]", L"escapes");
    fs::path f = selfTestTempDir(L"mods_enabled") / L"Mods" / L"enabled.json";
    fs::create_directories(f.parent_path());
    writeFile(f, "[\r\n  \"Uno\",\r\n  \"Dos\",\r\n  \"Tres\"\r\n]");
    CHECK(setModEnabled(f, L"Dos", false), L"desactivar");
    CHECK(readFile(f) == "[\r\n  \"Uno\",\r\n  \"Tres\"\r\n]", L"quito Dos conservando orden y sin salto final");
    CHECK(setModEnabled(f, L"Cuatro", true), L"activar");
    CHECK(setModEnabled(f, L"Cuatro", true), L"activar dos veces");
    auto names = readEnabledJson(f);
    CHECK(names.size() == 3 && names[2] == L"Cuatro", std::to_wstring(names.size()));
    // con salto final se conserva
    writeFile(f, "[\r\n  \"Uno\"\r\n]\r\n");
    CHECK(setModEnabled(f, L"Dos", true) && readFile(f) == "[\r\n  \"Uno\",\r\n  \"Dos\"\r\n]\r\n", L"salto final");
    // sin archivo: se crea
    fs::path g = f.parent_path() / L"otro" / L"enabled.json";
    fs::create_directories(g.parent_path());
    CHECK(setModEnabled(g, L"X", true) && readEnabledJson(g) == std::vector<std::wstring>{L"X"}, L"crear");
}

TEST(mods_cmdline_profile_predicate) {
    std::wstring dotnet = L"\"C:\\Steam\\steamapps\\common\\tModLoader\\dotnet\\dotnet.exe\" ";
    std::wstring client = dotnet + L"tModLoader.dll";
    std::wstring server = dotnet + L"tModLoader.dll -server -config serverconfig.txt";
    std::wstring inst = dotnet + L"tModLoader.dll -tmlsavedirectory \"C:\\Users\\x\\Documents\\TerrariaServerManager\\Instancias\\Pack A\" -steamworkshopfolder none";
    std::optional<fs::path> instDir = fs::path(L"C:\\Users\\X\\Documents\\TerrariaServerManager\\Instancias\\Pack A\\");
    CHECK(commandLineUsesProfile(client, std::nullopt), L"cliente normal = principal");
    CHECK(commandLineUsesProfile(server, std::nullopt), L"servidor normal = principal");
    CHECK(!commandLineUsesProfile(inst, std::nullopt), L"instancia no es principal");
    CHECK(commandLineUsesProfile(inst, instDir), L"instancia (mayusculas y barra final)");
    CHECK(!commandLineUsesProfile(inst, fs::path(L"C:\\Users\\x\\Documents\\TerrariaServerManager\\Instancias\\Pack")),
          L"otra instancia con prefijo igual");
    CHECK(!commandLineUsesProfile(client, instDir), L"cliente normal no usa la instancia");
    CHECK(!commandLineUsesProfile(L"\"C:\\Windows\\notepad.exe\" algo.txt", std::nullopt), L"otro programa");
    CHECK(commandLineUsesProfile(dotnet + L"tModLoader.dll -tmlsavedirectory C:\\Inst\\B -server", fs::path(L"C:/Inst/B")),
          L"sin comillas y con /");
}

// Solo lectura: lista los procesos (debe verse este mismo).
TEST(mods_running_cmdlines_readonly) {
    auto all = runningCommandLines();
    bool self = false;
    for (auto& c : all) self |= c.find(L"--selftest") != std::wstring::npos;
    CHECK(all.size() > 5 && self, std::to_wstring(all.size()) + L" procesos");
}

TEST(mods_list_temp_profile) {
    fs::path base = selfTestTempDir(L"mods_list");
    fs::path ws = base / L"workshop", mods = base / L"inst" / L"Mods";
    fakeMod(ws / L"100" / L"2026.6" / L"A.tmod", "A", "1.1");
    fakeMod(ws / L"200" / L"2026.6" / L"B.tmod", "B", "2.0");
    fakeMod(mods / L"A.tmod", "A", "1.0");
    fakeMod(mods / L"B.tmod", "B", "2.0");
    fakeMod(mods / L"C.tmod", "C", "0.5");
    fakeMod(mods / L"D.tmod", "D", "3.0", "2099.1.1.1");
    writeFile(mods / L"enabled.json", "[\r\n  \"A\",\r\n  \"C\"\r\n]");

    // Como el juego normal: Mods + Workshop.
    ModProfile main{L"Principal", mods, ws, std::nullopt};
    auto list = listInstalledMods(main, L"2026.10.3.1", ws);
    CHECK(list.size() == 4, std::to_wstring(list.size()));
    auto a = findInstalled(list, L"A");
    CHECK(a && a->source == ModSource::Workshop && a->version == L"1.1" && a->workshopId == L"100" && a->enabled,
          a ? a->version : L"falta A");
    CHECK(a && a->localVersion == L"1.0" && a->newerVersion == L"1.1", L"A: copia suelta vieja");
    CHECK(a && a->displayName == L"A Bonito", a ? a->displayName : L"");
    auto b = findInstalled(list, L"B");
    CHECK(b && b->source == ModSource::Workshop && !b->enabled && b->newerVersion.empty(), L"B: empate gana Workshop");
    auto c = findInstalled(list, L"C");
    CHECK(c && c->source == ModSource::Local && c->enabled && c->compatible && c->file == mods / L"C.tmod", L"C suelto");
    auto d = findInstalled(list, L"D");
    CHECK(d && !d->compatible && d->version == L"3.0", L"D incompatible");

    // Como una instancia: solo su Mods; el Workshop de Steam sirve de referencia.
    ModProfile inst{L"Pack", mods, std::nullopt, base / L"inst"};
    list = listInstalledMods(inst, L"2026.10.3.1", ws);
    a = findInstalled(list, L"A");
    CHECK(a && a->source == ModSource::Local && a->version == L"1.0" && a->newerVersion == L"1.1" &&
              a->newerFile == ws / L"100" / L"2026.6" / L"A.tmod" && a->workshopId == L"100",
          a ? a->version + L" / " + a->newerVersion : L"falta A");
    b = findInstalled(list, L"B");
    CHECK(b && b->source == ModSource::Local && b->newerVersion.empty(), L"B igual al Workshop: sin aviso");
}

TEST(mods_install_temp_profile) {
    fs::path base = selfTestTempDir(L"mods_install");
    fs::path mods = base / L"inst" / L"Mods";
    fakeMod(mods / L"A.tmod", "A", "1.0");
    fakeMod(mods / L"Otro nombre.tmod", "A", "0.9");  // copia vieja con otro nombre de archivo
    writeFile(mods / L"enabled.json", "[\r\n  \"C\"\r\n]\r\n");
    fakeMod(base / L"bajado" / L"A.tmod", "A", "1.1");
    fakeMod(base / L"viejo" / L"A.tmod", "A", "0.5");
    fakeMod(base / L"bajado" / L"E.tmod", "E", "1.0");
    ModProfile p{L"Pack", mods, std::nullopt, base / L"inst"};
    CHECK(modsBackupDir(p).parent_path() == base / L"inst" / L"Respaldo_mods", modsBackupDir(p).wstring());

    std::wstring err;
    auto r = installTmodIntoProfile(base / L"bajado" / L"A.tmod", p, &err);
    CHECK(r && r->name == L"A" && r->version == L"1.1" && !r->alreadyInstalled, L"instalar A: " + err);
    if (!r) return;
    auto info = readTmodHeader(mods / L"A.tmod");
    CHECK(info && info->version == L"1.1", L"A.tmod nuevo en su lugar");
    CHECK(!fs::exists(mods / L"Otro nombre.tmod"), L"la otra copia vieja tambien va al respaldo");
    CHECK(fs::exists(r->backupDir / L"A.tmod") && fs::exists(r->backupDir / L"Otro nombre.tmod"), r->backupDir.wstring());
    CHECK(r->backupDir.parent_path() == base / L"inst" / L"Respaldo_mods", r->backupDir.wstring());
    CHECK(readFile(mods / L"enabled.json") == "[\r\n  \"C\",\r\n  \"A\"\r\n]\r\n", L"A activado");

    auto again = installTmodIntoProfile(base / L"bajado" / L"A.tmod", p, &err);
    CHECK(again && again->alreadyInstalled && again->backupDir.empty(), L"misma version: no se toca");
    auto older = installTmodIntoProfile(base / L"viejo" / L"A.tmod", p, &err);
    CHECK(older && older->alreadyInstalled, L"no baja de version");
    CHECK(readTmodHeader(mods / L"A.tmod")->version == L"1.1", L"sigue la 1.1");

    auto e = installTmodIntoProfile(base / L"bajado" / L"E.tmod", p, &err);
    CHECK(e && fs::exists(mods / L"E.tmod") && readEnabledJson(mods / L"enabled.json").size() == 3, L"E nuevo");
    CHECK(!installTmodIntoProfile(base / L"no-existe.tmod", p, &err) && !err.empty(), L"archivo invalido");
}

TEST(mods_workshop_cache_roundtrip) {
    fs::path f = selfTestTempDir(L"mods_cache") / L"workshop.json";
    CHECK(loadWorkshopCache(f).empty(), L"sin archivo");
    WorkshopCache c;
    c[L"2760520795"] = {L"ParticleLibrary", L"3.0.1"};
    c[L"42"] = {L"Mod\"Raro", L"1"};
    CHECK(saveWorkshopCache(f, c), L"guardar");
    auto back = loadWorkshopCache(f);
    CHECK(back.size() == 2 && back[L"2760520795"].name == L"ParticleLibrary" && back[L"42"].name == L"Mod\"Raro" &&
              back[L"2760520795"].version == L"3.0.1",
          std::to_wstring(back.size()));
    writeFile(f, "{basura");
    CHECK(loadWorkshopCache(f).empty(), L"basura");
    // Desde una carpeta del Workshop (solo lectura).
    auto real = workshopCacheFromFolder(kWorkshop, L"2026.10.3.1");
    CHECK(real.count(L"2824688072") && real[L"2824688072"].name == L"CalamityMod", L"CalamityMod en el Workshop");
}

// Solo lectura: el perfil Principal real.
TEST(mods_list_real_principal_readonly) {
    std::string before = readFile(mainModsDir() / L"enabled.json");
    Config cfg = loadConfig();
    auto profiles = defaultModProfiles(cfg);
    CHECK(!profiles.empty() && profiles[0].modsDir == mainModsDir() && profiles[0].workshopDir &&
              !profiles[0].saveDir,
          L"Principal");
    if (profiles.empty()) return;
    auto list = listInstalledMods(profiles[0], installedTmlVersion(cfg.tmlPath), steamWorkshopDir(cfg));
    auto cal = findInstalled(list, L"CalamityMod");
    CHECK(cal && cal->source == ModSource::Workshop && cal->workshopId == L"2824688072", L"CalamityMod");
    auto cdt = findInstalled(list, L"ColoredDamageTypes");
    CHECK(cdt && cdt->source == ModSource::Local && cdt->displayName == L"Colored Damage Types", L"ColoredDamageTypes");
    size_t enabled = 0;
    for (auto& m : list) enabled += m.enabled;
    CHECK(enabled == readEnabledJson(mainModsDir() / L"enabled.json").size(), std::to_wstring(enabled));
    CHECK(readFile(mainModsDir() / L"enabled.json") == before, L"listar no debe tocar enabled.json");
}

// Descarga real pequena (~160 KB) con SteamCMD, instalada solo en una carpeta temporal.
TEST(mods_install_workshop_live) {
    fs::path base = selfTestTempDir(L"mods_install_live");
    ModProfile p{L"Prueba", base / L"inst" / L"Mods", std::nullopt, base / L"inst"};
    fs::path cache = base / L"workshop.json";
    std::wstring err;
    double last = -1;
    auto r = installWorkshopItem(L"2562997415", p, installedTmlVersion(kTml), cache,
                                 [&](double f, const std::wstring&) { last = f; }, &err);
    CHECK(r.has_value(), L"instalar: " + err);
    if (!r) return;
    CHECK(fs::exists(p.modsDir / (r->name + L".tmod")), r->name);
    auto names = readEnabledJson(p.modsDir / L"enabled.json");
    CHECK(names.size() == 1 && names[0] == r->name, L"activado");
    auto c = loadWorkshopCache(cache);
    CHECK(c.count(L"2562997415") && c[L"2562997415"].name == r->name, L"recordado en la cache");
    CHECK(last >= 0.99, L"progreso");
    CHECK(!installWorkshopItem(L"12a", p, L"", cache, nullptr, &err) && !err.empty(), L"id invalido");
}

TEST(mods_workshop_filters_path) {
    const std::wstring base = L"/workshop/browse/?appid=1281930";
    WorkshopQuery q;  // por defecto: populares de la semana, solo 1.4.4
    CHECK(workshopBrowsePath(q) == base + L"&browsesort=trend&days=7&section=readytouseitems&requiredtags%5B%5D=1.4.4",
          workshopBrowsePath(q));
    q.text = L"calamity mod";
    q.sort = L"relevance";
    q.category = L"quality of life";
    q.side = L"Client";
    q.only144 = false;
    q.page = 2;
    CHECK(workshopBrowsePath(q) == base + L"&searchtext=calamity%20mod&browsesort=textsearch&section=readytouseitems"
                                          L"&requiredtags%5B%5D=quality%20of%20life&requiredtags%5B%5D=Client&p=2",
          workshopBrowsePath(q));
    WorkshopQuery r;
    r.sort = L"relevance";  // relevancia sin texto = populares
    r.days = 30;
    r.only144 = false;
    CHECK(workshopBrowsePath(r) == base + L"&browsesort=trend&days=30&section=readytouseitems", workshopBrowsePath(r));
    WorkshopQuery m;
    m.sort = L"mostrecent";
    m.only144 = false;
    m.text = L"  ";
    CHECK(workshopBrowsePath(m) == base + L"&browsesort=mostrecent&section=readytouseitems", workshopBrowsePath(m));
    WorkshopQuery bad;
    bad.sort = L"x&y";  // orden desconocido: populares
    bad.only144 = false;
    CHECK(workshopBrowsePath(bad) == base + L"&browsesort=trend&days=7&section=readytouseitems", workshopBrowsePath(bad));
}

TEST(mods_update_plan) {
    auto mk = [](const wchar_t* n, ModSource src, const wchar_t* id, const wchar_t* v, bool on) {
        InstalledMod m;
        m.name = n;
        m.source = src;
        m.workshopId = id;
        m.version = v;
        m.enabled = on;
        return m;
    };
    std::vector<InstalledMod> mods = {mk(L"A", ModSource::Local, L"1", L"1.0", true),
                                      mk(L"B", ModSource::Local, L"", L"2.0", false),
                                      mk(L"C", ModSource::Workshop, L"3", L"1.0", true),
                                      mk(L"D", ModSource::Local, L"", L"1.0", true)};
    auto plan = planProfileUpdate(mods, {{L"B", L"2"}, {L"C", L"3"}});
    CHECK(plan.size() == 2, std::to_wstring(plan.size()));
    if (plan.size() == 2) {
        CHECK(plan[0].name == L"A" && plan[0].id == L"1" && plan[0].enabled, L"A con su id");
        CHECK(plan[1].name == L"B" && plan[1].id == L"2" && !plan[1].enabled && plan[1].version == L"2.0", L"B por el mapa");
    }
}

// Todo en carpetas temporales.
TEST(mods_update_apply) {
    fs::path base = selfTestTempDir(L"mods_update");
    fs::path mods = base / L"inst" / L"Mods";
    fakeMod(mods / L"A.tmod", "A", "1.0");
    fakeMod(mods / L"B.tmod", "B", "2.0");
    fakeMod(mods / L"D.tmod", "D", "1.0");
    writeFile(mods / L"enabled.json", "[\r\n  \"A\"\r\n]\r\n");
    fakeMod(base / L"dl" / L"1" / L"2026.6" / L"A.tmod", "A", "1.1");
    fakeMod(base / L"dl" / L"2" / L"2026.6" / L"B.tmod", "B", "2.0");
    fakeMod(base / L"dl" / L"4" / L"2026.6" / L"D.tmod", "D", "1.5");
    ModProfile p{L"Pack", mods, std::nullopt, base / L"inst"};
    std::vector<ProfileUpdateItem> plan = {{L"A", L"1", L"1.0", true}, {L"B", L"2", L"2.0", false},
                                           {L"C", L"3", L"1.0", false}, {L"D", L"4", L"1.0", false}};
    std::map<std::wstring, fs::path> dl = {{L"1", base / L"dl" / L"1"}, {L"2", base / L"dl" / L"2"}, {L"4", base / L"dl" / L"4"}};
    auto r = applyWorkshopUpdates(p, plan, dl, L"2026.10.3.1");
    CHECK(r.updated.size() == 2 && r.upToDate.size() == 1 && r.failed.size() == 1,
          std::to_wstring(r.updated.size()) + L"/" + std::to_wstring(r.upToDate.size()) + L"/" + std::to_wstring(r.failed.size()));
    CHECK(readTmodHeader(mods / L"A.tmod")->version == L"1.1", L"A actualizado");
    CHECK(readTmodHeader(mods / L"D.tmod")->version == L"1.5", L"D actualizado");
    auto on = readEnabledJson(mods / L"enabled.json");
    CHECK(on.size() == 1 && on[0] == L"A", L"D sigue desactivado y A activado");
    // Los ids confirmados (el archivo bajado es ese mod) se pueden recordar; C no se pudo bajar.
    CHECK(r.confirmed.size() == 3 && r.confirmed.count(L"1") && r.confirmed.at(L"4").name == L"D" &&
              r.confirmed.at(L"4").version == L"1.5",
          std::to_wstring(r.confirmed.size()));
}

// ---------------------------------------------------------------- Memoria (RAM de tModLoader)

TEST(mem_env_vars) {
    CHECK(memoryEnvVars({}).empty(), L"normal y sin limite: nada");
    auto six = memoryEnvVars({6, L"normal"});
    CHECK(six.size() == 1 && six[0].first == L"DOTNET_GCHeapHardLimit" && six[0].second == L"0x180000000",
          six.empty() ? L"vacio" : six[0].second);
    auto perf = memoryEnvVars({0, L"performance"});
    CHECK(perf.size() == 2 && perf[0] == std::make_pair(std::wstring(L"DOTNET_gcServer"), std::wstring(L"1")) &&
              perf[1] == std::make_pair(std::wstring(L"DOTNET_gcConcurrent"), std::wstring(L"1")),
          std::to_wstring(perf.size()));
    auto save = memoryEnvVars({8, L"saving"});
    CHECK(save.size() == 2 && save[0].second == L"0x200000000" && save[1].first == L"DOTNET_GCConserveMemory" &&
              save[1].second == L"7",
          std::to_wstring(save.size()));
    CHECK(memoryEnvVars({-3, L"raro"}).empty(), L"valores invalidos = normal");
}

TEST(mem_env_block) {
    std::wstring b = makeEnvironmentBlock({L"TEMP=t", L"Path=C:\\x", L"DOTNET_gcServer=0", L"=C:=C:\\"},
                                          {{L"DOTNET_gcServer", L"1"}, {L"DOTNET_GCHeapHardLimit", L"0x1"}});
    // Entradas separadas por \0, ordenadas sin distinguir mayusculas, y terminado en \0\0.
    std::vector<std::wstring> parts;
    for (size_t i = 0; i < b.size();) {
        size_t z = b.find(L'\0', i);
        if (z == std::wstring::npos || z == i) break;
        parts.push_back(b.substr(i, z - i));
        i = z + 1;
    }
    CHECK(b.size() >= 2 && b[b.size() - 1] == L'\0' && b[b.size() - 2] == L'\0', L"doble nulo al final");
    std::vector<std::wstring> want = {L"=C:=C:\\", L"DOTNET_GCHeapHardLimit=0x1", L"DOTNET_gcServer=1", L"Path=C:\\x", L"TEMP=t"};
    CHECK(parts == want, parts.empty() ? L"vacio" : parts[0] + L" ... (" + std::to_wstring(parts.size()) + L")");
    CHECK(!currentEnvironment().empty(), L"entorno actual");
}

TEST(mem_settings_ini) {
    MemorySettings s{12, L"performance"};
    auto back = parseMemorySettings(serializeMemorySettings(s));
    CHECK(back.limitGB == 12 && back.mode == L"performance", std::to_wstring(back.limitGB) + L" " + back.mode);
    auto junk = parseMemorySettings("ram_limite_gb=abc\nram_modo=turbo\n");
    CHECK(junk.limitGB == 0 && junk.mode == L"normal", L"basura = por defecto");
    // Instancia (carpeta temporal): se guarda en su launcher.ini.
    fs::path dir = selfTestTempDir(L"mem-inst");
    CHECK(saveMemorySettings(dir, {6, L"saving"}), L"guardar");
    auto l = loadMemorySettings(dir);
    CHECK(l.limitGB == 6 && l.mode == L"saving" && fs::exists(dir / L"launcher.ini"), L"leer");
    CHECK(loadMemorySettings(dir / L"no-existe").limitGB == 0, L"sin archivo = por defecto");
    // Tu tModLoader: en servidor.ini (solo se prueba el formato, sin tocar el archivo real).
    Config c;
    c.ramLimitGB = 8;
    c.ramMode = L"saving";
    Config back2 = parseConfig(serializeConfig(c));
    CHECK(back2.ramLimitGB == 8 && back2.ramMode == L"saving", L"servidor.ini");
}

TEST(mem_oom_and_usage) {
    CHECK(looksLikeOutOfMemory(L"Unhandled exception. System.OutOfMemoryException: Insufficient memory"), L"OOM");
    CHECK(looksLikeOutOfMemory(L"GC heap hard limit exceeded"), L"limite");
    CHECK(!looksLikeOutOfMemory(L"Server started"), L"normal");
    CHECK(processPrivateBytes(GetCurrentProcessId()) > (1u << 20), L"memoria propia");
    CHECK(formatMemory(3435973837ull) == L"3.2 GB", formatMemory(3435973837ull));
    CHECK(formatMemory(850ull << 20) == L"850 MB", formatMemory(850ull << 20));
}

// Un proceso real recibe las variables (asi arranca el servidor con sus ajustes de memoria).
TEST(mem_env_reaches_child) {
    fs::path out = selfTestTempDir(L"mem-child") / L"env.txt";
    std::wstring block = makeEnvironmentBlock(currentEnvironment(), memoryEnvVars({6, L"performance"}));
    std::wstring cmd = L"cmd.exe /c echo [%DOTNET_GCHeapHardLimit%][%DOTNET_gcServer%] > \"" + out.wstring() + L"\"";
    std::vector<wchar_t> buf(cmd.begin(), cmd.end());
    buf.push_back(L'\0');
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    bool ok = CreateProcessW(nullptr, buf.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW | CREATE_UNICODE_ENVIRONMENT,
                             block.data(), nullptr, &si, &pi);
    CHECK(ok, L"CreateProcess " + std::to_wstring(GetLastError()));
    if (!ok) return;
    WaitForSingleObject(pi.hProcess, 10000);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    std::string got = readFile(out);
    CHECK(got.rfind("[0x180000000][1]", 0) == 0, std::wstring(got.begin(), got.end()));
}

TEST(mods_workshop_match_by_name) {
    CHECK(splitCamelCase(L"ParticleLibrary") == L"Particle Library", splitCamelCase(L"ParticleLibrary"));
    CHECK(splitCamelCase(L"CalValEX") == L"Cal Val EX", splitCamelCase(L"CalValEX"));
    CHECK(normalizeModTitle(L"Summoners' Association") == L"summonersassociation", normalizeModTitle(L"Summoners' Association"));
    auto it = [](const wchar_t* id, const wchar_t* t) { WorkshopItem w; w.id = id; w.title = t; return w; };
    std::vector<WorkshopItem> r = {it(L"3398127341", L"Bloodshed+ || Better Blood Particles"),
                                   it(L"2760520795", L"Particle Library"), it(L"3267766916", L"Flame Particle Lag Fix")};
    auto a = pickWorkshopMatch(r, L"Particle Library", L"ParticleLibrary");
    CHECK(a && *a == L"2760520795", a ? *a : L"(nada)");
    std::vector<WorkshopItem> s = {it(L"2818817085", L"Better Respawn"), it(L"2562997415", L"Shorter Respawn Time")};
    auto b = pickWorkshopMatch(s, L"Shorter Respawn", L"ShorterRespawn");  // el titulo empieza igual
    CHECK(b && *b == L"2562997415", b ? *b : L"(nada)");
    std::vector<WorkshopItem> t = {it(L"1", L"Calamity Overhaul"), it(L"2", L"Pets Overhaul")};
    CHECK(!pickWorkshopMatch(t, L"Rain Overhaul", L"RainOverhaul").has_value(), L"sin parecido: nada");
    std::vector<WorkshopItem> u = {it(L"9", L"Summoners' Association Sentries Addon"), it(L"2561619075", L"Summoners' Association")};
    auto c = pickWorkshopMatch(u, L"Summoners' Association", L"SummonersAssociation");
    CHECK(c && *c == L"2561619075", c ? *c : L"(nada)");  // exacto gana a "empieza igual"
}

// Solo lectura: busca en el Workshop real tres mods sueltos por su nombre.
TEST(mods_workshop_match_live) {
    struct Case { const wchar_t* display; const wchar_t* internal; const wchar_t* id; };
    for (auto c : {Case{L"Particle Library", L"ParticleLibrary", L"2760520795"},
                   Case{L"Pets Overhaul", L"PetsOverhaul", L"2982195397"},
                   Case{L"Summoners' Association", L"SummonersAssociation", L"2561619075"}}) {
        WorkshopQuery q;
        q.text = c.display;
        q.sort = L"relevance";
        std::wstring err;
        auto r = fetchWorkshopSearch(q, &err);
        CHECK(r.has_value(), std::wstring(c.display) + L": " + err);
        if (!r) continue;
        auto id = pickWorkshopMatch(*r, c.display, c.internal);
        CHECK(id && *id == c.id, std::wstring(c.display) + L" -> " + (id ? *id : L"(nada)"));
    }
}

TEST(launch_main_client_cmdline) {
    Config c;
    c.tmlPath = L"D:\\Juegos\\tModLoader";
    CHECK(mainClientCommandLine(c) == L"\"D:\\Juegos\\tModLoader\\dotnet\\dotnet.exe\" tModLoader.dll",
          mainClientCommandLine(c));
}

TEST(launch_client_window_visible) {
    STARTUPINFOW si = clientStartupInfo();
    CHECK(si.cb == sizeof(si), L"cb");
    CHECK(!(si.dwFlags & STARTF_USESHOWWINDOW), L"no debe forzar el modo de la primera ventana (ocultaba el juego)");
}
