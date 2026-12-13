#pragma once
// Doble clic en .tmpack y una sola ventana de la app.

#include <filesystem>
#include <optional>
#include <string>

namespace fs = std::filesystem;

constexpr ULONG_PTR kCopyDataTmpack = 0x544D5041;  // 'TMPA'

void registerTmpackAssociation();
// Primer argumento que sea un archivo .tmpack.
std::optional<fs::path> tmpackFromArgs(int argc, wchar_t** argv);
// Si la app ya esta abierta, le pasa el archivo y devuelve true (esta copia debe salir).
bool forwardToRunningInstance(const std::optional<fs::path>& file);
