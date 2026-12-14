// winsock2.h antes que windows.h (si no, windows.h mete winsock.h viejo y chocan).
#define NOMINMAX
#include <winsock2.h>
#include <iphlpapi.h>

#include "corepch.h"
#include "Sharing.h"

#include <winhttp.h>

#include <algorithm>
#include <cwctype>

#include "Strings.h"

// ---------------------------------------------------------------- IP local

static std::wstring lower(std::wstring s) {
    for (auto& c : s) c = (wchar_t)towlower(c);
    return s;
}

// Hyper-V, VPN, VirtualBox, VMware...: suelen tener puerta de enlace pero no son tu red de casa.
static bool looksVirtual(const NetAdapter& a) {
    static const wchar_t* words[] = {L"virtual", L"hyper-v", L"vethernet", L"vmware", L"virtualbox", L"vpn",
                                     L"tap-", L"wireguard", L"tailscale", L"zerotier", L"hamachi",
                                     L"npcap", L"wsl", L"docker", L"loopback", L"bluetooth"};
    std::wstring n = lower(a.name);
    for (auto w : words)
        if (n.find(w) != std::wstring::npos) return true;
    // 53 = PROP_VIRTUAL, 131 = TUNNEL, 23 = PPP (VPN)
    return a.type == 53 || a.type == 131 || a.type == 23;
}

std::optional<std::wstring> bestLocalIpv4(const std::vector<NetAdapter>& adapters) {
    const NetAdapter* best = nullptr;
    int bestRank = 99;
    for (auto& a : adapters) {
        if (!a.up || a.isLoopback || !a.hasGateway || a.ipv4.empty()) continue;
        if (a.ipv4.rfind(L"169.254.", 0) == 0 || a.ipv4.rfind(L"127.", 0) == 0) continue;  // sin DHCP / loopback
        bool physical = a.type == 6 || a.type == 71;  // Ethernet, Wi-Fi
        int rank = looksVirtual(a) ? 2 : physical ? 0 : 1;
        if (rank < bestRank) {  // empate: el primero (orden de Windows)
            best = &a;
            bestRank = rank;
        }
    }
    if (!best) return std::nullopt;
    return best->ipv4;
}

std::vector<NetAdapter> listNetAdapters() {
    std::vector<NetAdapter> out;
    ULONG flags = GAA_FLAG_INCLUDE_GATEWAYS | GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_DNS_SERVER;
    ULONG size = 16 * 1024;
    std::vector<unsigned char> buf;
    ULONG rc = ERROR_BUFFER_OVERFLOW;
    for (int tries = 0; tries < 3 && rc == ERROR_BUFFER_OVERFLOW; tries++) {
        buf.resize(size);
        rc = GetAdaptersAddresses(AF_INET, flags, nullptr, (IP_ADAPTER_ADDRESSES*)buf.data(), &size);
    }
    if (rc != NO_ERROR) return out;
    for (auto* p = (IP_ADAPTER_ADDRESSES*)buf.data(); p; p = p->Next) {
        NetAdapter a;
        a.name = std::wstring(p->FriendlyName ? p->FriendlyName : L"") + L" " + (p->Description ? p->Description : L"");
        a.type = p->IfType;
        a.up = p->OperStatus == IfOperStatusUp;
        a.isLoopback = p->IfType == IF_TYPE_SOFTWARE_LOOPBACK;
        for (auto* g = p->FirstGatewayAddress; g && !a.hasGateway; g = g->Next)
            a.hasGateway = g->Address.lpSockaddr && g->Address.lpSockaddr->sa_family == AF_INET;
        for (auto* u = p->FirstUnicastAddress; u; u = u->Next) {
            if (!u->Address.lpSockaddr || u->Address.lpSockaddr->sa_family != AF_INET) continue;
            auto& b = ((sockaddr_in*)u->Address.lpSockaddr)->sin_addr.S_un.S_un_b;
            a.ipv4 = std::to_wstring(b.s_b1) + L"." + std::to_wstring(b.s_b2) + L"." + std::to_wstring(b.s_b3) + L"." +
                     std::to_wstring(b.s_b4);
            break;
        }
        out.push_back(a);
    }
    return out;
}

// ---------------------------------------------------------------- IP publica

static bool looksLikeIpv4(const std::string& s) {
    int dots = 0, digits = 0;
    for (char c : s) {
        if (c == '.') {
            if (digits == 0) return false;
            dots++;
            digits = 0;
        } else if (c >= '0' && c <= '9') {
            if (++digits > 3) return false;
        } else {
            return false;
        }
    }
    return dots == 3 && digits > 0;
}

std::optional<std::wstring> fetchPublicIp(std::wstring* error) {
    auto fail = [error] {
        if (error) *error = tr("share.noip");
        return std::nullopt;
    };
    // User-Agent generico; no se manda nada mas.
    HINTERNET session = WinHttpOpen(L"TerrariaCustomLauncher", WINHTTP_ACCESS_TYPE_AUTOMATIC_PROXY, WINHTTP_NO_PROXY_NAME,
                                    WINHTTP_NO_PROXY_BYPASS, 0);
    if (!session) return fail();
    WinHttpSetTimeouts(session, 5000, 5000, 10000, 10000);
    std::string body;
    DWORD status = 0;
    HINTERNET conn = WinHttpConnect(session, L"api.ipify.org", INTERNET_DEFAULT_HTTPS_PORT, 0);
    HINTERNET req = conn ? WinHttpOpenRequest(conn, L"GET", L"/", nullptr, WINHTTP_NO_REFERER, WINHTTP_DEFAULT_ACCEPT_TYPES,
                                              WINHTTP_FLAG_SECURE)
                         : nullptr;
    if (req && WinHttpSendRequest(req, WINHTTP_NO_ADDITIONAL_HEADERS, 0, WINHTTP_NO_REQUEST_DATA, 0, 0, 0) &&
        WinHttpReceiveResponse(req, nullptr)) {
        DWORD size = sizeof(status);
        WinHttpQueryHeaders(req, WINHTTP_QUERY_STATUS_CODE | WINHTTP_QUERY_FLAG_NUMBER, WINHTTP_HEADER_NAME_BY_INDEX, &status,
                            &size, WINHTTP_NO_HEADER_INDEX);
        DWORD avail = 0;
        while (WinHttpQueryDataAvailable(req, &avail) && avail > 0 && body.size() < 256) {
            std::string chunk(avail, '\0');
            DWORD got = 0;
            if (!WinHttpReadData(req, chunk.data(), avail, &got) || got == 0) break;
            body.append(chunk.data(), got);
        }
    }
    if (req) WinHttpCloseHandle(req);
    if (conn) WinHttpCloseHandle(conn);
    WinHttpCloseHandle(session);
    while (!body.empty() && (body.back() == '\n' || body.back() == '\r' || body.back() == ' ')) body.pop_back();
    if (status != 200 || !looksLikeIpv4(body)) return fail();
    return std::wstring(body.begin(), body.end());
}

// ---------------------------------------------------------------- texto para compartir

std::wstring buildShareText(const std::wstring& dnsName, const std::wstring& publicIp, int port,
                            const std::wstring& connection) {
    std::wstring host = !dnsName.empty() ? dnsName : publicIp;
    std::wstring text;
    if (!host.empty()) text = trf("share.join", {host + L":" + std::to_wstring(port)});
    if (connection == L"steam-friends" || connection == L"steam-private")
        text += (text.empty() ? L"" : L"\n") + tr("share.steamjoin");
    return text;
}

// ---------------------------------------------------------------- reiniciar

ServerOptions restartOptions(const ServerOptions& running) {
    ServerOptions o = running;
    o.createWorld = false;  // el mundo ya existe: volver a crearlo lo pisaria
    return o;
}
