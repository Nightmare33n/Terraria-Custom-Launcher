#include "corepch.h"
#include "ConsoleMirror.h"

#include <algorithm>

static bool endsWith(const std::wstring& s, const std::wstring& tail) {
    return s.size() >= tail.size() && s.compare(s.size() - tail.size(), tail.size(), tail) == 0;
}

static bool contains(const std::wstring& s, const std::wstring& part) { return s.find(part) != std::wstring::npos; }

static std::wstring lowerCopy(std::wstring s) {
    std::transform(s.begin(), s.end(), s.begin(), ::towlower);
    return s;
}

// Frases de entrada/salida de Terraria (consola del servidor en ingles; tambien espanol por si acaso).
static const wchar_t* kJoinTails[] = {L" has joined.", L" se ha unido.", L" se ha unido a la partida."};
static const wchar_t* kLeaveTails[] = {L" has left.", L" se ha ido.", L" ha abandonado la partida."};

LineKind classifyLine(const std::wstring& line) {
    if (line.empty()) return LineKind::Normal;
    // Chat primero: "<Nombre> mensaje" (un jugador puede escribir "X has joined." en el chat)
    if (line[0] == L'<') {
        size_t close = line.find(L"> ");
        if (close != std::wstring::npos && close > 1) return LineKind::Chat;
    }
    for (auto t : kJoinTails)
        if (endsWith(line, t) && line.size() > wcslen(t)) return LineKind::Join;
    for (auto t : kLeaveTails)
        if (endsWith(line, t) && line.size() > wcslen(t)) return LineKind::Leave;
    if (line == L"Server started" || line == L"Servidor iniciado") return LineKind::Started;
    std::wstring l = lowerCopy(line);
    if (contains(l, L"exception") || contains(l, L"error") || contains(l, L"fatal")) return LineKind::Error;
    if (l.rfind(L"warning", 0) == 0 || contains(l, L"warn]") || l.rfind(L"advertencia", 0) == 0) return LineKind::Warning;
    return LineKind::Normal;
}

std::optional<std::wstring> playerFromLine(const std::wstring& line, LineKind kind) {
    if (kind == LineKind::Join)
        for (auto t : kJoinTails)
            if (endsWith(line, t)) return line.substr(0, line.size() - wcslen(t));
    if (kind == LineKind::Leave)
        for (auto t : kLeaveTails)
            if (endsWith(line, t)) return line.substr(0, line.size() - wcslen(t));
    if (kind == LineKind::Chat) {
        size_t close = line.find(L"> ");
        if (close != std::wstring::npos) return line.substr(1, close - 1);
    }
    return std::nullopt;
}
