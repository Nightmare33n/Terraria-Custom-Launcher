#pragma once
// Pruebas integradas: GestorServidorTerraria.exe --selftest <filtro> <salida.txt>

#include <filesystem>
#include <string>
#include <vector>

namespace fs = std::filesystem;

struct SelfTestCase {
    const char* name;
    void (*fn)();
};

std::vector<SelfTestCase>& selfTestRegistry();

struct SelfTestRegistrar {
    SelfTestRegistrar(const char* name, void (*fn)()) { selfTestRegistry().push_back({name, fn}); }
};

void selfTestFail(int line, const char* expr, const std::wstring& detail);

#define TEST(name)                                                    \
    static void test_##name();                                        \
    static SelfTestRegistrar registrar_##name(#name, &test_##name);   \
    static void test_##name()

#define CHECK(cond, detail)                                           \
    do {                                                              \
        if (!(cond)) selfTestFail(__LINE__, #cond, (detail));         \
    } while (0)

// Carpeta temporal limpia para un test.
fs::path selfTestTempDir(const std::wstring& name);

int runSelfTests(const std::wstring& filter, const fs::path& out);
