#pragma once
// Lineas de la consola del servidor: tipo (entrada, salida, chat, error...) y nombre del jugador.

#include <optional>
#include <string>

enum class LineKind { Normal, Join, Leave, Chat, Error, Warning, Started, App };

LineKind classifyLine(const std::wstring& line);
// Para Join/Leave/Chat: el nombre del jugador.
std::optional<std::wstring> playerFromLine(const std::wstring& line, LineKind kind);
