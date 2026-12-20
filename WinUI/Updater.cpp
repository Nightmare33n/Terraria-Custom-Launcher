#include "corepch.h"
#include "Strings.h"
#include "Updater.h"

#include <urlmon.h>
#include <winhttp.h>

#include <fstream>
#include <iterator>

#include "ModResolver.h"  // compareVersions
#include "Tmod.h"         // sha256File
#include "Zip.h"

using namespace winrt::Windows::Data::Json;

static std::wstring stripV(std::wstring v) {
    if (!v.empty() && (v[0] == L'v' || v[0] == L'V')) v.erase(0, 1);
    return v;
}

static bool endsWith(const std::wstring& s, const std::wstring& tail) {
    return s.size() >= tail.size() && s.compare(s.size() - tail.size(), tail.size(), tail) == 0;
}

std::optional<ReleaseInfo> parseLatestRelease(const std::wstring& json) {
    JsonObject o;
    if (!JsonObject::TryParse(json, o)) return std::nullopt;
    try {
        ReleaseInfo r;
        r.version = stripV(std::wstring(o.GetNamedString(L"tag_name", L"")));
        r.notes = std::wstring(o.GetNamedString(L"body", L""));
        if (r.version.empty() || !o.HasKey(L"assets")) return std::nullopt;
        for (auto const& v : o.GetNamedArray(L"assets")) {
            if (v.ValueType() != JsonValueType::Object) continue;
            auto a = v.GetObject();
            std::wstring name(a.GetNamedString(L"name", L""));
            std::wstring url(a.GetNamedString(L"browser_download_url", L""));
            if (endsWith(name, L".zip.sha256")) r.shaUrl = url;
            else if (endsWith(name, L".zip")) r.zipUrl = url;
        }
        if (r.zipUrl.empty() || r.shaUrl.empty()) return std::nullopt;
        return r;
    } catch (...) {
        return std::nullopt;
    }
}

bool isNewer(const std::wstring& remote, const std::wstring& local) {
    return compareVersions(stripV(remote), stripV(local)) > 0;
}

std::optional<ReleaseInfo> releaseFromTagUrl(const std::wstring& location) {
    const std::wstring prefix = std::wstring(L"https://github.com/") + kRepo + L"/releases/tag/v";
    if (location.size() <= prefix.size() || location.compare(0, prefix.size(), prefix) != 0) return std::nullopt;
    std::wstring version = location.substr(prefix.size());
    for (wchar_t c : version)
        if (!(c >= L'0' && c <= L'9') && c != L'.') return std::nullopt;
    if (version.front() == L'.' || version.back() == L'.' || version.find(L"..") != std::wstring::npos) return std::nullopt;
    ReleaseInfo r;
    r.version = version;
    r.zipUrl = std::wstring(L"https://github.com/") + kRepo + L"/releases/download/v" + version + L"/TerrariaCustomLauncher-v" +
               version + L"-win-x64.zip";
    r.shaUrl = r.zipUrl + L".sha256";
    return r;
}

namespace {
struct HttpResult {
    DWORD status = 0;
    std::string body;
    std::wstring location;
};

// GET https://host/path. Sin seguir redirecciones si noRedirect (para leer Location).
HttpResult httpsGet(const wchar_t* host, const std::wstring& path, const wchar_t* headers, bool noRedirect) {
    HttpResult res;
    // User-Agent generico (GitHub exige uno); no se manda ningun dato del usuario.
    HINTERNET session = WinHttpOpen(L"TerrariaCustomLauncher", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                                    WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) return res;
    WinHttpSetTimeouts(session, 5000, 5000, 10000, 10000);
    HINTERNET conn = WinHttpConnect(session, host, INTERNET_DEFAULT_HTTPS_PORT, 0);
    HINTERNET req = conn ? WinHttpOpenRequest(conn, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                              WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE)
                         : nullptr;
    if (req && noRedirect) {
        DWORD policy = WINHTTP_OPTION_REDIRECT_POLICY_NEVER;
        WinHttpSetOption(req, WINHTTP_OPTION_REDIRECT_POLICY, &policy, sizeof(policy));
    }
    if (req && WinHttpSendRequest(req, headers ? headers : WINHTTP_NO_ADDITIONAL_HEADERS, headers ? (DWORD)-1L : 0,
                                  WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
        WinHttpReceiveResponse(req, nullptr)) {
        DWORD size = sizeof(res.status);
        WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                            &res.status, &size, WINHTTP_NO_HEADER_INDEX);
        DWORD len = 0;
        WinHttpQueryHeaders(req, WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX, WINHTTP_NO_OUTPUT_BUFFER, &len,
                            WINHTTP_NO_HEADER_INDEX);
        if (len > 0 && len < 8192) {
            std::wstring loc(len / sizeof(wchar_t), L'\0');
            if (WinHttpQueryHeaders(req, WINHTTP_QUERY_LOCATION, WINHTTP_HEADER_NAME_BY_INDEX, loc.data(), &len,
                                    WINHTTP_NO_HEADER_INDEX))
                res.location.assign(loc.c_str());
        }
        DWORD avail = 0;
        while (!noRedirect && WinHttpQueryDataAvailable(req, &avail) && avail > 0 && res.body.size() < (4u << 20)) {
            std::string chunk(avail, '\0');
            DWORD got = 0;
            if (!WinHttpReadData(req, chunk.data(), avail, &got) || got == 0) break;
            res.body.append(chunk.data(), got);
        }
    }
    if (req) WinHttpCloseHandle(req);
    if (conn) WinHttpCloseHandle(conn);
    WinHttpCloseHandle(session);
    return res;
}
}  // namespace

std::optional<ReleaseInfo> fetchLatestRelease(std::wstring* error) {
    auto fail = [&](const std::wstring& e) -> std::optional<ReleaseInfo> {
        if (error) *error = e;
        return std::nullopt;
    };
    auto api = httpsGet(L"api.github.com", std::wstring(L"/repos/") + kRepo + L"/releases/latest",
                        L"Accept: application/vnd.github+json\r\n", false);
    if (api.status == 404) return fail(tr("lg.noreleases"));
    if (api.status == 200) {
        auto r = parseLatestRelease(std::wstring(winrt::to_hstring(api.body)));
        if (!r) return fail(tr("lg.nowinpkg"));
        return r;
    }
    // La API fallo (p. ej. 403 por el limite de 60 consultas/hora por IP): la pagina publica
    // de la ultima release no tiene ese limite y redirige a .../releases/tag/vX.
    std::wstring webErr;
    if (auto r = fetchLatestReleaseFromWeb(&webErr)) return r;
    if (!webErr.empty() && webErr == tr("lg.noreleases")) return fail(webErr);
    if (api.status == 403 || api.status == 429) return fail(tr("lg.ratelimit"));
    return fail(tr("lg.githubfail"));
}

std::optional<ReleaseInfo> fetchLatestReleaseFromWeb(std::wstring* error) {
    auto web = httpsGet(L"github.com", std::wstring(L"/") + kRepo + L"/releases/latest", nullptr, true);
    if (web.status >= 300 && web.status < 400) {
        if (auto r = releaseFromTagUrl(web.location)) return r;
        if (error) *error = tr("lg.noreleases");
        return std::nullopt;
    }
    if (error) *error = tr("lg.githubfail");
    return std::nullopt;
}

static fs::path updateTempRoot() {
    wchar_t tmp[MAX_PATH];
    GetTempPathW(MAX_PATH, tmp);
    return fs::path(tmp) / L"TerrariaCustomLauncher";
}

bool downloadAndStage(const ReleaseInfo& rel, fs::path& stagingDir, Progress progress, std::wstring* error) {
    auto report = [&](double f, const std::wstring& d) {
        if (progress) progress(f, d);
    };
    std::error_code ec;
    // Carpeta nueva y propia: es lo unico que se borra si algo falla.
    fs::path base = updateTempRoot() / (L"update-" + std::to_wstring(GetTickCount64()));
    fs::create_directories(base, ec);
    auto fail = [&](const std::wstring& e) {
        fs::remove_all(base, ec);
        stagingDir.clear();
        if (error) *error = e;
        return false;
    };
    fs::path zip = base / L"paquete.zip", sha = base / L"paquete.zip.sha256";
    report(0.05, tr("lg.downloadingv") + rel.version + L"...");
    if (FAILED(URLDownloadToFileW(nullptr, rel.zipUrl.c_str(), zip.c_str(), 0, nullptr))) return fail(tr("lg.dlupdfail"));
    if (FAILED(URLDownloadToFileW(nullptr, rel.shaUrl.c_str(), sha.c_str(), 0, nullptr))) return fail(tr("lg.dlshafail"));
    report(0.7, tr("lg.verifying"));
    std::ifstream f(sha, std::ios::binary);
    std::string text((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    f.close();
    std::wstring expected;
    for (char c : text) {
        if (isxdigit((unsigned char)c)) expected.push_back((wchar_t)tolower((unsigned char)c));
        else if (!expected.empty()) break;
    }
    if (expected.size() != 64 || sha256File(zip) != expected)
        return fail(tr("lg.badsig"));
    report(0.85, tr("lg.unzipping"));
    if (!unzipTo(zip, base / L"staging")) return fail(tr("lg.unzipupdfail"));
    stagingDir = base / L"staging";
    report(1.0, tr("lg.readyinstall"));
    return true;
}

bool looksLikeAppDir(const fs::path& dir) {
    std::error_code ec;
    return !dir.empty() && (fs::exists(dir / L"TerrariaCustomLauncher.exe", ec) || fs::exists(dir / L"GestorServidorTerraria.exe", ec));
}

static std::wstring psQuote(const fs::path& p) {
    std::wstring s = p.wstring(), out = L"'";
    for (wchar_t c : s) out += c == L'\'' ? std::wstring(L"''") : std::wstring(1, c);
    return out + L"'";
}

fs::path writeApplyScript(const fs::path& staging, const fs::path& appDir, unsigned long pid, const fs::path& relaunch) {
    std::error_code ec;
    fs::path dir = updateTempRoot();
    fs::create_directories(dir, ec);
    fs::path script = dir / (L"aplicar-" + std::to_wstring(GetTickCount64()) + L".ps1");
    fs::path logFile = script;
    logFile.replace_extension(L".log");
    std::wstring body =
        L"$staging = " + psQuote(staging) + L"\r\n"
        L"$app = " + psQuote(appDir) + L"\r\n"
        L"$relaunch = " + psQuote(relaunch) + L"\r\n"
        L"$log = " + psQuote(logFile) + L"\r\n"
        L"function L($m) { try { Add-Content -LiteralPath $log -Value ((Get-Date -Format s) + ' ' + $m) } catch {} }\r\n"
        L"L 'inicio'\r\n"
        L"try { Wait-Process -Id " + std::to_wstring(pid) + L" -Timeout 30 -ErrorAction SilentlyContinue } catch {}\r\n"
        // Solo escribe en la carpeta de la app (debe contener su exe).
        L"if (-not (Test-Path -LiteralPath (Join-Path $app 'TerrariaCustomLauncher.exe')) -and "
        L"-not (Test-Path -LiteralPath (Join-Path $app 'GestorServidorTerraria.exe'))) { L 'no es la carpeta de la app'; exit 2 }\r\n"
        // Copias de la app que sigan vivas (colgadas sin ventana) bloquean sus archivos: se cierran.
        // Solo procesos cuyo exe esta dentro de la carpeta de la app.
        L"$appFull = [IO.Path]::GetFullPath($app).TrimEnd('\\') + '\\'\r\n"
        L"Get-Process -ErrorAction SilentlyContinue | Where-Object { $_.Path -and $_.Path.StartsWith($appFull, [StringComparison]::OrdinalIgnoreCase) } | "
        L"ForEach-Object { L ('cerrando copia vieja ' + $_.Id); try { Stop-Process -Id $_.Id -Force -ErrorAction Stop; $_.WaitForExit(10000) | Out-Null } catch { L $_.Exception.Message } }\r\n"
        L"$ok = $false\r\n"
        L"for ($i = 0; $i -lt 40; $i++) {\r\n"
        L"  try { Copy-Item -Path (Join-Path $staging '*') -Destination $app -Recurse -Force -ErrorAction Stop; $ok = $true; break }\r\n"
        L"  catch { if ($i -eq 0 -or $i -eq 39) { L $_.Exception.Message }; Start-Sleep -Milliseconds 500 }\r\n"
        L"}\r\n"
        L"L ('copiado: ' + $ok)\r\n"
        // Limpieza: solo la carpeta descargada (update-<numero>\\staging), nunca otra cosa.
        L"if ($ok) { $dl = Split-Path -Parent $staging; if ((Split-Path -Leaf $staging) -eq 'staging' -and (Split-Path -Leaf $dl) -match '^update-[0-9]+$') "
        L"{ Remove-Item -LiteralPath $dl -Recurse -Force -ErrorAction SilentlyContinue } }\r\n"
        L"if ($relaunch -ne '') { Start-Process -FilePath $relaunch }\r\n";
    std::string u = "\xEF\xBB\xBF" + winrt::to_string(body);  // con BOM: PowerShell 5 lee bien rutas con acentos
    std::ofstream out(script, std::ios::binary | std::ios::trunc);
    out.write(u.data(), (std::streamsize)u.size());
    return script;
}

bool launchApplyScript(const fs::path& script) {
    wchar_t sys[MAX_PATH];
    GetSystemDirectoryW(sys, MAX_PATH);
    std::wstring cmd = L"\"" + (fs::path(sys) / L"WindowsPowerShell" / L"v1.0" / L"powershell.exe").wstring() +
                       L"\" -NoProfile -ExecutionPolicy Bypass -WindowStyle Hidden -File \"" + script.wstring() + L"\"";
    std::vector<wchar_t> buf(cmd.begin(), cmd.end());
    buf.push_back(L'\0');
    STARTUPINFOW si{};
    si.cb = sizeof(si);
    PROCESS_INFORMATION pi{};
    if (!CreateProcessW(nullptr, buf.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW | CREATE_BREAKAWAY_FROM_JOB, nullptr, nullptr, &si, &pi) &&
        !CreateProcessW(nullptr, buf.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi))
        return false;
    CloseHandle(pi.hThread);
    CloseHandle(pi.hProcess);
    return true;
}
