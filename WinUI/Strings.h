#pragma once
// Textos de la interfaz en espanol, ingles y japones.

#include <initializer_list>
#include <string>
#include <vector>

enum class Lang { Es, En, Ja };

void setLanguage(Lang lang);
Lang currentLanguage();
Lang systemLanguage();                  // idioma de Windows si es es/ja, si no en
Lang languageFromCode(const std::wstring& code);  // "es" | "en" | "ja" | "" (= sistema)
std::wstring languageCode(Lang lang);

// Texto de la clave en el idioma actual. Si la clave no existe devuelve la clave (nunca falla).
const std::wstring& tr(const char* key);
// Igual, sustituyendo {0}, {1}...
std::wstring trf(const char* key, std::initializer_list<std::wstring> args);

std::vector<const char*> allKeys();
// Texto de una clave en un idioma concreto (para pruebas).
std::wstring trIn(const char* key, Lang lang);
