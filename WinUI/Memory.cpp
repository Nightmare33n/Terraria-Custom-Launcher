#include "corepch.h"
#include "Memory.h"

#include <psapi.h>

#include <algorithm>
#include <cwctype>

#include "Core.h"

namespace {
bool validMode(const std::wstring& m) { return m == L"normal" || m == L"performance" || m == L"saving"; }

std::wstring hexBytes(uint64_t v) {
    wchar_t buf[32];
    swprintf(buf, 32, L"0x%llX", (unsigned long long)v);
    return buf;
}

std::wstring lowerStr(std::wstring s) {
    for (auto& c : s) c = (wchar_t)towlower(c);
    return s;
}
}  // namespace

EnvVars memoryEnvVars(const MemorySettings& s) {
    EnvVars v;
    if (s.limitGB > 0) v.push_back({L"DOTNET_GCHeapHardLimit", hexBytes((uint64_t)s.limitGB << 30)});
    if (s.mode == L"performance") {
        // Recolector "de servidor": varios hilos limpian en paralelo (menos tirones, algo mas de RAM).
        v.push_back({L"DOTNET_gcServer", L"1"});
        v.push_back({L"DOTNET_gcConcurrent", L"1"});
    } else if (s.mode == L"saving") {
        v.push_back({L"DOTNET_GCConserveMemory", L"7"});  // 0-9: compacta mas para usar menos RAM
    }
    return v;
}

std::wstring makeEnvironmentBlock(const std::vector<std::wstring>& current, const EnvVars& overrides) {
    auto nameOf = [](const std::wstring& e) {
        size_t eq = e.find(L'=', 1);  // las entradas "=C:=..." empiezan con '='
        return eq == std::wstring::npos ? e : e.substr(0, eq);
    };
    std::vector<std::wstring> entries;
    for (auto& e : current) {
        bool replaced = false;
        for (auto& [k, val] : overrides)
            if (_wcsicmp(nameOf(e).c_str(), k.c_str()) == 0) replaced = true;
        if (!replaced && !e.empty()) entries.push_back(e);
    }
    for (auto& [k, val] : overrides) entries.push_back(k + L"=" + val);
    std::sort(entries.begin(), entries.end(),
              [](const std::wstring& a, const std::wstring& b) { return _wcsicmp(a.c_str(), b.c_str()) < 0; });
    std::wstring block;
    for (auto& e : entries) {
        block += e;
        block.push_back(L'\0');
    }
    block.push_back(L'\0');
    if (entries.empty()) block.push_back(L'\0');
    return block;
}

std::vector<std::wstring> currentEnvironment() {
    std::vector<std::wstring> out;
    wchar_t* env = GetEnvironmentStringsW();
    if (!env) return out;
    for (const wchar_t* p = env; *p; p += wcslen(p) + 1) out.emplace_back(p);
    FreeEnvironmentStringsW(env);
    return out;
}

MemorySettings parseMemorySettings(const std::string& ini) {
    MemorySettings s;
    size_t pos = 0;
    while (pos < ini.size()) {
        size_t nl = ini.find('\n', pos);
        std::string line = ini.substr(pos, nl == std::string::npos ? std::string::npos : nl - pos);
        pos = nl == std::string::npos ? ini.size() : nl + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string k = line.substr(0, eq), v = line.substr(eq + 1);
        if (k == "ram_limite_gb") {
            try {
                s.limitGB = std::max(0, std::stoi(v));
            } catch (...) {
                s.limitGB = 0;
            }
        } else if (k == "ram_modo") {
            std::wstring m(v.begin(), v.end());
            if (validMode(m)) s.mode = m;
        }
    }
    return s;
}

std::string serializeMemorySettings(const MemorySettings& s) {
    std::string mode(s.mode.begin(), s.mode.end());
    return "ram_limite_gb=" + std::to_string(std::max(0, s.limitGB)) + "\r\nram_modo=" + mode + "\r\n";
}

MemorySettings loadMemorySettings(const std::optional<fs::path>& saveDir) {
    if (!saveDir) {
        Config c = loadConfig();
        MemorySettings s{std::max(0, c.ramLimitGB), validMode(c.ramMode) ? c.ramMode : L"normal"};
        return s;
    }
    std::error_code ec;
    fs::path f = *saveDir / L"launcher.ini";
    if (!fs::exists(f, ec)) return {};
    return parseMemorySettings(readFile(f));
}

bool saveMemorySettings(const std::optional<fs::path>& saveDir, const MemorySettings& s) {
    if (!saveDir) {
        updateConfig([&](Config& c) {
            c.ramLimitGB = std::max(0, s.limitGB);
            c.ramMode = validMode(s.mode) ? s.mode : L"normal";
        });
        return true;
    }
    std::error_code ec;
    fs::create_directories(*saveDir, ec);
    return writeFile(*saveDir / L"launcher.ini", serializeMemorySettings(s));
}

bool looksLikeOutOfMemory(const std::wstring& line) {
    std::wstring l = lowerStr(line);
    return l.find(L"outofmemoryexception") != std::wstring::npos || l.find(L"heap hard limit") != std::wstring::npos ||
           l.find(L"out of memory") != std::wstring::npos;
}

uint64_t processPrivateBytes(DWORD pid) {
    HANDLE h = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, pid);
    if (!h) return 0;
    PROCESS_MEMORY_COUNTERS_EX pmc{};
    pmc.cb = sizeof(pmc);
    uint64_t v = GetProcessMemoryInfo(h, (PROCESS_MEMORY_COUNTERS*)&pmc, sizeof(pmc)) ? pmc.PrivateUsage : 0;
    CloseHandle(h);
    return v;
}

uint64_t jobPrivateBytes(HANDLE job) {
    if (!job) return 0;
    struct {
        JOBOBJECT_BASIC_PROCESS_ID_LIST list;
        ULONG_PTR more[63];
    } ids{};
    ids.list.NumberOfAssignedProcesses = 64;
    if (!QueryInformationJobObject(job, JobObjectBasicProcessIdList, &ids, sizeof(ids), nullptr)) return 0;
    uint64_t total = 0;
    for (DWORD i = 0; i < ids.list.NumberOfProcessIdsInList && i < 64; i++)
        total += processPrivateBytes((DWORD)ids.list.ProcessIdList[i]);
    return total;
}

std::wstring formatMemory(uint64_t bytes) {
    wchar_t buf[32];
    if (bytes >= (1ull << 30)) swprintf(buf, 32, L"%.1f GB", bytes / 1073741824.0);
    else swprintf(buf, 32, L"%llu MB", (unsigned long long)(bytes >> 20));
    return buf;
}
