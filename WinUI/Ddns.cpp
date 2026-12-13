#include "corepch.h"
#include "Ddns.h"

#include <dpapi.h>
#include <wincrypt.h>
#include <winhttp.h>

#include <algorithm>
#include <vector>

#include "Strings.h"

std::optional<std::wstring> normalizeDuckDomain(const std::wstring& input) {
    // Solo se quitan los espacios de los extremos; uno en medio lo hace invalido.
    size_t a = input.find_first_not_of(L" \t\r\n"), b = input.find_last_not_of(L" \t\r\n");
    if (a == std::wstring::npos) return std::nullopt;
    std::wstring s;
    for (wchar_t c : input.substr(a, b - a + 1)) s.push_back((wchar_t)towlower(c));
    const std::wstring suffix = L".duckdns.org";
    if (s.size() > suffix.size() && s.compare(s.size() - suffix.size(), suffix.size(), suffix) == 0)
        s.resize(s.size() - suffix.size());
    if (s.empty() || s.size() > 63 || s.front() == L'-' || s.back() == L'-') return std::nullopt;
    for (wchar_t c : s)
        if (!((c >= L'a' && c <= L'z') || (c >= L'0' && c <= L'9') || c == L'-')) return std::nullopt;
    return s;
}

std::wstring duckUpdatePath(const std::wstring& domain, const std::wstring& token) {
    // Sin "ip": DuckDNS toma la IP publica desde la que llega la peticion.
    return L"/update?domains=" + domain + L"&token=" + token + L"&verbose=true";
}

DdnsResult parseDuckResponse(const std::string& body) {
    DdnsResult r;
    std::vector<std::string> lines;
    size_t start = 0;
    while (start <= body.size()) {
        size_t nl = body.find('\n', start);
        std::string line = body.substr(start, nl == std::string::npos ? std::string::npos : nl - start);
        if (!line.empty() && line.back() == '\r') line.pop_back();
        lines.push_back(line);
        if (nl == std::string::npos) break;
        start = nl + 1;
    }
    if (lines.empty() || lines[0] != "OK") {
        r.error = tr("ddns.err.ko");
        return r;
    }
    r.ok = true;
    if (lines.size() > 1) r.ip.assign(lines[1].begin(), lines[1].end());
    r.changed = lines.size() > 3 && lines[3] == "UPDATED";
    return r;
}

DdnsResult updateDuckDns(const std::wstring& domain, const std::wstring& token) {
    DdnsResult r;
    auto d = normalizeDuckDomain(domain);
    if (!d || token.empty()) {
        r.error = tr("ddns.err.config");
        return r;
    }
    // User-Agent generico: no se manda nada del usuario aparte del subdominio y su token.
    HINTERNET session = WinHttpOpen(L"TerrariaCustomLauncher", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                                    WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) {
        r.error = tr("ddns.err.net");
        return r;
    }
    WinHttpSetTimeouts(session, 5000, 5000, 10000, 10000);
    std::string body;
    DWORD status = 0;
    HINTERNET conn = WinHttpConnect(session, L"www.duckdns.org", INTERNET_DEFAULT_HTTPS_PORT, 0);
    HINTERNET req = conn ? WinHttpOpenRequest(conn, L"GET", duckUpdatePath(*d, token).c_str(), nullptr, WINHTTP_NO_REFERER,
                                              WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE)
                         : nullptr;
    if (req && WinHttpSendRequest(req, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
        WinHttpReceiveResponse(req, nullptr)) {
        DWORD size = sizeof(status);
        WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status,
                            &size, WINHTTP_NO_HEADER_INDEX);
        DWORD avail = 0;
        while (WinHttpQueryDataAvailable(req, &avail) && avail > 0 && body.size() < 4096) {
            std::string chunk(avail, '\0');
            DWORD got = 0;
            if (!WinHttpReadData(req, chunk.data(), avail, &got) || got == 0) break;
            body.append(chunk.data(), got);
        }
    }
    if (req) WinHttpCloseHandle(req);
    if (conn) WinHttpCloseHandle(conn);
    WinHttpCloseHandle(session);
    if (status != 200) {
        r.error = tr("ddns.err.net");
        return r;
    }
    return parseDuckResponse(body);
}

std::wstring protectSecret(const std::wstring& plain) {
    if (plain.empty()) return L"";
    DATA_BLOB in{(DWORD)(plain.size() * sizeof(wchar_t)), (BYTE*)plain.data()}, out{};
    if (!CryptProtectData(&in, L"TerrariaCustomLauncher", nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)) return L"";
    DWORD len = 0;
    CryptBinaryToStringW(out.pbData, out.cbData, CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, nullptr, &len);
    std::wstring b64(len, L'\0');
    CryptBinaryToStringW(out.pbData, out.cbData, CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF, b64.data(), &len);
    b64.resize(len);
    LocalFree(out.pbData);
    return b64;
}

std::wstring unprotectSecret(const std::wstring& stored) {
    if (stored.empty()) return L"";
    DWORD len = 0;
    if (!CryptStringToBinaryW(stored.c_str(), 0, CRYPT_STRING_BASE64, nullptr, &len, nullptr, nullptr) || len == 0) return L"";
    std::vector<BYTE> bin(len);
    if (!CryptStringToBinaryW(stored.c_str(), 0, CRYPT_STRING_BASE64, bin.data(), &len, nullptr, nullptr)) return L"";
    DATA_BLOB in{len, bin.data()}, out{};
    if (!CryptUnprotectData(&in, nullptr, nullptr, nullptr, nullptr, CRYPTPROTECT_UI_FORBIDDEN, &out)) return L"";
    std::wstring plain((wchar_t*)out.pbData, out.cbData / sizeof(wchar_t));
    SecureZeroMemory(out.pbData, out.cbData);
    LocalFree(out.pbData);
    return plain;
}
