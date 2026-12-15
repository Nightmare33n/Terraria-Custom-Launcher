#pragma once
// Abrir el juego (cliente tModLoader) dentro de una instancia.

#include <string>

#include "Core.h"
#include "Instances.h"

std::wstring clientCommandLine(const Config& cfg, const Instance& inst);
bool launchClient(const Config& cfg, const Instance& inst, std::wstring* error);
// Tu tModLoader normal (Mods + Workshop), abierto directo con su dotnet: funciona aunque Steam
// marque tModLoader como "en ejecucion" porque el servidor (modo lobby) usa tu cuenta.
std::wstring mainClientCommandLine(const Config& cfg);
// STARTUPINFO para abrir el juego. Sin STARTF_USESHOWWINDOW: Windows aplica ese modo a la PRIMERA
// ventana del proceso, que es la del juego (con SW_HIDE el juego quedaba invisible).
STARTUPINFOW clientStartupInfo();
bool launchMainClient(const Config& cfg, std::wstring* error);
