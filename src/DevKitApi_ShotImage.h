// DevKitApi_ShotImage.h - in-memory image for the screenshot command (2026-11-22): downscaling, measuring, BMP and PNG encoding.
// NO dependency (neither engine nor Windows): this file compiles and can be tested outside the DevKit.
// "Fallback" PNG: zlib stream in UNCOMPRESSED (stored) blocks + CRC32 + Adler32 -> a real PNG readable everywhere, larger
// than a compressed PNG (3 bytes per pixel). Used only if the engine's PNG encoder (FImageUtils::CompressImageArray) fails.
#pragma once
#include <cstdint>
#include <cstring>
#include <vector>
#include <algorithm>

namespace shotimg {
    // One uint32 per pixel, bytes B,G,R,A in memory (= FColor and 32-bit DIB), rows from top to bottom.
    struct Image { int w = 0, h = 0; std::vector<uint32_t> px; };

    // Area-average downscale to width tw (does nothing if tw <= 0 or tw >= width).
    static void Downscale(Image& img, int tw)
    {
        if (tw <= 0 || tw >= img.w) return;
        const int th = (std::max)(1, (int)((int64_t)img.h * tw / img.w));
        std::vector<uint32_t> out((size_t)tw * th);
        for (int y = 0; y < th; ++y) {
            const int y0 = (int)((int64_t)y * img.h / th), y1 = (std::max)(y0 + 1, (int)((int64_t)(y + 1) * img.h / th));
            for (int x = 0; x < tw; ++x) {
                const int x0 = (int)((int64_t)x * img.w / tw), x1 = (std::max)(x0 + 1, (int)((int64_t)(x + 1) * img.w / tw));
                uint32_t sb = 0, sg = 0, sr = 0, n = 0;
                for (int yy = y0; yy < y1 && yy < img.h; ++yy) {
                    const uint32_t* row = &img.px[(size_t)yy * img.w];
                    for (int xx = x0; xx < x1 && xx < img.w; ++xx) { const uint32_t p = row[xx]; sb += p & 0xFF; sg += (p >> 8) & 0xFF; sr += (p >> 16) & 0xFF; ++n; }
                }
                if (!n) n = 1;
                out[(size_t)y * tw + x] = 0xFF000000u | ((sr / n) << 16) | ((sg / n) << 8) | (sb / n);
            }
        }
        img.px.swap(out); img.w = tw; img.h = th;
    }

    // Mean luminance (0-255); also forces alpha to 255 (the render's alpha channel is arbitrary).
    static double FinishAndMeasure(Image& img)
    {
        double sum = 0;
        for (uint32_t& p : img.px) {
            p |= 0xFF000000u;
            sum += 0.114 * (p & 0xFF) + 0.587 * ((p >> 8) & 0xFF) + 0.299 * ((p >> 16) & 0xFF);
        }
        return img.px.empty() ? 0.0 : sum / (double)img.px.size();
    }

    static void PutLE16(std::vector<uint8_t>& v, uint32_t x) { v.push_back((uint8_t)x); v.push_back((uint8_t)(x >> 8)); }
    static void PutLE32(std::vector<uint8_t>& v, uint32_t x) { PutLE16(v, x & 0xFFFF); PutLE16(v, x >> 16); }
    static void PutBE32(std::vector<uint8_t>& v, uint32_t x) { v.push_back((uint8_t)(x >> 24)); v.push_back((uint8_t)(x >> 16)); v.push_back((uint8_t)(x >> 8)); v.push_back((uint8_t)x); }

    // 24-bit BMP (rows from bottom to top, padded to 4 bytes).
    static void EncodeBmp(const Image& img, std::vector<uint8_t>& out)
    {
        const uint32_t stride = ((uint32_t)img.w * 3 + 3) & ~3u, dataSize = stride * (uint32_t)img.h;
        out.clear(); out.reserve(54 + dataSize);
        out.push_back('B'); out.push_back('M'); PutLE32(out, 54 + dataSize); PutLE32(out, 0); PutLE32(out, 54);
        PutLE32(out, 40); PutLE32(out, (uint32_t)img.w); PutLE32(out, (uint32_t)img.h); PutLE16(out, 1); PutLE16(out, 24);
        PutLE32(out, 0); PutLE32(out, dataSize); PutLE32(out, 2835); PutLE32(out, 2835); PutLE32(out, 0); PutLE32(out, 0);
        out.resize(54 + (size_t)dataSize, 0);
        for (int y = 0; y < img.h; ++y) {
            uint8_t* d = &out[54 + (size_t)(img.h - 1 - y) * stride];
            const uint32_t* s = &img.px[(size_t)y * img.w];
            for (int x = 0; x < img.w; ++x) { d[x * 3] = (uint8_t)s[x]; d[x * 3 + 1] = (uint8_t)(s[x] >> 8); d[x * 3 + 2] = (uint8_t)(s[x] >> 16); }
        }
    }

    static uint32_t Crc32(const uint8_t* p, size_t n)
    {
        static uint32_t table[256]; static bool init = false;
        if (!init) {
            for (uint32_t i = 0; i < 256; ++i) { uint32_t c = i; for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1; table[i] = c; }
            init = true;
        }
        uint32_t crc = 0xFFFFFFFFu;
        for (size_t i = 0; i < n; ++i) crc = table[(crc ^ p[i]) & 0xFF] ^ (crc >> 8);
        return ~crc;
    }
    static void PngChunk(std::vector<uint8_t>& out, const char* type, const uint8_t* data, size_t n)
    {
        PutBE32(out, (uint32_t)n);
        const size_t start = out.size();
        out.insert(out.end(), type, type + 4);
        if (n) out.insert(out.end(), data, data + n);
        PutBE32(out, Crc32(&out[start], n + 4));
    }
    // 8-bit RGB PNG, uncompressed data ("stored" blocks of at most 65,535 bytes).
    static void EncodePngStored(const Image& img, std::vector<uint8_t>& out)
    {
        const size_t rowLen = 1 + (size_t)img.w * 3, rawLen = rowLen * (size_t)img.h;
        std::vector<uint8_t> raw(rawLen);
        for (int y = 0; y < img.h; ++y) {
            uint8_t* d = &raw[(size_t)y * rowLen]; *d++ = 0;                 // filter 0 (None)
            const uint32_t* s = &img.px[(size_t)y * img.w];
            for (int x = 0; x < img.w; ++x) { *d++ = (uint8_t)(s[x] >> 16); *d++ = (uint8_t)(s[x] >> 8); *d++ = (uint8_t)s[x]; }   // R,G,B
        }
        std::vector<uint8_t> z; z.reserve(rawLen + rawLen / 65535 * 5 + 16);
        z.push_back(0x78); z.push_back(0x01);                                // zlib header (deflate, 32 KB window)
        uint32_t a = 1, b = 0;                                               // Adler32
        size_t pos = 0;
        do {
            const size_t n = (std::min)((size_t)65535, rawLen - pos);
            z.push_back(pos + n >= rawLen ? 1 : 0);                          // BFINAL, BTYPE=00 (stored)
            PutLE16(z, (uint32_t)n); PutLE16(z, (uint32_t)(~n & 0xFFFF));
            z.insert(z.end(), raw.begin() + pos, raw.begin() + pos + n);
            for (size_t i = pos; i < pos + n; ++i) { a += raw[i]; if (a >= 65521) a -= 65521; b += a; if (b >= 65521) b -= 65521; }
            pos += n;
        } while (pos < rawLen);
        PutBE32(z, (b << 16) | a);

        out.clear(); out.reserve(z.size() + 64);
        static const uint8_t sig[8] = { 0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A };
        out.insert(out.end(), sig, sig + 8);
        std::vector<uint8_t> ihdr; PutBE32(ihdr, (uint32_t)img.w); PutBE32(ihdr, (uint32_t)img.h);
        ihdr.push_back(8); ihdr.push_back(2); ihdr.push_back(0); ihdr.push_back(0); ihdr.push_back(0);   // 8 bits, RGB
        PngChunk(out, "IHDR", ihdr.data(), ihdr.size());
        PngChunk(out, "IDAT", z.data(), z.size());
        PngChunk(out, "IEND", nullptr, 0);
    }
}
