#include "core/title_image.h"

#include <algorithm>
#include <cstring>

#include "miniz.h"

namespace launcher {
namespace {

uint32_t R32(const std::vector<uint8_t>& b, size_t at) {
    if (at + 4 > b.size()) return 0;
    uint32_t v;
    std::memcpy(&v, &b[at], 4);
    return v;
}
uint16_t R16(const uint8_t* p) { return uint16_t(p[0] | p[1] << 8); }

void Rgb565(uint16_t c, uint8_t* o) {
    o[0] = uint8_t((c >> 11 & 31) * 255 / 31), o[1] = uint8_t((c >> 5 & 63) * 255 / 63), o[2] = uint8_t((c & 31) * 255 / 31);
    o[3] = 255;
}

// one 4x4 block's colours (DXT1's, also DXT3's and DXT5's colour half: there always four colours)
void ColourBlock(const uint8_t* b, bool dxt1, uint8_t out[16][4]) {
    uint16_t c0 = R16(b), c1 = R16(b + 2);
    uint8_t c[4][4];
    Rgb565(c0, c[0]), Rgb565(c1, c[1]);
    if (c0 > c1 || !dxt1) {
        for (int k = 0; k < 4; k++) {
            c[2][k] = uint8_t((2 * c[0][k] + c[1][k]) / 3);
            c[3][k] = uint8_t((c[0][k] + 2 * c[1][k]) / 3);
        }
    } else {
        for (int k = 0; k < 4; k++) c[2][k] = uint8_t((c[0][k] + c[1][k]) / 2), c[3][k] = 0;
    }
    uint32_t bits = uint32_t(b[4]) | uint32_t(b[5]) << 8 | uint32_t(b[6]) << 16 | uint32_t(b[7]) << 24;
    for (int i = 0; i < 16; i++) std::memcpy(out[i], c[bits >> (2 * i) & 3], 4);
}

// a swizzled texture's texel (x, y): their bits interleaved, x's lowest (Morton order), for a square or wide one
uint32_t Swizzled(uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    uint32_t off = 0, bit = 0;
    for (uint32_t m = 1; m < w || m < h; m <<= 1) {
        if (m < w) off |= (x & m ? 1u : 0u) << bit++;
        if (m < h) off |= (y & m ? 1u : 0u) << bit++;
    }
    return off;
}

}  // namespace

bool TitleImagePng(const std::vector<uint8_t>& xbe, std::vector<uint8_t>& png, std::string& error) {
    // the xbe's header: its base address, the section headers (56 bytes each: raw address, raw size, name address)
    if (xbe.size() < 0x180 || std::memcmp(xbe.data(), "XBEH", 4) != 0) return error = "not an xbe", false;
    const uint32_t base = R32(xbe, 0x104), count = R32(xbe, 0x11C), headers = R32(xbe, 0x120) - base;
    size_t at = 0, size = 0;
    for (uint32_t i = 0; i < count && i < 256; i++) {
        size_t h = headers + size_t(i) * 56;
        uint32_t raw = R32(xbe, h + 12), raw_size = R32(xbe, h + 16), name = R32(xbe, h + 20) - base;
        if (name >= xbe.size()) continue;
        const char* n = reinterpret_cast<const char*>(&xbe[name]);
        if (std::strncmp(n, "$$XTIMAGE", 10) == 0 && size_t(raw) + raw_size <= xbe.size()) at = raw, size = raw_size;
    }
    if (!size) return error = "the xbe has no title image", false;
    // XPR0: magic, total size, header size; then the texture's resource header: common, data, lock, format, size
    std::vector<uint8_t> x(xbe.begin() + long(at), xbe.begin() + long(at + size));
    if (std::memcmp(x.data(), "XPR0", 4) != 0) return error = "the title image is not an XPR0 resource", false;
    const uint32_t data = R32(x, 8), format = R32(x, 24);
    const uint32_t kind = format >> 8 & 0xFF, w = 1u << (format >> 20 & 15), h = 1u << (format >> 24 & 15);
    if (w > 1024 || h > 1024 || w < 4 || h < 4) return error = "the title image has an odd size", false;
    std::vector<uint8_t> rgba(size_t(w) * h * 4);
    const uint8_t* p = x.data() + data;
    const size_t left = x.size() > data ? x.size() - data : 0;
    if (kind == 0x0C || kind == 0x0E || kind == 0x0F) {  // DXT1, DXT3 (DXT2), DXT5 (DXT4)
        const size_t block = kind == 0x0C ? 8 : 16;
        if (left < size_t(w / 4) * (h / 4) * block) return error = "the title image is cut short", false;
        for (uint32_t by = 0; by < h / 4; by++)
            for (uint32_t bx = 0; bx < w / 4; bx++, p += block) {
                uint8_t px[16][4];
                ColourBlock(p + (block - 8), kind == 0x0C, px);
                if (kind == 0x0E) {  // 4 bits of alpha a texel
                    for (int i = 0; i < 16; i++) px[i][3] = uint8_t((p[i / 2] >> (4 * (i & 1)) & 15) * 17);
                } else if (kind == 0x0F) {  // two alphas and 3 bits a texel between them
                    uint8_t a[8] = {p[0], p[1]};
                    for (int k = 2; k < 8; k++)
                        a[k] = p[0] > p[1] ? uint8_t(((8 - k) * p[0] + (k - 1) * p[1]) / 7)
                             : k < 6       ? uint8_t(((6 - k) * p[0] + (k - 1) * p[1]) / 5)
                                           : uint8_t(k == 6 ? 0 : 255);
                    uint64_t bits = 0;
                    for (int k = 0; k < 6; k++) bits |= uint64_t(p[2 + k]) << (8 * k);
                    for (int i = 0; i < 16; i++) px[i][3] = a[bits >> (3 * i) & 7];
                }
                for (int i = 0; i < 16; i++)
                    std::memcpy(&rgba[((size_t(by) * 4 + i / 4) * w + bx * 4 + i % 4) * 4], px[i], 4);
            }
    } else if (kind == 0x06 || kind == 0x07 || kind == 0x12 || kind == 0x1E) {  // A8R8G8B8, X8R8G8B8: swizzled, linear
        const bool swizzled = kind == 0x06 || kind == 0x07, opaque = kind == 0x07 || kind == 0x1E;
        if (left < size_t(w) * h * 4) return error = "the title image is cut short", false;
        for (uint32_t y = 0; y < h; y++)
            for (uint32_t xx = 0; xx < w; xx++) {
                const uint8_t* t = p + size_t(swizzled ? Swizzled(xx, y, w, h) : y * w + xx) * 4;  // B G R A
                uint8_t* o = &rgba[(size_t(y) * w + xx) * 4];
                o[0] = t[2], o[1] = t[1], o[2] = t[0], o[3] = opaque ? 255 : t[3];
            }
    } else {
        return error = "the title image's format " + std::to_string(kind) + " is not known here", false;
    }
    size_t len = 0;
    void* out = tdefl_write_image_to_png_file_in_memory_ex(rgba.data(), int(w), int(h), 4, &len, 6, false);
    if (!out) return error = "the PNG could not be made", false;
    png.assign(static_cast<uint8_t*>(out), static_cast<uint8_t*>(out) + len);
    mz_free(out);
    return true;
}

}  // namespace launcher
