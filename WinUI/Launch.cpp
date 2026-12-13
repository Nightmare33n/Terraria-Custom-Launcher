#include "corepch.h"
#include "Launch.h"

std::wstring clientCommandLine(const Config& cfg, const Instance& inst) {
    fs::path dotnet = fs::path(cfg.tmlPath) / L"dotnet" / L"dotnet.exe";
    return L"\"" + dotnet.wstring() + L"\" tModLoader.dll -tmlsavedirectory \"" + inst.dir.wstring() +
           L"\" -steamworkshopfolder none";
}

bool launchClient(const Config& cfg, const Instance& inst, std::wstring* error) {
    std::error_code ec;
    if (!fs::exists(fs::path(cfg.tmlPath) / L"tModLoader.dll", ec)) {
        if (error) *error = L"No encontre tModLoader en " + cfg.tmlPath;
        return false;
    }
    std::wstring cmd = clientCommandLine(cfg, inst);
    std::vector<wchar_t> buf(cmd.begin(), cmd.end());
    buf.push_back(L'\0');
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    si.dwFlags = STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;  // la consola de dotnet; la ventana del juego se abre aparte
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, buf.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr,
                        cfg.tmlPath.c_str(), &si, &pi)) {
        if (error) *error = L"No pude abrir tModLoader (error " + std::to_wstring(GetLastError()) + L").";
        return false;
    }
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}
