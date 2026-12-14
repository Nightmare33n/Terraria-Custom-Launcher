#include "corepch.h"
#include "TmodArchive.h"

#include <cstring>
#include <fstream>
#include <sstream>

// ---------------------------------------------------------------- inflate (RFC 1951), al estilo de puff.c

namespace {

struct Bits {
    const uint8_t* p;
    size_t n;
    size_t pos = 0;
    uint32_t buf = 0;
    int cnt = 0;
    bool err = false;

    int bit() {
        if (!cnt) {
            if (pos >= n) {
                err = true;
                return 0;
            }
            buf = p[pos++];
            cnt = 8;
        }
        int b = buf & 1;
        buf >>= 1;
        cnt--;
        return b;
    }
    uint32_t bits(int k) {
        uint32_t v = 0;
        for (int i = 0; i < k; i++) v |= (uint32_t)bit() << i;
        return v;
    }
};

struct Huffman {
    uint16_t counts[16] = {};
    uint16_t symbols[320] = {};
};

// false si el codigo esta sobre-suscrito (datos invalidos).
bool buildHuffman(Huffman& h, const uint8_t* lengths, int n) {
    memset(h.counts, 0, sizeof(h.counts));
    for (int i = 0; i < n; i++) h.counts[lengths[i]]++;
    h.counts[0] = 0;
    int left = 1;
    for (int len = 1; len < 16; len++) {
        left <<= 1;
        left -= h.counts[len];
        if (left < 0) return false;
    }
    uint16_t offs[16] = {};
    for (int len = 1; len < 15; len++) offs[len + 1] = offs[len] + h.counts[len];
    for (int i = 0; i < n; i++)
        if (lengths[i]) h.symbols[offs[lengths[i]]++] = (uint16_t)i;
    return true;
}

int decodeSymbol(Bits& br, const Huffman& h) {
    int code = 0, first = 0, index = 0;
    for (int len = 1; len < 16; len++) {
        code |= br.bit();
        if (br.err) return -1;
        int count = h.counts[len];
        if (code - count < first) return h.symbols[index + (code - first)];
        index += count;
        first += count;
        first <<= 1;
        code <<= 1;
    }
    return -1;
}

const uint16_t kLenBase[29] = {3,  4,  5,  6,  7,  8,  9,  10, 11,  13,  15,  17,  19,  23, 27,
                               31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
const uint8_t kLenExtra[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
const uint16_t kDistBase[30] = {1,   2,   3,   4,   5,   7,    9,    13,   17,   25,   33,   49,   65,    97,    129,
                                193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
const uint8_t kDistExtra[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};

bool inflateCodes(Bits& br, std::string& out, const Huffman& lit, const Huffman& dist, size_t limit) {
    while (true) {
        int sym = decodeSymbol(br, lit);
        if (sym < 0) return false;
        if (sym < 256) {
            if (out.size() >= limit) return false;
            out.push_back((char)sym);
        } else if (sym == 256) {
            return true;
        } else {
            sym -= 257;
            if (sym >= 29) return false;
            size_t len = kLenBase[sym] + br.bits(kLenExtra[sym]);
            int ds = decodeSymbol(br, dist);
            if (ds < 0 || ds >= 30) return false;
            size_t d = kDistBase[ds] + br.bits(kDistExtra[ds]);
            if (br.err || d > out.size() || out.size() + len > limit) return false;
            size_t from = out.size() - d;
            for (size_t i = 0; i < len; i++) out.push_back(out[from + i]);
        }
    }
}

}  // namespace

bool inflateRaw(const uint8_t* data, size_t size, std::string& out, size_t expectedSize) {
    Bits br{data, size};
    // Sin tamano esperado: tope generoso para no inflar sin fin datos maliciosos.
    size_t limit = expectedSize ? expectedSize : 64u * 1024 * 1024;
    out.clear();
    int last = 0;
    do {
        last = br.bit();
        int type = (int)br.bits(2);
        if (br.err) return false;
        if (type == 0) {
            br.cnt = 0;  // al limite de byte
            if (br.pos + 4 > size) return false;
            uint32_t len = data[br.pos] | (data[br.pos + 1] << 8);
            uint32_t nlen = data[br.pos + 2] | (data[br.pos + 3] << 8);
            br.pos += 4;
            if ((len ^ 0xFFFF) != nlen || br.pos + len > size || out.size() + len > limit) return false;
            out.append((const char*)data + br.pos, len);
            br.pos += len;
        } else if (type == 1) {
            static Huffman fixedLit, fixedDist;
            static bool built = [] {
                uint8_t l[288];
                int i = 0;
                for (; i < 144; i++) l[i] = 8;
                for (; i < 256; i++) l[i] = 9;
                for (; i < 280; i++) l[i] = 7;
                for (; i < 288; i++) l[i] = 8;
                buildHuffman(fixedLit, l, 288);
                for (i = 0; i < 30; i++) l[i] = 5;
                buildHuffman(fixedDist, l, 30);
                return true;
            }();
            (void)built;
            if (!inflateCodes(br, out, fixedLit, fixedDist, limit)) return false;
        } else if (type == 2) {
            int nlen = (int)br.bits(5) + 257, ndist = (int)br.bits(5) + 1, ncode = (int)br.bits(4) + 4;
            if (br.err || nlen > 286 || ndist > 30) return false;
            static const uint8_t order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
            uint8_t lengths[320] = {};
            for (int i = 0; i < ncode; i++) lengths[order[i]] = (uint8_t)br.bits(3);
            Huffman lencode, litcode, distcode;
            if (br.err || !buildHuffman(lencode, lengths, 19)) return false;
            int idx = 0;
            while (idx < nlen + ndist) {
                int sym = decodeSymbol(br, lencode);
                if (sym < 0) return false;
                if (sym < 16) {
                    lengths[idx++] = (uint8_t)sym;
                    continue;
                }
                uint8_t val = 0;
                int rep;
                if (sym == 16) {
                    if (idx == 0) return false;
                    val = lengths[idx - 1];
                    rep = 3 + (int)br.bits(2);
                } else if (sym == 17) {
                    rep = 3 + (int)br.bits(3);
                } else {
                    rep = 11 + (int)br.bits(7);
                }
                if (br.err || idx + rep > nlen + ndist) return false;
                while (rep--) lengths[idx++] = val;
            }
            if (lengths[256] == 0) return false;
            if (!buildHuffman(litcode, lengths, nlen) || !buildHuffman(distcode, lengths + nlen, ndist)) return false;
            if (!inflateCodes(br, out, litcode, distcode, limit)) return false;
        } else {
            return false;
        }
    } while (!last);
    return !expectedSize || out.size() == expectedSize;
}

// ---------------------------------------------------------------- tabla de archivos

static bool readNetString(std::istream& in, std::string& out) {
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
    out.assign(len, '\0');
    return !len || (bool)in.read(out.data(), len);
}

static std::wstring fromUtf8(const std::string& s) {
    if (s.empty()) return L"";
    int n = MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), nullptr, 0);
    std::wstring w(n, L'\0');
    MultiByteToWideChar(CP_UTF8, 0, s.data(), (int)s.size(), w.data(), n);
    return w;
}

static uint32_t readU32(std::istream& in, bool& ok) {
    unsigned char b[4];
    if (!in.read((char*)b, 4)) {
        ok = false;
        return 0;
    }
    return b[0] | (b[1] << 8) | (b[2] << 16) | ((uint32_t)b[3] << 24);
}

std::optional<std::vector<TmodEntry>> readTmodEntries(const fs::path& file) {
    std::ifstream in(file, std::ios::binary);
    if (!in) return std::nullopt;
    std::error_code ec;
    uint64_t fileSize = fs::file_size(file, ec);
    if (ec) return std::nullopt;
    char magic[4];
    if (!in.read(magic, 4) || memcmp(magic, "TMOD", 4) != 0) return std::nullopt;
    std::string s;
    if (!readNetString(in, s)) return std::nullopt;  // version de tML
    in.seekg(20 + 256, std::ios::cur);               // hash + firma
    bool ok = true;
    readU32(in, ok);                                 // largo de los datos
    if (!ok || !readNetString(in, s) || !readNetString(in, s)) return std::nullopt;  // nombre, version
    uint32_t count = readU32(in, ok);
    if (!ok || count > 1000000) return std::nullopt;
    std::vector<TmodEntry> entries;
    entries.reserve(count);
    for (uint32_t i = 0; i < count; i++) {
        TmodEntry e;
        if (!readNetString(in, s)) return std::nullopt;
        e.path = fromUtf8(s);
        e.size = readU32(in, ok);
        e.compressedSize = readU32(in, ok);
        if (!ok || e.size > 0x7FFFFFFF || e.compressedSize > 0x7FFFFFFF) return std::nullopt;
        entries.push_back(std::move(e));
    }
    auto pos = in.tellg();
    if (pos < 0) return std::nullopt;
    uint64_t offset = (uint64_t)pos;
    for (auto& e : entries) {
        e.offset = offset;
        offset += e.compressedSize;
    }
    if (offset > fileSize) return std::nullopt;  // archivo cortado
    return entries;
}

std::optional<std::string> readTmodEntry(const fs::path& file, const std::wstring& path) {
    auto entries = readTmodEntries(file);
    if (!entries) return std::nullopt;
    for (auto& e : *entries) {
        if (e.path != path) continue;
        std::ifstream in(file, std::ios::binary);
        std::string raw(e.compressedSize, '\0');
        in.seekg((std::streamoff)e.offset);
        if (!in || (e.compressedSize && !in.read(raw.data(), e.compressedSize))) return std::nullopt;
        if (e.compressedSize == e.size) return raw;
        std::string out;
        if (!inflateRaw((const uint8_t*)raw.data(), raw.size(), out, e.size)) return std::nullopt;
        return out;
    }
    return std::nullopt;
}

// ---------------------------------------------------------------- nombre para mostrar

std::wstring stripChatTags(const std::wstring& s) {
    std::wstring out;
    size_t i = 0;
    while (i < s.size()) {
        if (s[i] == L'[') {
            size_t close = s.find(L']', i);
            size_t colon = s.find(L':', i);
            if (close != std::wstring::npos && colon != std::wstring::npos && colon < close && i + 1 < s.size()) {
                wchar_t kind = towlower(s[i + 1]);
                if (kind == L'c') {  // [c/RRGGBB:texto] -> texto
                    out += s.substr(colon + 1, close - colon - 1);
                    i = close + 1;
                    continue;
                }
                if (kind == L'i' || kind == L'g' || kind == L'n' || kind == L'a') {  // iconos: se quitan
                    i = close + 1;
                    continue;
                }
            }
        }
        out.push_back(s[i++]);
    }
    return out;
}

std::wstring displayNameFromInfo(const std::string& info) {
    static const std::string key = std::string(1, (char)11) + "displayName";
    size_t at = info.find(key);
    if (at == std::string::npos) return L"";
    std::string rest = info.substr(at + key.size());
    std::istringstream in(rest);
    std::string value;
    if (!readNetString(in, value)) return L"";
    return fromUtf8(value);
}

std::wstring tmodDisplayName(const fs::path& file) {
    auto info = readTmodEntry(file, L"Info");
    if (!info) return L"";
    std::wstring name = stripChatTags(displayNameFromInfo(*info));
    // espacios sobrantes en los bordes
    size_t a = name.find_first_not_of(L" \t"), b = name.find_last_not_of(L" \t");
    return a == std::wstring::npos ? L"" : name.substr(a, b - a + 1);
}

std::optional<fs::path> cachedModIcon(const fs::path& tmod, const std::wstring& key, const fs::path& cacheDir) {
    std::wstring safe;
    for (wchar_t c : key) safe.push_back(iswalnum(c) || c == L'-' || c == L'_' || c == L'.' ? c : L'_');
    fs::path file = cacheDir / (safe + L".png");
    std::error_code ec;
    if (fs::exists(file, ec) && fs::file_size(file, ec) > 8) return file;
    auto png = readTmodEntry(tmod, L"icon.png");
    if (!png || png->size() < 8 || png->compare(0, 8, "\x89PNG\r\n\x1a\n", 8) != 0) return std::nullopt;
    fs::create_directories(cacheDir, ec);
    // Escribir aparte y renombrar: otro hilo nunca ve un PNG a medias.
    fs::path tmp = file;
    tmp += L".tmp" + std::to_wstring(GetCurrentThreadId());
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        if (!out.write(png->data(), (std::streamsize)png->size())) return std::nullopt;
    }
    if (!MoveFileExW(tmp.c_str(), file.c_str(), MOVEFILE_REPLACE_EXISTING)) {
        fs::remove(tmp, ec);
        return fs::exists(file, ec) ? std::optional<fs::path>(file) : std::nullopt;
    }
    return file;
}
