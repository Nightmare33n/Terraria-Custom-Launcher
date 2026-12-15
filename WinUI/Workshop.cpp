#include "corepch.h"
#include "Workshop.h"

#include <cwctype>

#include <algorithm>

#include <winhttp.h>

#include <set>

#include "Strings.h"

namespace {

void appendUtf8(std::string& out, uint32_t cp) {
    if (cp < 0x80) {
        out.push_back((char)cp);
    } else if (cp < 0x800) {
        out.push_back((char)(0xC0 | (cp >> 6)));
        out.push_back((char)(0x80 | (cp & 0x3F)));
    } else if (cp < 0x10000) {
        out.push_back((char)(0xE0 | (cp >> 12)));
        out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back((char)(0x80 | (cp & 0x3F)));
    } else {
        out.push_back((char)(0xF0 | (cp >> 18)));
        out.push_back((char)(0x80 | ((cp >> 12) & 0x3F)));
        out.push_back((char)(0x80 | ((cp >> 6) & 0x3F)));
        out.push_back((char)(0x80 | (cp & 0x3F)));
    }
}

bool hex4(const std::string& s, size_t at, uint32_t& v) {
    if (at + 4 > s.size()) return false;
    v = 0;
    for (size_t i = at; i < at + 4; i++) {
        char c = s[i];
        v <<= 4;
        if (c >= '0' && c <= '9') v |= c - '0';
        else if (c >= 'a' && c <= 'f') v |= c - 'a' + 10;
        else if (c >= 'A' && c <= 'F') v |= c - 'A' + 10;
        else return false;
    }
    return true;
}

// Quita un nivel de escapes JSON (\" \\ \/ \n \uXXXX...). El resultado queda en UTF-8.
std::string unescapeJson(const std::string& s) {
    std::string out;
    out.reserve(s.size());
    for (size_t i = 0; i < s.size(); i++) {
        char c = s[i];
        if (c != '\\' || i + 1 >= s.size()) {
            out.push_back(c);
            continue;
        }
        char e = s[++i];
        switch (e) {
            case 'n': out.push_back('\n'); break;
            case 't': out.push_back('\t'); break;
            case 'r': out.push_back('\r'); break;
            case 'b': out.push_back('\b'); break;
            case 'f': out.push_back('\f'); break;
            case 'u': {
                uint32_t cp;
                if (!hex4(s, i + 1, cp)) {
                    out += "\\u";
                    break;
                }
                i += 4;
                uint32_t lo;
                if (cp >= 0xD800 && cp < 0xDC00 && i + 6 < s.size() + 0 && s[i + 1] == '\\' && s[i + 2] == 'u' &&
                    hex4(s, i + 3, lo) && lo >= 0xDC00 && lo < 0xE000) {
                    cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
                    i += 6;
                }
                appendUtf8(out, cp);
                break;
            }
            default: out.push_back(e); break;  // \" \\ \/ y cualquier otro
        }
    }
    return out;
}

std::wstring fromUtf8(const std::string& s) {
    if (s.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
    return w;
}

// Cadena JSON que empieza en 'at' (justo despues de la comilla de apertura). nullopt si no termina.
std::optional<std::string> readString(const std::string& s, size_t at) {
    for (size_t i = at; i < s.size(); i++) {
        if (s[i] == '\\') {
            i++;
            continue;
        }
        if (s[i] == '"') return unescapeJson(s.substr(at, i - at));
    }
    return std::nullopt;
}

std::optional<std::string> stringField(const std::string& obj, const char* key) {
    std::string k = std::string("\"") + key + "\":\"";
    size_t at = obj.find(k);
    if (at == std::string::npos) return std::nullopt;
    return readString(obj, at + k.size());
}

std::optional<int64_t> numberField(const std::string& obj, const char* key) {
    std::string k = std::string("\"") + key + "\":";
    size_t at = obj.find(k);
    if (at == std::string::npos) return std::nullopt;
    size_t i = at + k.size();
    if (i < obj.size() && obj[i] == '"') i++;  // a veces vienen como texto
    int64_t v = 0;
    size_t start = i;
    while (i < obj.size() && obj[i] >= '0' && obj[i] <= '9' && i - start < 18) v = v * 10 + (obj[i++] - '0');
    if (i == start) return std::nullopt;
    return v;
}

bool allDigits(const std::string& s) {
    if (s.empty() || s.size() > 20) return false;
    for (char c : s)
        if (c < '0' || c > '9') return false;
    return true;
}

}  // namespace

std::vector<WorkshopItem> parseWorkshopSearch(const std::string& html) {
    const std::string escMarker = R"(\"publishedfileid\":\")";
    const std::string plainMarker = R"("publishedfileid":")";
    bool escaped = html.find(escMarker) != std::string::npos;
    const std::string& marker = escaped ? escMarker : plainMarker;

    std::vector<size_t> starts;
    for (size_t at = html.find(marker); at != std::string::npos; at = html.find(marker, at + marker.size()))
        starts.push_back(at);

    std::vector<WorkshopItem> items;
    std::set<std::string> seen;
    for (size_t i = 0; i < starts.size(); i++) {
        size_t end = i + 1 < starts.size() ? starts[i + 1] : std::min(html.size(), starts[i] + 64 * 1024);
        std::string seg = html.substr(starts[i], end - starts[i]);
        // El objeto queda como JSON normal: "publishedfileid":"123","title":"..."
        std::string obj = escaped ? unescapeJson(seg) : seg;
        auto id = stringField(obj, "publishedfileid");
        if (!id || !allDigits(*id) || seen.count(*id)) continue;
        auto app = numberField(obj, "consumer_appid");
        if (app && *app != 1281930) continue;
        auto title = stringField(obj, "title");
        if (!title) continue;
        seen.insert(*id);
        WorkshopItem it;
        it.id = fromUtf8(*id);
        it.title = fromUtf8(*title);
        it.previewUrl = fromUtf8(stringField(obj, "preview_url").value_or(""));
        it.description = fromUtf8(stringField(obj, "short_description").value_or(""));
        it.subscriptions = numberField(obj, "subscriptions").value_or(-1);
        items.push_back(std::move(it));
    }
    return items;
}

static std::wstring trimSpaces(const std::wstring& t) {
    size_t a = t.find_first_not_of(L" \t\r\n");
    if (a == std::wstring::npos) return L"";
    size_t b = t.find_last_not_of(L" \t\r\n");
    return t.substr(a, b - a + 1);
}

// Codifica para la URL (UTF-8, todo lo que no sea letra/numero/-_.~ va como %XX).
static std::wstring urlEncode(const std::wstring& text) {
    std::string utf8 = winrt::to_string(text);
    std::wstring enc;
    for (unsigned char c : utf8) {
        if (isalnum(c) || c == '-' || c == '_' || c == '.' || c == '~') {
            enc.push_back((wchar_t)c);
        } else {
            wchar_t buf[4];
            swprintf(buf, 4, L"%%%02X", c);
            enc += buf;
        }
    }
    return enc;
}

std::wstring workshopBrowsePath(const std::wstring& query) {
    std::wstring base = L"/workshop/browse/?appid=1281930";
    std::wstring t = trimSpaces(query);
    if (t.empty()) return base + L"&browsesort=trend&section=readytouseitems";
    return base + L"&searchtext=" + urlEncode(t) + L"&browsesort=textsearch&section=readytouseitems";
}

std::wstring splitCamelCase(const std::wstring& name) {
    std::wstring out;
    for (size_t i = 0; i < name.size(); i++) {
        wchar_t c = name[i];
        if (i > 0 && iswupper(c) && iswlower(name[i - 1])) out.push_back(L' ');
        out.push_back(c);
    }
    return out;
}

std::wstring normalizeModTitle(const std::wstring& title) {
    std::wstring out;
    for (wchar_t c : title)
        if (iswalnum(c)) out.push_back((wchar_t)towlower(c));
    return out;
}

std::optional<std::wstring> pickWorkshopMatch(const std::vector<WorkshopItem>& results, const std::wstring& displayName,
                                              const std::wstring& internalName) {
    std::vector<std::wstring> wanted;
    for (auto& n : {normalizeModTitle(displayName), normalizeModTitle(internalName)})
        if (!n.empty() && std::find(wanted.begin(), wanted.end(), n) == wanted.end()) wanted.push_back(n);
    // 1) titulo identico; 2) el titulo empieza con el nombre ("Shorter Respawn" -> "Shorter Respawn Time").
    for (auto& r : results)
        for (auto& w : wanted)
            if (normalizeModTitle(r.title) == w) return r.id;
    for (auto& r : results) {
        std::wstring t = normalizeModTitle(r.title);
        for (auto& w : wanted)
            if (w.size() >= 5 && t.size() > w.size() && t.compare(0, w.size(), w) == 0) return r.id;
    }
    return std::nullopt;
}

std::wstring workshopBrowsePath(const WorkshopQuery& q) {
    std::wstring path = L"/workshop/browse/?appid=1281930";
    std::wstring text = trimSpaces(q.text);
    if (!text.empty()) path += L"&searchtext=" + urlEncode(text);
    std::wstring sort = q.sort;
    if (sort != L"relevance" && sort != L"trend" && sort != L"totaluniquesubscribers" && sort != L"mostrecent" &&
        sort != L"lastupdated")
        sort = L"trend";
    if (sort == L"relevance") sort = text.empty() ? L"trend" : L"textsearch";  // relevancia necesita texto
    path += L"&browsesort=" + sort;
    if (sort == L"trend") path += L"&days=" + std::to_wstring(q.days);
    path += L"&section=readytouseitems";
    auto tag = [&](const std::wstring& t) {
        if (!t.empty()) path += L"&requiredtags%5B%5D=" + urlEncode(t);
    };
    tag(q.category);
    tag(q.side);
    if (q.only144) tag(L"1.4.4");
    if (q.page > 1) path += L"&p=" + std::to_wstring(q.page);
    return path;
}

static std::optional<std::vector<WorkshopItem>> fetchWorkshopPath(const std::wstring& path, std::wstring* error);

std::optional<std::vector<WorkshopItem>> fetchWorkshopSearch(const WorkshopQuery& q, std::wstring* error) {
    return fetchWorkshopPath(workshopBrowsePath(q), error);
}

std::optional<std::vector<WorkshopItem>> fetchWorkshopSearch(const std::wstring& query, std::wstring* error) {
    return fetchWorkshopPath(workshopBrowsePath(query), error);
}

static std::optional<std::vector<WorkshopItem>> fetchWorkshopPath(const std::wstring& path, std::wstring* error) {
    auto fail = [&](const std::wstring& e) -> std::optional<std::vector<WorkshopItem>> {
        if (error) *error = e;
        return std::nullopt;
    };
    // User-Agent generico; no se manda ningun dato del usuario.
    HINTERNET session = WinHttpOpen(L"TerrariaCustomLauncher", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                                    WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) return fail(tr("mods.err.net"));
    WinHttpSetTimeouts(session, 8000, 8000, 15000, 15000);
    HINTERNET conn = WinHttpConnect(session, L"steamcommunity.com", INTERNET_DEFAULT_HTTPS_PORT, 0);
    HINTERNET req = conn ? WinHttpOpenRequest(conn, L"GET", path.c_str(), nullptr, WINHTTP_NO_REFERER,
                                              WINHTTP_DEFAULT_ACCEPT_TYPES, WINHTTP_FLAG_SECURE)
                         : nullptr;
    DWORD status = 0;
    std::string body;
    if (req && WinHttpSendRequest(req, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
        WinHttpReceiveResponse(req, nullptr)) {
        DWORD size = sizeof(status);
        WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX,
                            &status, &size, WINHTTP_NO_HEADER_INDEX);
        DWORD avail = 0;
        while (WinHttpQueryDataAvailable(req, &avail) && avail > 0 && body.size() < (8u << 20)) {
            std::string chunk(avail, '\0');
            DWORD got = 0;
            if (!WinHttpReadData(req, chunk.data(), avail, &got) || got == 0) break;
            body.append(chunk.data(), got);
        }
    }
    if (req) WinHttpCloseHandle(req);
    if (conn) WinHttpCloseHandle(conn);
    WinHttpCloseHandle(session);
    if (status == 0) return fail(tr("mods.err.net"));
    if (status != 200) return fail(trf("mods.err.http", {std::to_wstring(status)}));
    auto items = parseWorkshopSearch(body);
    // Sin resultados y sin la marca de resultados: Steam cambio la pagina.
    if (items.empty() && body.find("results") == std::string::npos) return fail(tr("mods.err.page"));
    return items;
}
