#include "corepch.h"
#include "Strings.h"
#include "Launch.h"
#include "Memory.h"

std::wstring clientCommandLine(const Config& cfg, const Instance& inst) {
    fs::path dotnet = fs::path(cfg.tmlPath) / L"dotnet" / L"dotnet.exe";
    return L"\"" + dotnet.wstring() + L"\" tModLoader.dll -tmlsavedirectory \"" + inst.dir.wstring() +
           L"\" -steamworkshopfolder none";
}

STARTUPINFOW clientStartupInfo() {
    STARTUPINFOW si{};
    si.cb = sizeof(si);  // la consola de dotnet ya no se ve por CREATE_NO_WINDOW
    return si;
}

std::wstring mainClientCommandLine(const Config& cfg) {
    fs::path dotnet = fs::path(cfg.tmlPath) / L"dotnet" / L"dotnet.exe";
    return L"\"" + dotnet.wstring() + L"\" tModLoader.dll";
}

bool launchMainClient(const Config& cfg, std::wstring* error) {
    std::error_code ec;
    if (!fs::exists(fs::path(cfg.tmlPath) / L"tModLoader.dll", ec)) {
        if (error) *error = tr("lg.notml2") + cfg.tmlPath;
        return false;
    }
    std::wstring cmd = mainClientCommandLine(cfg);
    std::vector<wchar_t> buf(cmd.begin(), cmd.end());
    buf.push_back(L'\0');
    STARTUPINFOW si = clientStartupInfo();
    PROCESS_INFORMATION pi{};
    auto vars = memoryEnvVars(loadMemorySettings(std::nullopt));  // la memoria de "Mi tModLoader" tambien aplica
    std::wstring envBlock = vars.empty() ? std::wstring() : makeEnvironmentBlock(currentEnvironment(), vars);
    DWORD flags = CREATE_NO_WINDOW | (envBlock.empty() ? 0 : CREATE_UNICODE_ENVIRONMENT);
    if (!CreateProcessW(nullptr, buf.data(), nullptr, nullptr, FALSE, flags, envBlock.empty() ? nullptr : envBlock.data(),
                        cfg.tmlPath.c_str(), &si, &pi)) {
        if (error) *error = tr("lg.openfail") + std::to_wstring(GetLastError()) + L").";
        return false;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}

bool launchClient(const Config& cfg, const Instance& inst, std::wstring* error) {
    std::error_code ec;
    if (!fs::exists(fs::path(cfg.tmlPath) / L"tModLoader.dll", ec)) {
        if (error) *error = tr("lg.notml2") + cfg.tmlPath;
        return false;
    }
    std::wstring cmd = clientCommandLine(cfg, inst);
    std::vector<wchar_t> buf(cmd.begin(), cmd.end());
    buf.push_back(L'\0');
    STARTUPINFOW si = clientStartupInfo();
    PROCESS_INFORMATION pi{};
    auto vars = memoryEnvVars(loadMemorySettings(inst.dir));
    std::wstring envBlock = vars.empty() ? std::wstring() : makeEnvironmentBlock(currentEnvironment(), vars);
    DWORD flags = CREATE_NO_WINDOW | (envBlock.empty() ? 0 : CREATE_UNICODE_ENVIRONMENT);
    if (!CreateProcessW(nullptr, buf.data(), nullptr, nullptr, FALSE, flags, envBlock.empty() ? nullptr : envBlock.data(),
                        cfg.tmlPath.c_str(), &si, &pi)) {
        if (error) *error = tr("lg.openfail") + std::to_wstring(GetLastError()) + L").";
        return false;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}
