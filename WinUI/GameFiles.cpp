#include "corepch.h"
#include "GameFiles.h"

#include <bcrypt.h>

#include <cstring>
#include <fstream>
#include <iterator>
#include <vector>

namespace {

std::vector<uint8_t> readAll(const fs::path& p, size_t maxBytes = SIZE_MAX) {
    std::ifstream f(p, std::ios::binary);
    std::vector<uint8_t> d;
    char buf[65536];
    while (d.size() < maxBytes) {
        f.read(buf, sizeof(buf));
        std::streamsize got = f.gcount();
        if (got <= 0) break;
        d.insert(d.end(), buf, buf + got);
    }
    if (d.size() > maxBytes) d.resize(maxBytes);
    return d;
}

// Lector estilo .NET BinaryReader (little-endian, cadenas con largo 7-bit + UTF-8).
class Reader {
public:
    explicit Reader(const std::vector<uint8_t>& d) : d_(d) {}
    bool ok() const { return ok_; }
    void seek(size_t p) { p_ = p <= d_.size() ? p : (ok_ = false, d_.size()); }
    void skip(size_t n) { need(n) ? (void)(p_ += n) : (void)0; }
    uint8_t u8() { return need(1) ? d_[p_++] : 0; }
    bool b() { return u8() != 0; }
    int16_t i16() { return (int16_t)raw<uint16_t>(); }
    int32_t i32() { return (int32_t)raw<uint32_t>(); }
    uint32_t u32() { return raw<uint32_t>(); }
    int64_t i64() { return (int64_t)raw<uint64_t>(); }
    double f64() { return raw<double>(); }
    Rgb rgb() {
        Rgb c;
        c.r = u8();
        c.g = u8();
        c.b = u8();
        return c;
    }
    std::wstring str() {
        uint32_t len = 0;
        for (int shift = 0; shift < 35; shift += 7) {
            uint8_t c = u8();
            len |= (uint32_t)(c & 0x7F) << shift;
            if (!(c & 0x80)) break;
        }
        if (len > 4096 || !need(len)) {
            ok_ = false;
            return L"";
        }
        std::string s((const char*)&d_[p_], len);
        p_ += len;
        if (s.empty()) return L"";
        int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
        std::wstring w(n, L'\0');
        MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
        return w;
    }
    // Metadatos de archivo de Terraria: "relogic" + tipo, revision, favorito.
    bool metadata() {
        if (!need(7) || memcmp(&d_[p_], "relogic", 7) != 0) return ok_ = false;
        p_ += 8;
        u32();
        skip(8);
        return ok_;
    }

private:
    template <typename T>
    T raw() {
        T v{};
        if (need(sizeof(T))) {
            memcpy(&v, &d_[p_], sizeof(T));
            p_ += sizeof(T);
        }
        return v;
    }
    bool need(size_t n) {
        if (p_ + n > d_.size()) ok_ = false;
        return ok_;
    }
    const std::vector<uint8_t>& d_;
    size_t p_ = 0;
    bool ok_ = true;
};

// Los .plr van cifrados con Rijndael/AES-128-CBC; clave y vector = "h3y_gUyZ" en UTF-16LE (fija en el juego).
std::optional<std::vector<uint8_t>> decryptPlayer(const std::vector<uint8_t>& enc) {
    if (enc.empty() || enc.size() % 16 != 0) return std::nullopt;
    const wchar_t* keyText = L"h3y_gUyZ";
    uint8_t key[16], iv[16];
    memcpy(key, keyText, 16);
    memcpy(iv, keyText, 16);
    BCRYPT_ALG_HANDLE alg = nullptr;
    BCRYPT_KEY_HANDLE hkey = nullptr;
    std::optional<std::vector<uint8_t>> result;
    if (BCryptOpenAlgorithmProvider(&alg, BCRYPT_AES_ALGORITHM, nullptr, 0) == 0 &&
        BCryptSetProperty(alg, BCRYPT_CHAINING_MODE, (PUCHAR)BCRYPT_CHAIN_MODE_CBC, sizeof(BCRYPT_CHAIN_MODE_CBC), 0) == 0 &&
        BCryptGenerateSymmetricKey(alg, &hkey, nullptr, 0, key, 16, 0) == 0) {
        std::vector<uint8_t> out(enc.size());
        ULONG got = 0;
        if (BCryptDecrypt(hkey, (PUCHAR)enc.data(), (ULONG)enc.size(), nullptr, iv, 16, out.data(), (ULONG)out.size(), &got,
                          BCRYPT_BLOCK_PADDING) == 0) {
            out.resize(got);
            result = std::move(out);
        }
    }
    if (hkey) BCryptDestroyKey(hkey);
    if (alg) BCryptCloseAlgorithmProvider(alg, 0);
    return result;
}

}  // namespace

std::optional<WorldInfo> readWorldInfo(const fs::path& wld) {
    auto data = readAll(wld, 1u << 20);  // la cabecera esta al principio: no hace falta leer los ~12 MB
    if (data.size() < 64) return std::nullopt;
    Reader r(data);
    int32_t ver = r.i32();
    if (ver < 140 || ver > 1000) return std::nullopt;  // anteriores a 1.3: no se soportan
    if (!r.metadata()) return std::nullopt;
    int16_t pointers = r.i16();
    if (pointers < 1 || pointers > 64) return std::nullopt;
    int32_t header = r.i32();
    r.seek((size_t)header);

    WorldInfo w;
    w.name = r.str();
    if (ver >= 179) {
        r.str();     // semilla
        r.skip(8);   // version del generador
    }
    if (ver >= 181) r.skip(16);  // GUID
    r.i32();                     // worldId
    r.skip(16);                  // bordes
    w.height = r.i32();
    w.width = r.i32();
    if (ver >= 209) w.gameMode = r.i32();
    else if (ver >= 112) w.gameMode = r.b() ? 1 : 0;
    if (ver >= 222) w.drunk = r.b();
    if (ver >= 227) w.forTheWorthy = r.b();
    if (ver >= 238) w.anniversary = r.b();
    if (ver >= 239) w.dontStarve = r.b();
    if (ver >= 241) w.notTheBees = r.b();
    if (ver >= 249) w.remix = r.b();
    if (ver >= 266) w.noTraps = r.b();
    if (ver >= 267) w.zenith = r.b();
    if (ver >= 141) r.skip(8);  // fecha de creacion
    r.u8();                     // luna
    r.skip(4 * 3 + 4 * 4 + 4 * 3 + 4 * 4 + 4 * 3);  // arboles, fondos de cueva, hielo/jungla/infierno
    r.skip(4 * 2);                                  // aparicion
    r.f64();                                        // superficie
    r.f64();                                        // capa de roca
    r.f64();                                        // hora
    r.b();                                          // de dia
    r.i32();                                        // fase lunar
    r.b();                                          // luna de sangre
    r.b();                                          // eclipse
    r.skip(4 * 2);                                  // mazmorra
    w.crimson = r.b();
    r.skip(11 + 3 + 4 + 2);  // jefes, NPC rescatados, eventos, orbes y meteorito
    r.u8();                  // orbes rotos
    r.i32();                 // altares
    w.hardMode = r.b();
    if (!r.ok() || w.name.empty() || w.gameMode < 0 || w.gameMode > 3) return std::nullopt;
    return w;
}

std::optional<PlayerInfo> readPlayerInfo(const fs::path& plr) {
    auto enc = readAll(plr);
    auto data = decryptPlayer(enc);
    if (!data || data->size() < 32) return std::nullopt;
    Reader r(*data);
    int32_t ver = r.i32();
    if (ver < 107 || ver > 1000) return std::nullopt;
    if (ver >= 135 && !r.metadata()) return std::nullopt;
    PlayerInfo p;
    p.name = r.str();
    p.difficulty = r.u8();
    if (ver >= 138) p.playTimeTicks = r.i64();
    p.hair = r.i32();
    if (ver >= 82) r.u8();         // tinte de pelo
    if (ver >= 124) r.skip(2);     // accesorios ocultos
    else if (ver >= 83) r.skip(1);
    if (ver >= 119) r.u8();        // ocultar varios
    p.skinVariant = r.u8();
    r.i32();                       // vida actual
    p.lifeMax = r.i32();
    r.i32();                       // mana actual
    p.manaMax = r.i32();
    if (ver >= 125) r.b();         // ranura extra
    if (ver >= 229) {
        r.b();                     // antorchas de bioma desbloqueadas
        r.b();                     // usandolas
        if (ver >= 256) r.b();     // pan artesanal
        if (ver >= 260) r.skip(6); // consumibles permanentes
    }
    if (ver >= 182) r.b();         // evento del Ejercito del Antiguo
    if (ver >= 128) r.i32();       // impuestos
    if (ver >= 254) {
        r.i32();                   // muertes PvE
        r.i32();                   // muertes PvP
    }
    p.hairColor = r.rgb();
    p.skinColor = r.rgb();
    p.eyeColor = r.rgb();
    p.shirtColor = r.rgb();
    p.underShirtColor = r.rgb();
    p.pantsColor = r.rgb();
    p.shoeColor = r.rgb();
    if (!r.ok() || p.name.empty() || p.difficulty > 3) return std::nullopt;
    return p;
}
