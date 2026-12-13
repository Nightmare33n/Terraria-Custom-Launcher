#include "corepch.h"
#include "Strings.h"

#include <unordered_map>

#include "StringTable.inl"  // kStrings[]: { clave, es, en, ja }

namespace {

struct Entry {
    std::wstring text[3];
};

const std::unordered_map<std::string, Entry>& table() {
    static const std::unordered_map<std::string, Entry> map = [] {
        std::unordered_map<std::string, Entry> m;
        for (auto& s : kStrings) m[s.key] = Entry{{s.es, s.en, s.ja}};
        return m;
    }();
    return map;
}

Lang g_lang = systemLanguage();

}  // namespace

void setLanguage(Lang lang) { g_lang = lang; }
Lang currentLanguage() { return g_lang; }

Lang systemLanguage() {
    switch (PRIMARYLANGID(GetUserDefaultUILanguage())) {
        case LANG_SPANISH: return Lang::Es;
        case LANG_JAPANESE: return Lang::Ja;
        default: return Lang::En;
    }
}

Lang languageFromCode(const std::wstring& code) {
    if (code == L"es") return Lang::Es;
    if (code == L"en") return Lang::En;
    if (code == L"ja") return Lang::Ja;
    return systemLanguage();
}

std::wstring languageCode(Lang lang) {
    switch (lang) {
        case Lang::Es: return L"es";
        case Lang::Ja: return L"ja";
        default: return L"en";
    }
}

const std::wstring& tr(const char* key) {
    auto& t = table();
    auto it = t.find(key);
    if (it != t.end()) return it->second.text[(int)g_lang];
    // Clave desconocida: se devuelve la clave misma (se ve en pantalla y se nota el error, sin romper nada).
    static thread_local std::unordered_map<std::string, std::wstring> missing;
    auto& w = missing[key];
    if (w.empty()) w.assign(key, key + strlen(key));
    return w;
}

std::wstring trf(const char* key, std::initializer_list<std::wstring> args) {
    std::wstring s = tr(key);
    int i = 0;
    for (auto& a : args) {
        std::wstring tag = L"{" + std::to_wstring(i++) + L"}";
        for (size_t pos = s.find(tag); pos != std::wstring::npos; pos = s.find(tag, pos + a.size())) s.replace(pos, tag.size(), a);
    }
    return s;
}

std::vector<const char*> allKeys() {
    std::vector<const char*> keys;
    for (auto& s : kStrings) keys.push_back(s.key);
    return keys;
}

std::wstring trIn(const char* key, Lang lang) {
    auto& t = table();
    auto it = t.find(key);
    return it == t.end() ? std::wstring() : it->second.text[(int)lang];
}
