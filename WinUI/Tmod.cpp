#include "corepch.h"
#include "Tmod.h"

#include <bcrypt.h>
#include <fstream>
#include <vector>

// Cadena estilo .NET BinaryWriter: largo en 7 bits por byte + UTF-8.
static bool readDotNetString(std::istream& in, std::wstring& out) {
    uint32_t len = 0;
    int shift = 0;
    while (true) {
        int c = in.get();
        if (c == EOF || shift > 28) return false;
        len |= (uint32_t)(c & 0x7F) << shift;
        shift += 7;
        if ((c & 0x80) == 0) break;
    }
    if (len > 4096) return false;
    std::string bytes(len, '\0');
    if (len && !in.read(bytes.data(), len)) return false;
    out.clear();
    if (len == 0) return true;
    int n = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, bytes.data(), (int)len, nullptr, 0);
    if (n <= 0) return false;
    out.resize(n);
    MultiByteToWideChar(CP_UTF8, 0, bytes.data(), (int)len, out.data(), n);
    return true;
}

// Formato: "TMOD", version tML, hash (20), firma (256), largo de datos (int32), nombre, version.
std::optional<TmodInfo> readTmodHeader(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return std::nullopt;
    char magic[4];
    if (!in.read(magic, 4) || memcmp(magic, "TMOD", 4) != 0) return std::nullopt;
    TmodInfo info;
    if (!readDotNetString(in, info.tmlVersion)) return std::nullopt;
    in.seekg(20 + 256 + 4, std::ios::cur);
    if (!in) return std::nullopt;
    if (!readDotNetString(in, info.name) || !readDotNetString(in, info.version)) return std::nullopt;
    if (info.name.empty() || info.version.empty()) return std::nullopt;
    return info;
}

std::wstring sha256File(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return L"";
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_HASH_HANDLE hash = nullptr;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_SHA256_ALGORITHM, nullptr, 0) != 0) return L"";
    std::wstring result;
    if (BCryptCreateHash(alg, &hash, nullptr, 0, nullptr, 0, 0) == 0) {
        std::vector<char> buf(1 << 20);
        bool ok = true;
        while (in) {
            in.read(buf.data(), (std::streamsize)buf.size());
            auto got = in.gcount();
            if (got > 0 && BCryptHashData(hash, (PUCHAR)buf.data(), (ULONG)got, 0) != 0) {
                ok = false;
                break;
            }
        }
        UCHAR digest[32];
        if (ok && BCryptFinishHash(hash, digest, sizeof(digest), 0) == 0) {
            wchar_t hex[3];
            for (UCHAR b : digest) {
                swprintf(hex, 3, L"%02x", b);
                result += hex;
            }
        }
        BCryptDestroyHash(hash);
    }
    BCryptCloseAlgorithmProvider(alg, 0);
    return result;
}
