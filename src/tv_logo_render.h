#pragma once
// Tiny VS - Shared 3x3 Supersampled Transparent Retro CRT TV Logo Renderer
// Used identically by the runtime UI (src/icons.cpp) and the zero-dependency ICO builder (tools/gen_tv_icon.cpp).
// MIT License

#include <cmath>
#include <cstddef>
#include <cstdint>

namespace tvs::tvlogo {

inline float clamp01(float v) { return v < 0.0f ? 0.0f : (v > 1.0f ? 1.0f : v); }

struct Px {
    float r = 0.0f, g = 0.0f, b = 0.0f, a = 0.0f;
};

inline void over(Px& dst, float sr, float sg, float sb, float alpha) {
    alpha = clamp01(alpha);
    if (alpha <= 0.0f) return;
    float inv = 1.0f - alpha;
    float outA = alpha + dst.a * inv;
    if (outA > 1e-6f) {
        dst.r = (sr * alpha + dst.r * dst.a * inv) / outA;
        dst.g = (sg * alpha + dst.g * dst.a * inv) / outA;
        dst.b = (sb * alpha + dst.b * dst.a * inv) / outA;
    }
    dst.a = outA;
}

inline void overHex(Px& dst, uint32_t rgb, float alpha) {
    over(dst,
         static_cast<float>((rgb >> 16) & 0xFFu) / 255.0f,
         static_cast<float>((rgb >> 8) & 0xFFu) / 255.0f,
         static_cast<float>(rgb & 0xFFu) / 255.0f,
         alpha);
}

inline float sdRBox(float x, float y, float cx, float cy, float hw, float hh, float rad) {
    float dx = std::fabs(x - cx) - (hw - rad);
    float dy = std::fabs(y - cy) - (hh - rad);
    float ox = dx > 0.0f ? dx : 0.0f;
    float oy = dy > 0.0f ? dy : 0.0f;
    float out = std::sqrt(ox * ox + oy * oy);
    float in = dx > dy ? dx : dy;
    if (in > 0.0f) in = 0.0f;
    return out + in - rad;
}

inline float sdSeg(float px, float py, float ax, float ay, float bx, float by) {
    float vx = bx - ax, vy = by - ay;
    float wx = px - ax, wy = py - ay;
    float l2 = vx * vx + vy * vy;
    float t = l2 > 1e-6f ? clamp01((wx * vx + wy * vy) / l2) : 0.0f;
    return std::hypot(px - (ax + t * vx), py - (ay + t * vy));
}

inline Px sampleRetroTv(float x, float y, float aaScale) {
    Px out;
    auto fillAA = [&](float d) { return clamp01(0.5f - d * aaScale); };
    auto strokeAA = [&](float d, float halfW) { return clamp01(0.5f - (d - halfW) * aaScale); };

    // 1. V-Shaped Rabbit-Ear Antennas (100% transparent background around them!)
    float antL = sdSeg(x, y, 145.0f, 80.0f, 105.0f, 22.0f);
    float antR = sdSeg(x, y, 175.0f, 80.0f, 213.0f, 16.0f);
    float antD = antL < antR ? antL : antR;
    overHex(out, 0x625D58, strokeAA(antD, 3.0f));
    overHex(out, 0xCCC6BD, strokeAA(antD, 1.35f));
    overHex(out, 0xE2DDD4, fillAA(std::hypot(x - 105.0f, y - 22.0f) - 4.6f));
    overHex(out, 0xE2DDD4, fillAA(std::hypot(x - 213.0f, y - 16.0f) - 4.6f));

    // 2. Subtle Rubber Feet at Bottom
    float fL = sdRBox(x, y, 48.0f, 235.0f, 14.0f, 6.0f, 3.0f);
    float fR = sdRBox(x, y, 208.0f, 235.0f, 14.0f, 6.0f, 3.0f);
    overHex(out, 0x171413, fillAA(fL < fR ? fL : fR));

    // 3. Outer Mahogany / Retro Wood-Tone Cabinet
    float cab = sdRBox(x, y, 128.0f, 155.0f, 112.0f, 79.0f, 18.0f);
    float cabCov = fillAA(cab);
    if (cabCov > 0.0f) {
        float t = clamp01((y - 76.0f) / 158.0f);
        float cr = (0.42f * (1.0f - t) + 0.14f * t);
        float cg = (0.19f * (1.0f - t) + 0.06f * t);
        float cb = (0.15f * (1.0f - t) + 0.05f * t);
        over(out, cr, cg, cb, cabCov);
        // Subtle warm rim highlight on top edge
        overHex(out, 0x8F4536, strokeAA(std::fabs(cab + 1.0f), 1.4f) * (1.0f - t * 0.65f));
    }

    // 4. Inner Recessed Dark Chassis
    float inner = sdRBox(x, y, 128.0f, 155.0f, 106.0f, 73.0f, 13.0f);
    overHex(out, 0x131416, fillAA(inner));

    // 5. Brushed Silver Metallic Trim Frame + Vertical Divider
    float trimBox = sdRBox(x, y, 128.0f, 155.0f, 103.0f, 70.0f, 11.0f);
    float trimT = clamp01((y - 85.0f) / 140.0f);
    float trR = 0.78f * (1.0f - trimT) + 0.45f * trimT;
    float trG = 0.75f * (1.0f - trimT) + 0.43f * trimT;
    float trB = 0.70f * (1.0f - trimT) + 0.40f * trimT;
    over(out, trR, trG, trB, strokeAA(std::fabs(trimBox), 2.3f));

    float divLine = sdSeg(x, y, 178.0f, 86.0f, 178.0f, 224.0f);
    over(out, trR, trG, trB, strokeAA(divLine, 1.8f));

    // 6. Curved CRT Glass Screen (Left Panel)
    float bezelWell = sdRBox(x, y, 102.0f, 155.0f, 70.0f, 63.0f, 18.0f);
    overHex(out, 0x0D0E0D, fillAA(bezelWell));

    float glass = sdRBox(x, y, 102.0f, 155.0f, 65.0f, 58.0f, 16.0f);
    float gCov = fillAA(glass);
    if (gCov > 0.0f) {
        float nx = (x - 98.0f) / 65.0f;
        float ny = (y - 149.0f) / 58.0f;
        float r2 = nx * nx + ny * ny;
        float lum = clamp01(1.0f - r2 * 0.56f);
        // Warm retro phosphor gray gradient
        float sr = 0.19f + 0.54f * lum;
        float sg = 0.18f + 0.52f * lum;
        float sb = 0.17f + 0.47f * lum;
        over(out, sr, sg, sb, gCov);
        // Soft curved glass sheen near top of tube
        float sheen = sdRBox(x, y, 100.0f, 111.0f, 44.0f, 5.5f, 5.0f);
        overHex(out, 0xFFFFFF, fillAA(sheen) * 0.16f * gCov);
    }

    // 7. Right Control Panel Background
    float ctrl = sdRBox(x, y, 204.0f, 155.0f, 22.0f, 65.0f, 6.0f);
    overHex(out, 0x18191B, fillAA(ctrl));

    // 8. Top Rotary Channel Dial
    float dTop = std::hypot(x - 204.0f, y - 116.0f);
    overHex(out, 0xB8B2A6, fillAA(dTop - 15.2f));
    overHex(out, 0x222326, fillAA(dTop - 12.6f));
    overHex(out, 0x121315, fillAA(dTop - 8.8f));
    float ptr1 = sdSeg(x, y, 198.0f, 110.0f, 210.0f, 122.0f);
    overHex(out, 0xCFC9BE, strokeAA(ptr1, 1.8f));

    // 9. Middle Rotary Tuning Dial
    float dMid = std::hypot(x - 204.0f, y - 151.0f);
    overHex(out, 0xB8B2A6, fillAA(dMid - 14.2f));
    overHex(out, 0x222326, fillAA(dMid - 11.6f));
    overHex(out, 0x121315, fillAA(dMid - 7.8f));
    float ptr2 = sdSeg(x, y, 204.0f, 143.0f, 204.0f, 159.0f);
    overHex(out, 0xCFC9BE, strokeAA(ptr2, 1.8f));

    // 10. Horizontal Speaker Grille Slats
    for (int s = 0; s < 5; ++s) {
        float sy = 173.0f + static_cast<float>(s) * 5.0f;
        float slat = sdSeg(x, y, 186.0f, sy, 222.0f, sy);
        overHex(out, 0x45474C, strokeAA(slat, 1.15f));
    }

    // 11. Two Lower Silver Knobs
    float kL = std::hypot(x - 194.0f, y - 208.0f);
    float kR = std::hypot(x - 214.0f, y - 208.0f);
    float kD = kL < kR ? kL : kR;
    overHex(out, 0xC2BCB0, fillAA(kD - 5.2f));
    overHex(out, 0x1E1F22, fillAA(kD - 3.0f));

    return out;
}

inline void renderRetroTvLogoRGBA(int size, uint8_t* rgbaOut) {
    if (size <= 0 || !rgbaOut) return;
    const int SS = (size <= 64) ? 4 : 3;
    const float invSS = 1.0f / static_cast<float>(SS * SS);
    const float scale = 256.0f / static_cast<float>(size);
    // Keep edges razor-sharp at every icon resolution
    const float aaScale = 1.25f / scale;

    for (int py = 0; py < size; ++py) {
        for (int px = 0; px < size; ++px) {
            float rS = 0.0f, gS = 0.0f, bS = 0.0f, aS = 0.0f;
            for (int sy = 0; sy < SS; ++sy) {
                for (int sx = 0; sx < SS; ++sx) {
                    float ux = (static_cast<float>(px) + (static_cast<float>(sx) + 0.5f) / static_cast<float>(SS)) * scale;
                    float uy = (static_cast<float>(py) + (static_cast<float>(sy) + 0.5f) / static_cast<float>(SS)) * scale;
                    Px c = sampleRetroTv(ux, uy, aaScale);
                    rS += c.r * c.a;
                    gS += c.g * c.a;
                    bS += c.b * c.a;
                    aS += c.a;
                }
            }
            float a = aS * invSS;
            float r = aS > 1e-6f ? rS / aS : 0.0f;
            float g = aS > 1e-6f ? gS / aS : 0.0f;
            float b = aS > 1e-6f ? bS / aS : 0.0f;

            uint8_t* p = rgbaOut + (static_cast<size_t>(py) * static_cast<size_t>(size) + static_cast<size_t>(px)) * 4;
            p[0] = static_cast<uint8_t>(clamp01(r) * 255.0f + 0.5f);
            p[1] = static_cast<uint8_t>(clamp01(g) * 255.0f + 0.5f);
            p[2] = static_cast<uint8_t>(clamp01(b) * 255.0f + 0.5f);
            p[3] = static_cast<uint8_t>(clamp01(a) * 255.0f + 0.5f);
        }
    }
}

} // namespace tvs::tvlogo
