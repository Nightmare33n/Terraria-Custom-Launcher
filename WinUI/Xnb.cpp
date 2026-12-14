#include "corepch.h"
#include "Xnb.h"
#include "SteamLocate.h"

#include <wincodec.h>

#include <algorithm>
#include <cstring>
#include <fstream>
#include <iterator>

#include "Core.h"

// ============================================================================================
// Descompresor LZX de XNA (ventana de 64 KB). Basado en el formato LZX documentado por
// Microsoft y en la estructura de bloques que usa XNA para los archivos .xnb.
// ============================================================================================
namespace {

constexpr int kWindowBits = 16;
constexpr uint32_t kWindowSize = 1u << kWindowBits;
constexpr int kPositionSlots = 32;  // para ventana de 64 KB
constexpr int kMainElements = 256 + kPositionSlots * 8;
constexpr int kNumChars = 256;
constexpr int kPretreeSymbols = 20;
constexpr int kLengthSymbols = 249;
constexpr int kAlignedSymbols = 8;
constexpr int kMinMatch = 2;

enum BlockType { kVerbatim = 1, kAligned = 2, kUncompressed = 3 };

// Huffman canonico (codigos MSB primero, asignados por longitud y luego por simbolo).
struct Huffman {
    int count[17] = {};
    int offset[18] = {};
    std::vector<uint16_t> sorted;
    bool build(const uint8_t* lens, int n) {
        std::fill(std::begin(count), std::end(count), 0);
        for (int i = 0; i < n; i++)
            if (lens[i] > 16) return false;
            else count[lens[i]]++;
        count[0] = 0;
        offset[1] = 0;
        for (int l = 1; l <= 16; l++) offset[l + 1] = offset[l] + count[l];
        sorted.assign(offset[17], 0);
        int pos[18];
        std::copy(std::begin(offset), std::end(offset), pos);
        for (int i = 0; i < n; i++)
            if (lens[i]) sorted[pos[lens[i]]++] = (uint16_t)i;
        return true;
    }
};

class BitReader {
public:
    BitReader(const uint8_t* data, size_t size) : p_(data), end_(data + size) {}
    void ensure(int bits) {
        while (left_ < bits) {
            uint32_t lo = p_ < end_ ? *p_++ : 0;
            uint32_t hi = p_ < end_ ? *p_++ : 0;
            buf_ |= ((hi << 8) | lo) << (32 - 16 - left_);
            left_ += 16;
        }
    }
    uint32_t peek(int bits) const { return bits ? buf_ >> (32 - bits) : 0; }
    void remove(int bits) {
        buf_ = bits == 32 ? 0 : buf_ << bits;
        left_ -= bits;
    }
    uint32_t read(int bits) {
        if (bits == 0) return 0;
        if (bits > 16) {
            uint32_t hi = read(bits - 16);
            return (hi << 16) | read(16);
        }
        ensure(bits);
        uint32_t v = peek(bits);
        remove(bits);
        return v;
    }
    int decode(const Huffman& h) {
        int code = 0, first = 0;
        for (int len = 1; len <= 16; len++) {
            ensure(1);
            code |= (int)peek(1);
            remove(1);
            int cnt = h.count[len];
            if (code - first < cnt) return h.sorted[h.offset[len] + (code - first)];
            first = (first + cnt) << 1;
            code <<= 1;
        }
        return -1;
    }
    int bitsLeft() const { return left_; }
    // Bytes crudos (bloques sin comprimir): primero se descarta lo que quede del bufer de bits.
    const uint8_t*& rawPtr() { return p_; }
    const uint8_t* end() const { return end_; }
    void resetBits() {
        buf_ = 0;
        left_ = 0;
    }

private:
    const uint8_t* p_;
    const uint8_t* end_;
    uint32_t buf_ = 0;
    int left_ = 0;
};

class LzxDecoder {
public:
    LzxDecoder() : window_(kWindowSize, 0) {
        int j = 0;
        for (int i = 0; i < 51; i += 2) {
            extraBits_[i] = extraBits_[i + 1] = (uint8_t)j;
            if (i != 0 && j < 17) j++;
        }
        uint32_t base = 0;
        for (int i = 0; i < 51; i++) {
            positionBase_[i] = base;
            base += 1u << extraBits_[i];
        }
        std::fill(std::begin(mainLens_), std::end(mainLens_), 0);
        std::fill(std::begin(lengthLens_), std::end(lengthLens_), 0);
    }

    // Descomprime un bloque XNA (input de inLen bytes) que produce exactamente outLen bytes.
    bool decompress(const uint8_t* in, size_t inLen, uint8_t* out, int outLen) {
        // XNA escribe cuadros de hasta 32 KB que empiezan en multiplos de 32 KB de la ventana:
        // asi la salida de un cuadro nunca da la vuelta a la ventana.
        if (outLen <= 0 || outLen > 0x8000 || (pos_ & 0x7FFF) != 0) return false;
        BitReader br(in, inLen);
        if (!headerRead_) {
            if (br.read(1)) intelFileSize_ = (int32_t)((br.read(16) << 16) | br.read(16));
            headerRead_ = true;
        }
        int togo = outLen;
        while (togo > 0) {
            if (blockRemaining_ == 0) {
                if (blockType_ == kUncompressed) {
                    if (blockLength_ & 1) br.rawPtr()++;  // relleno a par
                    br.resetBits();
                }
                blockType_ = (int)br.read(3);
                uint32_t hi = br.read(16), lo = br.read(8);
                blockRemaining_ = blockLength_ = (int)((hi << 8) | lo);
                switch (blockType_) {
                    case kAligned: {
                        uint8_t al[kAlignedSymbols];
                        for (auto& l : al) l = (uint8_t)br.read(3);
                        if (!aligned_.build(al, kAlignedSymbols)) return false;
                    }
                        [[fallthrough]];
                    case kVerbatim:
                        if (!readLengths(br, mainLens_, 0, kNumChars) || !readLengths(br, mainLens_, kNumChars, kMainElements))
                            return false;
                        if (!main_.build(mainLens_, kMainElements)) return false;
                        if (mainLens_[0xE8] != 0) intelStarted_ = true;
                        if (!readLengths(br, lengthLens_, 0, kLengthSymbols)) return false;
                        if (!length_.build(lengthLens_, kLengthSymbols)) return false;
                        break;
                    case kUncompressed: {
                        intelStarted_ = true;
                        br.ensure(16);
                        if (br.bitsLeft() > 16) br.rawPtr() -= 2;  // devolver los 2 bytes leidos de mas
                        br.resetBits();
                        auto& p = br.rawPtr();
                        if (br.end() - p < 12) return false;
                        auto rd32 = [&p] {
                            uint32_t v = p[0] | (p[1] << 8) | (p[2] << 16) | ((uint32_t)p[3] << 24);
                            p += 4;
                            return v;
                        };
                        r0_ = rd32();
                        r1_ = rd32();
                        r2_ = rd32();
                        break;
                    }
                    default:
                        return false;
                }
            }
            int thisRun = std::min(blockRemaining_, togo);
            togo -= thisRun;
            blockRemaining_ -= thisRun;
            pos_ &= kWindowSize - 1;
            if (pos_ + thisRun > kWindowSize) return false;
            if (blockType_ == kUncompressed) {
                auto& p = br.rawPtr();
                if (br.end() - p < thisRun) return false;
                memcpy(&window_[pos_], p, thisRun);
                p += thisRun;
                pos_ += thisRun;
                continue;
            }
            while (thisRun > 0) {
                int sym = br.decode(main_);
                if (sym < 0) return false;
                if (sym < kNumChars) {
                    window_[pos_++] = (uint8_t)sym;
                    thisRun--;
                    continue;
                }
                sym -= kNumChars;
                int matchLength = sym & 7;
                if (matchLength == 7) {
                    int extra = br.decode(length_);
                    if (extra < 0) return false;
                    matchLength += extra;
                }
                matchLength += kMinMatch;
                uint32_t slot = (uint32_t)sym >> 3;
                uint32_t offset;
                if (slot > 2) {
                    uint8_t extra = extraBits_[slot];
                    if (blockType_ == kAligned) {
                        offset = positionBase_[slot] - 2;
                        if (extra > 3) {
                            offset += br.read(extra - 3) << 3;
                            int a = br.decode(aligned_);
                            if (a < 0) return false;
                            offset += (uint32_t)a;
                        } else if (extra == 3) {
                            int a = br.decode(aligned_);
                            if (a < 0) return false;
                            offset += (uint32_t)a;
                        } else if (extra > 0) {
                            offset += br.read(extra);
                        } else {
                            offset = 1;
                        }
                    } else {
                        offset = slot != 3 ? positionBase_[slot] - 2 + br.read(extra) : 1;
                    }
                    r2_ = r1_;
                    r1_ = r0_;
                    r0_ = offset;
                } else if (slot == 0) {
                    offset = r0_;
                } else if (slot == 1) {
                    offset = r1_;
                    r1_ = r0_;
                    r0_ = offset;
                } else {
                    offset = r2_;
                    r2_ = r0_;
                    r0_ = offset;
                }
                if (offset == 0 || offset > kWindowSize || matchLength > thisRun) return false;
                for (int i = 0; i < matchLength; i++) {
                    window_[pos_] = window_[(pos_ - offset) & (kWindowSize - 1)];
                    pos_++;
                }
                thisRun -= matchLength;
            }
        }
        uint32_t start = ((pos_ == 0 ? kWindowSize : pos_) - (uint32_t)outLen) & (kWindowSize - 1);
        uint32_t first = std::min<uint32_t>((uint32_t)outLen, kWindowSize - start);
        memcpy(out, &window_[start], first);
        if (first < (uint32_t)outLen) memcpy(out + first, &window_[0], outLen - first);
        applyIntel(out, outLen);
        return true;
    }

private:
    bool readLengths(BitReader& br, uint8_t* lens, int first, int last) {
        uint8_t pre[kPretreeSymbols];
        for (auto& l : pre) l = (uint8_t)br.read(4);
        Huffman pt;
        if (!pt.build(pre, kPretreeSymbols)) return false;
        for (int x = first; x < last;) {
            int z = br.decode(pt);
            if (z < 0) return false;
            if (z == 17) {
                int y = (int)br.read(4) + 4;
                while (y-- && x < last) lens[x++] = 0;
            } else if (z == 18) {
                int y = (int)br.read(5) + 20;
                while (y-- && x < last) lens[x++] = 0;
            } else if (z == 19) {
                int y = (int)br.read(1) + 4;
                int w = br.decode(pt);
                if (w < 0) return false;
                int v = lens[x] - w;
                if (v < 0) v += 17;
                while (y-- && x < last) lens[x++] = (uint8_t)v;
            } else {
                int v = lens[x] - z;
                if (v < 0) v += 17;
                lens[x++] = (uint8_t)v;
            }
        }
        return true;
    }

    // Traduccion E8 (codigo x86); los .xnb normalmente no la usan.
    void applyIntel(uint8_t* data, int len) {
        if (intelFileSize_ == 0 || !intelStarted_ || len <= 10) {
            intelCurPos_ += len;
            return;
        }
        for (int i = 0; i < len - 10; i++) {
            if (data[i] != 0xE8) continue;
            int32_t abs;
            memcpy(&abs, data + i + 1, 4);
            int32_t cur = intelCurPos_ + i;
            if (abs >= -cur && abs < intelFileSize_) {
                int32_t rel = abs >= 0 ? abs - cur : abs + intelFileSize_;
                memcpy(data + i + 1, &rel, 4);
            }
            i += 4;
        }
        intelCurPos_ += len;
    }

    std::vector<uint8_t> window_;
    uint32_t pos_ = 0;
    uint32_t r0_ = 1, r1_ = 1, r2_ = 1;
    int blockType_ = 0, blockLength_ = 0, blockRemaining_ = 0;
    bool headerRead_ = false, intelStarted_ = false;
    int32_t intelFileSize_ = 0, intelCurPos_ = 0;
    uint8_t mainLens_[kMainElements];
    uint8_t lengthLens_[kLengthSymbols];
    Huffman main_, length_, aligned_;
    uint8_t extraBits_[52] = {};
    uint32_t positionBase_[52] = {};
};

// Bloques XNA: [0xFF hi lo] tamano de cuadro opcional (si no, 32768) + [hi lo] tamano comprimido.
bool decompressXnb(const uint8_t* in, size_t inLen, std::vector<uint8_t>& out, size_t outLen) {
    out.assign(outLen, 0);
    LzxDecoder lzx;
    size_t ip = 0, op = 0;
    while (ip < inLen && op < outLen) {
        int frameSize = 0x8000, blockSize;
        if (in[ip] == 0xFF) {
            if (ip + 5 > inLen) return false;
            frameSize = (in[ip + 1] << 8) | in[ip + 2];
            blockSize = (in[ip + 3] << 8) | in[ip + 4];
            ip += 5;
        } else {
            if (ip + 2 > inLen) return false;
            blockSize = (in[ip] << 8) | in[ip + 1];
            ip += 2;
        }
        if (blockSize == 0 || frameSize == 0) break;
        if (frameSize > 0x8000) return false;  // XNA nunca usa cuadros mayores
        if (ip + blockSize > inLen) return false;
        frameSize = (int)std::min<size_t>(frameSize, outLen - op);
        if (!lzx.decompress(in + ip, blockSize, out.data() + op, frameSize)) return false;
        ip += blockSize;
        op += frameSize;
    }
    return op == outLen;
}

int read7BitInt(const std::vector<uint8_t>& d, size_t& p) {
    uint32_t result = 0;
    int shift = 0;
    while (p < d.size() && shift < 35) {
        uint8_t b = d[p++];
        result |= (uint32_t)(b & 0x7F) << shift;
        if (!(b & 0x80)) return result > 0x7FFFFFFF ? -1 : (int)result;
        shift += 7;
    }
    return -1;
}

}  // namespace

// ============================================================================================

fs::path terrariaImagesDir() {
    fs::path tml = loadConfig().tmlPath;
    fs::path p = tml.parent_path() / L"Terraria" / L"Content" / L"Images";
    std::error_code ec;
    if (fs::exists(p, ec)) return p;
    // Terraria en otra biblioteca de Steam: se busca una vez y se recuerda.
    static const fs::path found = [] {
        auto t = findTerrariaInstall();
        return t ? *t / L"Content" / L"Images" : fs::path();
    }();
    return !found.empty() && fs::exists(found, ec) ? found : fs::path();
}

std::optional<Texture> loadXnbTexture(const fs::path& file) {
    std::ifstream f(file, std::ios::binary);
    if (!f) return std::nullopt;
    std::vector<uint8_t> raw((std::istreambuf_iterator<char>(f)), std::istreambuf_iterator<char>());
    if (raw.size() < 14 || memcmp(raw.data(), "XNB", 3) != 0) return std::nullopt;
    uint8_t flags = raw[5];
    std::vector<uint8_t> data;
    if (flags & 0x80) {
        uint32_t outLen = raw[10] | (raw[11] << 8) | (raw[12] << 16) | ((uint32_t)raw[13] << 24);
        if (outLen > (64u << 20)) return std::nullopt;
        if (!decompressXnb(raw.data() + 14, raw.size() - 14, data, outLen)) return std::nullopt;
    } else if (flags & 0x40) {
        return std::nullopt;  // LZ4: Terraria no lo usa
    } else {
        data.assign(raw.begin() + 10, raw.end());
    }
    // Lectores de tipos, recursos compartidos y el objeto (Texture2D).
    size_t p = 0;
    int readers = read7BitInt(data, p);
    if (readers < 1 || readers > 16) return std::nullopt;
    for (int i = 0; i < readers; i++) {
        int len = read7BitInt(data, p);
        if (len < 0 || p + len + 4 > data.size()) return std::nullopt;
        p += len + 4;
    }
    if (read7BitInt(data, p) < 0 || read7BitInt(data, p) < 1) return std::nullopt;
    auto rd32 = [&](uint32_t& v) {
        if (p + 4 > data.size()) return false;
        v = data[p] | (data[p + 1] << 8) | (data[p + 2] << 16) | ((uint32_t)data[p + 3] << 24);
        p += 4;
        return true;
    };
    uint32_t format, w, h, mips, size;
    if (!rd32(format) || !rd32(w) || !rd32(h) || !rd32(mips) || !rd32(size)) return std::nullopt;
    if (format != 0 || w == 0 || h == 0 || w > 8192 || h > 8192 || size != w * h * 4 || p + size > data.size())
        return std::nullopt;  // solo SurfaceFormat.Color (RGBA)
    Texture t;
    t.width = (int)w;
    t.height = (int)h;
    t.rgba.assign(data.begin() + p, data.begin() + p + size);
    // XNA guarda alfa premultiplicado: se deshace para mostrar.
    for (size_t i = 0; i < t.rgba.size(); i += 4) {
        uint8_t a = t.rgba[i + 3];
        if (a == 0 || a == 255) continue;
        for (int c = 0; c < 3; c++) t.rgba[i + c] = (uint8_t)std::min(255, t.rgba[i + c] * 255 / a);
    }
    return t;
}

bool savePng(const Texture& tex, const fs::path& file) {
    if (tex.width <= 0 || tex.height <= 0 || tex.rgba.size() != (size_t)tex.width * tex.height * 4) return false;
    winrt::com_ptr<IWICImagingFactory> factory;
    if (FAILED(CoCreateInstance(CLSID_WICImagingFactory, nullptr, CLSCTX_INPROC_SERVER, IID_PPV_ARGS(factory.put()))))
        return false;
    std::vector<uint8_t> bgra(tex.rgba.size());
    for (size_t i = 0; i < bgra.size(); i += 4) {
        bgra[i] = tex.rgba[i + 2];
        bgra[i + 1] = tex.rgba[i + 1];
        bgra[i + 2] = tex.rgba[i];
        bgra[i + 3] = tex.rgba[i + 3];
    }
    std::error_code ec;
    fs::create_directories(file.parent_path(), ec);
    winrt::com_ptr<IWICStream> stream;
    winrt::com_ptr<IWICBitmapEncoder> encoder;
    winrt::com_ptr<IWICBitmapFrameEncode> frame;
    if (FAILED(factory->CreateStream(stream.put())) || FAILED(stream->InitializeFromFilename(file.c_str(), GENERIC_WRITE)) ||
        FAILED(factory->CreateEncoder(GUID_ContainerFormatPng, nullptr, encoder.put())) ||
        FAILED(encoder->Initialize(stream.get(), WICBitmapEncoderNoCache)) ||
        FAILED(encoder->CreateNewFrame(frame.put(), nullptr)) || FAILED(frame->Initialize(nullptr)) ||
        FAILED(frame->SetSize(tex.width, tex.height)))
        return false;
    WICPixelFormatGUID fmt = GUID_WICPixelFormat32bppBGRA;
    if (FAILED(frame->SetPixelFormat(&fmt)) ||
        FAILED(frame->WritePixels(tex.height, tex.width * 4, (UINT)bgra.size(), bgra.data())) || FAILED(frame->Commit()) ||
        FAILED(encoder->Commit()))
        return false;
    return true;
}
