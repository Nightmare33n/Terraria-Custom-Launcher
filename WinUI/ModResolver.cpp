#include "corepch.h"
#include "ModResolver.h"

#include <fstream>
#include <iterator>
#include <map>

#include "Core.h"
#include "Tmod.h"

using winrt::Windows::Data::Json::JsonArray;
using winrt::Windows::Data::Json::JsonObject;
using winrt::Windows::Data::Json::JsonValueType;

static std::vector<long> versionParts(const std::wstring& v) {
    std::vector<long> parts;
    size_t i = 0;
    while (i <= v.size()) {
        size_t dot = v.find(L'.', i);
        std::wstring part = v.substr(i, dot == std::wstring::npos ? std::wstring::npos : dot - i);
        parts.push_back(part.empty() ? 0 : std::wcstol(part.c_str(), nullptr, 10));
        if (dot == std::wstring::npos) break;
        i = dot + 1;
    }
    return parts;
}

int compareVersions(const std::wstring& a, const std::wstring& b) {
    auto pa = versionParts(a), pb = versionParts(b);
    size_t n = std::max(pa.size(), pb.size());
    for (size_t i = 0; i < n; i++) {
        long x = i < pa.size() ? pa[i] : 0, y = i < pb.size() ? pb[i] : 0;
        if (x != y) return x < y ? -1 : 1;
    }
    return 0;
}

static std::wstring readUtf8File(const fs::path& p) {
    std::ifstream f(p, std::ios::binary);
    std::string s((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    if (s.size() >= 3 && (unsigned char)s[0] == 0xEF && (unsigned char)s[1] == 0xBB && (unsigned char)s[2] == 0xBF)
        s.erase(0, 3);
    return winrt::to_hstring(s).c_str();
}

std::wstring installedTmlVersion(const fs::path& tmlDir) {
    try {
        fs::path cfg = worldsDir().parent_path() / L"config.json";
        JsonObject o;
        if (JsonObject::TryParse(readUtf8File(cfg), o) && o.HasKey(L"LastLaunchedTModLoaderVersion")) {
            auto v = o.GetNamedValue(L"LastLaunchedTModLoaderVersion");
            if (v.ValueType() == JsonValueType::String && !v.GetString().empty()) return std::wstring(v.GetString());
        }
    } catch (...) {
    }
    // Respaldo: ProductVersion de tModLoader.dll, "1.4.4.9+2026.10.3.1|..."
    fs::path dll = tmlDir / L"tModLoader.dll";
    DWORD handle = 0, size = GetFileVersionInfoSizeW(dll.c_str(), &handle);
    if (!size) return L"";
    std::vector<BYTE> data(size);
    if (!GetFileVersionInfoW(dll.c_str(), 0, size, data.data())) return L"";
    wchar_t* text = nullptr;
    UINT len = 0;
    if (!VerQueryValueW(data.data(), L"\\StringFileInfo\\000004b0\\ProductVersion", (LPVOID*)&text, &len) || !text)
        return L"";
    std::wstring pv(text);
    size_t plus = pv.find(L'+'), bar = pv.find(L'|');
    if (plus == std::wstring::npos) return L"";
    return pv.substr(plus + 1, bar == std::wstring::npos ? std::wstring::npos : bar - plus - 1);
}

std::vector<std::wstring> readEnabledJson(const fs::path& file) {
    std::vector<std::wstring> names;
    JsonArray arr;
    if (!JsonArray::TryParse(readUtf8File(file), arr)) return names;
    for (auto const& v : arr)
        if (v.ValueType() == JsonValueType::String) names.emplace_back(v.GetString());
    return names;
}

// Una version de tML ("2026.6" o "2026.6.3.4") sirve si es de la serie 1.4.4 (>= 2023) y no mas nueva que la instalada.
static bool tmlCompatible(const std::wstring& candidate, const std::wstring& installed) {
    auto c = versionParts(candidate), i = versionParts(installed);
    if (c.size() < 2 || i.size() < 2) return false;
    if (c[0] < 2023) return false;
    return c[0] < i[0] || (c[0] == i[0] && c[1] <= i[1]);
}

std::optional<fs::path> pickWorkshopFile(const fs::path& itemDir, const std::wstring& tmlVersion) {
    std::optional<fs::path> best;
    std::wstring bestVersion, bestTml;
    std::error_code ec;
    auto consider = [&](const fs::path& f) {
        auto info = readTmodHeader(f);
        if (!info || !tmlCompatible(info->tmlVersion, tmlVersion)) return;
        int cmp = best ? compareVersions(info->version, bestVersion) : 1;
        if (cmp > 0 || (cmp == 0 && compareVersions(info->tmlVersion, bestTml) > 0)) {
            best = f;
            bestVersion = info->version;
            bestTml = info->tmlVersion;
        }
    };
    for (auto& e : fs::directory_iterator(itemDir, ec)) {
        if (e.is_regular_file() && e.path().extension() == L".tmod") consider(e.path());
        if (!e.is_directory() || !tmlCompatible(e.path().filename().wstring(), tmlVersion)) continue;
        for (auto& f : fs::directory_iterator(e.path(), ec))
            if (f.is_regular_file() && f.path().extension() == L".tmod") consider(f.path());
    }
    return best;
}

std::vector<ResolvedMod> resolveMods(const std::vector<std::wstring>& names, const fs::path& modsDir,
                                     const fs::path& workshopDir, const std::wstring& tmlVersion,
                                     std::vector<std::wstring>* missing) {
    std::map<std::wstring, ResolvedMod> candidates;  // mejor candidato por nombre de mod
    auto offer = [&](ResolvedMod m) {
        auto it = candidates.find(m.name);
        if (it == candidates.end()) {
            candidates.emplace(m.name, std::move(m));
            return;
        }
        int cmp = compareVersions(m.version, it->second.version);
        bool workshopTie = cmp == 0 && m.source == ModSource::Workshop && it->second.source == ModSource::Local;
        if (cmp > 0 || workshopTie) it->second = std::move(m);
    };

    std::error_code ec;
    for (auto& item : fs::directory_iterator(workshopDir, ec)) {
        if (!item.is_directory()) continue;
        auto file = pickWorkshopFile(item.path(), tmlVersion);
        if (!file) continue;
        auto info = readTmodHeader(*file);
        if (!info) continue;
        offer({info->name, info->version, item.path().filename().wstring(), *file, ModSource::Workshop});
    }
    for (auto& e : fs::directory_iterator(modsDir, ec)) {
        if (!e.is_regular_file() || e.path().extension() != L".tmod") continue;
        auto info = readTmodHeader(e.path());
        if (!info || !tmlCompatible(info->tmlVersion, tmlVersion)) continue;
        offer({info->name, info->version, L"", e.path(), ModSource::Local});
    }

    std::vector<ResolvedMod> result;
    for (auto& n : names) {
        auto it = candidates.find(n);
        if (it != candidates.end()) result.push_back(it->second);
        else if (missing) missing->push_back(n);
    }
    return result;
}
