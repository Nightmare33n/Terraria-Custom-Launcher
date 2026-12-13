#include "corepch.h"
#include "FileAssoc.h"

#include <algorithm>

static void setDefault(const std::wstring& key, const std::wstring& value) {
    HKEY h;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, key.c_str(), 0, nullptr, 0, KEY_SET_VALUE, nullptr, &h, nullptr) != ERROR_SUCCESS)
        return;
    RegSetValueExW(h, nullptr, 0, REG_SZ, (const BYTE*)value.c_str(), (DWORD)((value.size() + 1) * sizeof(wchar_t)));
    RegCloseKey(h);
}

void registerTmpackAssociation() {
    wchar_t exe[MAX_PATH];
    GetModuleFileNameW(nullptr, exe, MAX_PATH);
    const std::wstring prog = L"Software\\Classes\\TerrariaCustomLauncher.tmpack";
    setDefault(L"Software\\Classes\\.tmpack", L"TerrariaCustomLauncher.tmpack");
    setDefault(prog, L"Modpack de tModLoader");
    setDefault(prog + L"\\DefaultIcon", L"\"" + std::wstring(exe) + L"\",0");
    setDefault(prog + L"\\shell\\open\\command", L"\"" + std::wstring(exe) + L"\" \"%1\"");
    RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\Classes\\GestorServidorTerraria.tmpack");  // nombre de versiones anteriores
    SHChangeNotify(SHCNE_ASSOCCHANGED, SHCNF_IDLIST, nullptr, nullptr);
}

std::optional<fs::path> tmpackFromArgs(int argc, wchar_t** argv) {
    for (int i = 1; i < argc; i++) {
        fs::path p = argv[i];
        std::wstring ext = p.extension().wstring();
        std::transform(ext.begin(), ext.end(), ext.begin(), ::towlower);
        if (ext == L".tmpack") return p;
    }
    return std::nullopt;
}

bool forwardToRunningInstance(const std::optional<fs::path>& file) {
    // El mutex vive mientras viva este proceso: marca que la app ya esta abierta.
    static HANDLE mutex = CreateMutexW(nullptr, FALSE, L"Local\\TerrariaCustomLauncher");
    if (GetLastError() != ERROR_ALREADY_EXISTS) return false;
    HWND target = FindWindowW(L"WinUIDesktopWin32WindowClass", L"Terraria Custom Launcher");
    if (!target) return false;  // la otra copia aun no tiene ventana: seguir normal
    if (file) {
        std::wstring path = fs::absolute(*file).wstring();
        COPYDATASTRUCT cds{kCopyDataTmpack, (DWORD)((path.size() + 1) * sizeof(wchar_t)), (PVOID)path.c_str()};
        SendMessageW(target, WM_COPYDATA, 0, (LPARAM)&cds);
    }
    if (IsIconic(target)) ShowWindow(target, SW_RESTORE);
    SetForegroundWindow(target);
    (void)mutex;
    return true;
}
