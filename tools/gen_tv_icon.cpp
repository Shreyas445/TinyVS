// Tiny VS - Zero-Dependency Multi-Resolution Transparent Retro TV .ico Generator
// Compiles in < 0.3s with g++ and writes resources/tinyvs.ico (16, 24, 32, 48, 64, 128, 256).
// MIT License

#include "../src/tv_logo_render.h"
#include <cstdio>
#include <fstream>
#include <vector>

namespace {

static void pushU16(std::vector<uint8_t>& b, uint16_t v) {
    b.push_back(static_cast<uint8_t>(v & 0xFFu));
    b.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
}

static void pushU32(std::vector<uint8_t>& b, uint32_t v) {
    b.push_back(static_cast<uint8_t>(v & 0xFFu));
    b.push_back(static_cast<uint8_t>((v >> 8) & 0xFFu));
    b.push_back(static_cast<uint8_t>((v >> 16) & 0xFFu));
    b.push_back(static_cast<uint8_t>((v >> 24) & 0xFFu));
}

static std::vector<uint8_t> buildBmpDibEntry(int size) {
    std::vector<uint8_t> rgba(static_cast<size_t>(size) * static_cast<size_t>(size) * 4, 0);
    tvs::tvlogo::renderRetroTvLogoRGBA(size, rgba.data());

    const uint32_t xorRowBytes = static_cast<uint32_t>(size * 4);
    const uint32_t andRowBytes = static_cast<uint32_t>(((size + 31) / 32) * 4);
    const uint32_t imgBytes = xorRowBytes * static_cast<uint32_t>(size) + andRowBytes * static_cast<uint32_t>(size);

    std::vector<uint8_t> dib;
    dib.reserve(40 + imgBytes);

    // BITMAPINFOHEADER (40 bytes) - height is 2*size (XOR + AND masks)
    pushU32(dib, 40);
    pushU32(dib, static_cast<uint32_t>(size));
    pushU32(dib, static_cast<uint32_t>(size * 2));
    pushU16(dib, 1);  // planes
    pushU16(dib, 32); // 32-bit BGRA with full alpha transparency
    pushU32(dib, 0);  // BI_RGB
    pushU32(dib, imgBytes);
    pushU32(dib, 0);
    pushU32(dib, 0);
    pushU32(dib, 0);
    pushU32(dib, 0);

    // Bottom-up 32-bit BGRA pixels
    for (int y = size - 1; y >= 0; --y) {
        for (int x = 0; x < size; ++x) {
            const uint8_t* p = rgba.data() + (static_cast<size_t>(y) * static_cast<size_t>(size) + static_cast<size_t>(x)) * 4;
            dib.push_back(p[2]); // B
            dib.push_back(p[1]); // G
            dib.push_back(p[0]); // R
            dib.push_back(p[3]); // A
        }
    }

    // Bottom-up 1-bit AND transparency mask (1 = transparent where alpha < 16)
    for (int y = size - 1; y >= 0; --y) {
        for (uint32_t byteIdx = 0; byteIdx < andRowBytes; ++byteIdx) {
            uint8_t maskByte = 0;
            for (int bit = 0; bit < 8; ++bit) {
                int x = static_cast<int>(byteIdx) * 8 + bit;
                if (x < size) {
                    const uint8_t* p = rgba.data() + (static_cast<size_t>(y) * static_cast<size_t>(size) + static_cast<size_t>(x)) * 4;
                    if (p[3] < 16) maskByte |= static_cast<uint8_t>(1u << (7 - bit));
                }
            }
            dib.push_back(maskByte);
        }
    }
    return dib;
}

} // namespace

int main(int argc, char** argv) {
    const char* outPath = (argc > 1) ? argv[1] : "resources/tinyvs.ico";
    static const int kSizes[] = {16, 24, 32, 48, 64, 128, 256};
    constexpr uint16_t kCount = static_cast<uint16_t>(sizeof(kSizes) / sizeof(kSizes[0]));

    std::vector<std::vector<uint8_t>> entries;
    entries.reserve(kCount);
    for (int sz : kSizes) entries.push_back(buildBmpDibEntry(sz));

    std::vector<uint8_t> ico;
    pushU16(ico, 0);      // reserved
    pushU16(ico, 1);      // type = ICO
    pushU16(ico, kCount); // count

    uint32_t offset = 6 + static_cast<uint32_t>(kCount) * 16;
    for (uint16_t i = 0; i < kCount; ++i) {
        int sz = kSizes[i];
        ico.push_back(sz >= 256 ? 0 : static_cast<uint8_t>(sz)); // width (0 = 256)
        ico.push_back(sz >= 256 ? 0 : static_cast<uint8_t>(sz)); // height
        ico.push_back(0); // color count
        ico.push_back(0); // reserved
        pushU16(ico, 1);  // planes
        pushU16(ico, 32); // bpp
        pushU32(ico, static_cast<uint32_t>(entries[i].size()));
        pushU32(ico, offset);
        offset += static_cast<uint32_t>(entries[i].size());
    }
    for (const auto& e : entries) {
        ico.insert(ico.end(), e.begin(), e.end());
    }

    std::ofstream out(outPath, std::ios::binary | std::ios::trunc);
    if (!out) {
        std::fprintf(stderr, "[ERROR] Could not write %s\n", outPath);
        return 1;
    }
    out.write(reinterpret_cast<const char*>(ico.data()), static_cast<std::streamsize>(ico.size()));
    std::printf("[Tiny VS] Generated transparent Retro CRT TV icon: %s (%zu bytes)\n", outPath, ico.size());
    return 0;
}
