#pragma once
// DNS dinamico con DuckDNS: un nombre fijo que apunta a la IP publica actual.

#include <optional>
#include <string>

struct DdnsResult {
    bool ok = false;
    std::wstring ip;       // IP a la que apunta ahora
    bool changed = false;  // UPDATED (true) o NOCHANGE (false)
    std::wstring error;
};

// "Nightmare.duckdns.org" -> "nightmare". nullopt si no es un subdominio valido.
std::optional<std::wstring> normalizeDuckDomain(const std::wstring& input);
std::wstring duckUpdatePath(const std::wstring& domain, const std::wstring& token);  // /update?domains=...
DdnsResult parseDuckResponse(const std::string& body);
DdnsResult updateDuckDns(const std::wstring& domain, const std::wstring& token);

// Secretos cifrados para el usuario de Windows actual (DPAPI), en base64.
std::wstring protectSecret(const std::wstring& plain);
std::wstring unprotectSecret(const std::wstring& stored);
