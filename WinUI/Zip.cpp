#include "corepch.h"
#include "Zip.h"

#include <string>
#include <vector>

static fs::path tarExe() {
    wchar_t sys[MAX_PATH];
    GetSystemDirectoryW(sys, MAX_PATH);
    return fs::path(sys) / L"tar.exe";
}

static bool runHidden(std::wstring cmd, const fs::path& cwd) {
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    std::vector<wchar_t> buf(cmd.begin(), cmd.end());
    buf.push_back(L'\0');
    if (!CreateProcessW(nullptr, buf.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr,
                        cwd.empty() ? nullptr : cwd.c_str(), &si, &pi))
        return false;
    WaitForSingleObject(pi.hProcess, INFINITE);
    DWORD code = 1;
    GetExitCodeProcess(pi.hProcess, &code);
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return code == 0;
}

static std::wstring quote(const std::wstring& s) { return L"\"" + s + L"\""; }

// tar.exe recibe los argumentos en ANSI: rutas con caracteres no latinos llegan rotas.
// Por eso se trabaja con la carpeta como directorio actual y nombres temporales ASCII,
// y se mueve el resultado con la API de Windows (Unicode).
static std::wstring tempName(const wchar_t* prefix) {
    return std::wstring(prefix) + std::to_wstring(GetCurrentProcessId()) + L"-" + std::to_wstring(GetTickCount64()) + L".zip";
}

bool zipDirectory(const fs::path& dir, const fs::path& zip) {
    std::error_code ec;
    std::vector<std::wstring> entries;
    for (auto& e : fs::directory_iterator(dir, ec)) entries.push_back(e.path().filename().wstring());
    if (entries.empty()) return false;
    std::wstring tmp = tempName(L"__tmpack-");
    fs::path tmpPath = dir.parent_path() / tmp;
    // --format zip: la extension .tmpack no le dice a tar que es zip.
    std::wstring cmd = quote(tarExe().wstring()) + L" --format zip -c -f " + quote(L"..\\" + tmp);
    for (auto& e : entries) cmd += L" " + quote(e);
    bool ok = runHidden(cmd, dir) && fs::exists(tmpPath, ec);
    if (ok) {
        fs::remove(zip, ec);
        ok = MoveFileExW(tmpPath.c_str(), zip.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_COPY_ALLOWED) != 0;
    }
    fs::remove(tmpPath, ec);
    return ok && fs::exists(zip, ec);
}

bool unzipTo(const fs::path& zip, const fs::path& dir) {
    std::error_code ec;
    if (!fs::exists(zip, ec)) return false;
    fs::create_directories(dir, ec);
    std::wstring tmp = tempName(L"__in-");
    fs::path tmpPath = dir / tmp;
    if (!CopyFileW(zip.c_str(), tmpPath.c_str(), FALSE)) return false;
    bool ok = runHidden(quote(tarExe().wstring()) + L" -x -f " + quote(tmp), dir);
    fs::remove(tmpPath, ec);
    return ok;
}
