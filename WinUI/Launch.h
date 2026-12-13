#pragma once
// Abrir el juego (cliente tModLoader) dentro de una instancia.

#include <string>

#include "Core.h"
#include "Instances.h"

std::wstring clientCommandLine(const Config& cfg, const Instance& inst);
bool launchClient(const Config& cfg, const Instance& inst, std::wstring* error);
