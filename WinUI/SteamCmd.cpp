#include "corepch.h"
#include "SteamCmd.h"

#include <urlmon.h>

#include <algorithm>
#include <set>
#include <sstream>

#include "Zip.h"

static const wchar_t* kSteamCmdUrl = L"https://steamcdn-a.akamaihd.net/client/installer/steamcmd.zip";
static const DWORD kBatchTimeoutMs = 15 * 60 * 1000;

fs::path managerRoot() {
    PWSTR docs = nullptr;
    fs::path p;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Documents, 0, nullptr, &docs))) p = docs;
    CoTaskMemFree(docs);
    return p / L"TerrariaServerManager";
}

fs::path steamCmdDir() { return managerRoot() / L"steamcmd"; }

static std::atomic<bool> g_cancel{false};

void cancelDownloads() { g_cancel = true; }

// Corre un proceso oculto y devuelve su salida (stdout+stderr). false si no arranco, se paso del tiempo o se cancelo.
// Va en un Job propio: el limite de tiempo y la cancelacion cierran tambien lo que SteamCMD lance (se reinicia solo
// al actualizarse), y si la app se cierra el Job se cierra con ella.
static bool runCapture(const std::wstring& cmd, const fs::path& cwd, DWORD timeoutMs, std::string& output,
                       const std::function<void(const std::string&)>& onLine) {
    SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
    HANDLE rd, wr;
    if (!CreatePipe(&rd, &wr, &sa, 0)) return false;
    SetHandleInformation(rd, HANDLE_FLAG_INHERIT, 0);
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESTDHANDLES;
    si.hStdOutput = wr;
    si.hStdError = wr;
    si.hStdInput = nullptr;
    PROCESS_INFORMATION pi{};
    std::vector<wchar_t> buf(cmd.begin(), cmd.end());
    buf.push_back(L'\0');
    BOOL ok = CreateProcessW(nullptr, buf.data(), nullptr, nullptr, TRUE, CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr,
                             cwd.c_str(), &si, &pi);
    CloseHandle(wr);
    if (!ok) {
        CloseHandle(rd);
        return false;
    }
    HANDLE job = CreateJobObjectW(nullptr, nullptr);
    if (job) {
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION lim{};
        lim.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        SetInformationJobObject(job, JobObjectExtendedLimitInformation, &lim, sizeof(lim));
        AssignProcessToJobObject(job, pi.hProcess);
    }
    ResumeThread(pi.hThread);

    std::atomic<bool> stop{false}, cut{false};
    std::thread killer([&] {
        auto deadline = GetTickCount64() + timeoutMs;
        while (!stop) {
            if (g_cancel || GetTickCount64() > deadline) {
                cut = true;
                if (job) TerminateJobObject(job, 1);
                else TerminateProcess(pi.hProcess, 1);
                break;
            }
            // Sigue mientras quede algun proceso del Job vivo (SteamCMD puede relanzarse).
            JOBOBJECT_BASIC_ACCOUNTING_INFORMATION info{};
            bool alive = job ? (QueryInformationJobObject(job, JobObjectBasicAccountingInformation, &info, sizeof(info), nullptr) &&
                                info.ActiveProcesses > 0)
                             : WaitForSingleObject(pi.hProcess, 0) == WAIT_TIMEOUT;
            if (!alive) break;
            Sleep(250);
        }
    });
    std::string pending;
    char chunk[4096];
    DWORD got = 0;
    while (ReadFile(rd, chunk, sizeof(chunk), &got, nullptr) && got > 0) {
        output.append(chunk, got);
        pending.append(chunk, got);
        size_t nl;
        while ((nl = pending.find('\n')) != std::string::npos) {
            std::string line = pending.substr(0, nl);
            pending.erase(0, nl + 1);
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (onLine) onLine(line);
        }
    }
    if (!pending.empty() && onLine) onLine(pending);
    stop = true;
    killer.join();
    CloseHandle(rd);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    if (job) CloseHandle(job);  // KILL_ON_JOB_CLOSE: no queda nada suelto
    return !cut;
}

bool ensureSteamCmd(Progress progress, std::wstring* error) {
    auto report = [&](double f, const std::wstring& d) {
        if (progress) progress(f, d);
    };
    std::error_code ec;
    fs::path dir = steamCmdDir();
    fs::path exe = dir / L"steamcmd.exe";
    // Ya instalado y actualizado alguna vez (crea la carpeta "package").
    if (fs::exists(exe, ec) && fs::exists(dir / L"package", ec)) return true;

    fs::create_directories(dir, ec);
    if (!fs::exists(exe, ec)) {
        report(0.0, L"Descargando SteamCMD (Valve)...");
        fs::path zip = dir / L"steamcmd.zip";
        if (FAILED(URLDownloadToFileW(nullptr, kSteamCmdUrl, zip.c_str(), 0, nullptr))) {
            if (error) *error = L"No pude descargar SteamCMD. Revisa tu conexion a internet.";
            return false;
        }
        bool unzipped = unzipTo(zip, dir);
        fs::remove(zip, ec);
        if (!unzipped || !fs::exists(exe, ec)) {
            if (error) *error = L"No pude descomprimir SteamCMD.";
            return false;
        }
    }
    report(0.3, L"Actualizando SteamCMD (solo la primera vez, puede tardar)...");
    std::string out;
    runCapture(L"\"" + exe.wstring() + L"\" +quit", dir, kBatchTimeoutMs, out, nullptr);
    if (!fs::exists(dir / L"package", ec)) {
        if (error) *error = L"SteamCMD no termino de actualizarse.";
        return false;
    }
    report(1.0, L"SteamCMD listo");
    return true;
}

static bool itemHasTmod(const fs::path& itemDir) {
    std::error_code ec;
    for (auto& e : fs::recursive_directory_iterator(itemDir, ec))
        if (e.is_regular_file() && e.path().extension() == L".tmod") return true;
    return false;
}

DownloadResult downloadWorkshopItems(const std::vector<std::wstring>& ids, Progress progress) {
    DownloadResult result;
    fs::path dir = steamCmdDir();
    fs::path exe = dir / L"steamcmd.exe";
    fs::path content = dir / L"steamapps" / L"workshop" / L"content" / L"1281930";
    g_cancel = false;
    size_t total = ids.size();
    std::set<std::wstring> done;  // cada mod cuenta una sola vez en el progreso
    auto report = [&](const std::wstring& d) {
        if (progress) progress(total ? std::min(1.0, (double)done.size() / total) : 1.0, d);
    };

    std::vector<std::wstring> pending = ids;
    for (int attempt = 0; attempt < 3 && !pending.empty() && !g_cancel; attempt++) {
        std::vector<std::wstring> stillFailing;
        for (size_t start = 0; start < pending.size(); start += 10) {
            if (g_cancel) {
                stillFailing.insert(stillFailing.end(), pending.begin() + start, pending.end());
                break;
            }
            std::vector<std::wstring> batch(pending.begin() + start,
                                            pending.begin() + std::min(pending.size(), start + 10));
            std::wstring cmd = L"\"" + exe.wstring() + L"\" +login anonymous";
            for (auto& id : batch) cmd += L" +workshop_download_item 1281930 " + id;
            cmd += L" +quit";
            std::set<std::wstring> succeeded;
            std::string out;
            runCapture(cmd, dir, kBatchTimeoutMs, out, [&](const std::string& line) {
                auto pos = line.find("Success. Downloaded item ");
                if (pos == std::string::npos) return;
                std::istringstream ss(line.substr(pos + 25));
                std::string id;
                ss >> id;
                std::wstring wid(winrt::to_hstring(id));
                succeeded.insert(wid);
                done.insert(wid);
                report(L"Descargado " + wid);
            });
            for (auto& id : batch) {
                fs::path item = content / id;
                if (succeeded.count(id) && itemHasTmod(item)) result.ok[id] = item;
                else stillFailing.push_back(id);
            }
        }
        pending = stillFailing;
        if (!pending.empty() && attempt < 2) report(L"Reintentando " + std::to_wstring(pending.size()) + L" mods...");
    }
    result.failed = pending;
    for (auto& id : ids) done.insert(id);
    report(g_cancel ? L"Descargas canceladas" : L"Descargas terminadas");
    return result;
}
