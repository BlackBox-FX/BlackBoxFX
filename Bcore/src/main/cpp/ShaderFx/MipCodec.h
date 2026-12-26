#pragma once
// ETC1/ETC2 textures (RGB, and RGBA with EAC alpha) to pixels, pixels to the next smaller size, and back to ETC.
// Written for making smaller sizes in the background: one quick good choice per block, no search over colours.
// No OpenGL in here, so it can be tested on a PC.
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <vector>

namespace fx::mip {

constexpr int kEtcMod[8][2] = {{2, 8}, {5, 17}, {9, 29}, {13, 42}, {18, 60}, {24, 80}, {33, 106}, {47, 183}};
constexpr int kEtcDistance[8] = {3, 6, 11, 16, 23, 32, 41, 64};
constexpr int8_t kEac[16][8] = {
    {-3, -6, -9, -15, 2, 5, 8, 14}, {-3, -7, -10, -13, 2, 6, 9, 12}, {-2, -5, -8, -13, 1, 4, 7, 12}, {-2, -4, -6, -13, 1, 3, 5, 12},
    {-3, -6, -8, -12, 2, 5, 7, 11}, {-3, -7, -9, -11, 2, 6, 8, 10}, {-4, -7, -8, -11, 3, 6, 7, 10}, {-3, -5, -8, -11, 2, 4, 7, 10},
    {-2, -6, -8, -10, 1, 5, 7, 9}, {-2, -5, -8, -10, 1, 4, 7, 9}, {-2, -4, -8, -10, 1, 3, 7, 9}, {-2, -5, -7, -10, 1, 4, 6, 9},
    {-3, -4, -7, -10, 2, 3, 6, 9}, {-1, -2, -3, -10, 0, 1, 2, 9}, {-4, -6, -8, -9, 3, 5, 7, 8}, {-3, -5, -7, -9, 2, 4, 6, 8}};

inline int clamp8(int v) { return v < 0 ? 0 : v > 255 ? 255 : v; }

struct Image {
    int w = 0, h = 0;
    std::vector<uint8_t> px;  // RGBA
};

// out: 4x4 RGBA, rows first; alpha is left alone
inline void decodeRgb(const uint8_t *b, uint8_t *out) {
    const uint32_t bits = (uint32_t) b[4] << 24 | b[5] << 16 | b[6] << 8 | b[7];
    auto index = [&](int x, int y) { const int i = x * 4 + y; return (int) ((bits >> (16 + i) & 1) << 1 | (bits >> i & 1)); };
    auto put = [&](int x, int y, int r, int g, int bl) {
        uint8_t *p = out + (y * 4 + x) * 4;
        p[0] = (uint8_t) clamp8(r); p[1] = (uint8_t) clamp8(g); p[2] = (uint8_t) clamp8(bl);
    };
    int c[2][3];
    if (!(b[3] & 2)) {
        for (int i = 0; i < 3; i++) { c[0][i] = (b[i] >> 4) * 17; c[1][i] = (b[i] & 15) * 17; }
    } else {
        int base[3], second[3];
        for (int i = 0; i < 3; i++) { base[i] = b[i] >> 3; const int d = b[i] & 7; second[i] = base[i] + (d >= 4 ? d - 8 : d); }
        auto outside = [&](int i) { return second[i] < 0 || second[i] > 31; };
        if (outside(0) || outside(1)) {  // T and H: four colours for the whole block
            int p[4][3], a[3], e[3], d;
            if (outside(0)) {
                a[0] = (b[0] >> 3 & 3) << 2 | (b[0] & 3); a[1] = b[1] >> 4; a[2] = b[1] & 15;
                e[0] = b[2] >> 4; e[1] = b[2] & 15; e[2] = b[3] >> 4;
                d = kEtcDistance[(b[3] >> 2 & 3) << 1 | (b[3] & 1)];
                for (int i = 0; i < 3; i++) { p[0][i] = a[i] * 17; p[1][i] = e[i] * 17 + d; p[2][i] = e[i] * 17; p[3][i] = e[i] * 17 - d; }
            } else {
                a[0] = b[0] >> 3 & 15; a[1] = (b[0] & 7) << 1 | (b[1] >> 4 & 1); a[2] = (b[1] & 8) | (b[1] & 3) << 1 | b[2] >> 7;
                e[0] = b[2] >> 3 & 15; e[1] = (b[2] & 7) << 1 | b[3] >> 7; e[2] = b[3] >> 3 & 15;
                const bool first = (a[0] << 8 | a[1] << 4 | a[2]) >= (e[0] << 8 | e[1] << 4 | e[2]);
                d = kEtcDistance[(b[3] >> 2 & 1) << 2 | (b[3] & 1) << 1 | (first ? 1 : 0)];
                for (int i = 0; i < 3; i++) { p[0][i] = a[i] * 17 + d; p[1][i] = a[i] * 17 - d; p[2][i] = e[i] * 17 + d; p[3][i] = e[i] * 17 - d; }
            }
            for (int y = 0; y < 4; y++) for (int x = 0; x < 4; x++) { const int *q = p[index(x, y)]; put(x, y, q[0], q[1], q[2]); }
            return;
        }
        if (outside(2)) {  // planar: a slope
            auto six = [](int v) { return v << 2 | v >> 4; };
            auto seven = [](int v) { return v << 1 | v >> 6; };
            const int o[3] = {six(b[0] >> 1 & 63), seven((b[0] & 1) << 6 | (b[1] >> 1 & 63)), six((b[1] & 1) << 5 | (b[2] & 0x18) | (b[2] & 3) << 1 | b[3] >> 7)};
            const int h[3] = {six((b[3] >> 2 & 31) << 1 | (b[3] & 1)), seven(b[4] >> 1), six((b[4] & 1) << 5 | b[5] >> 3)};
            const int v[3] = {six((b[5] & 7) << 3 | b[6] >> 5), seven((b[6] & 31) << 2 | b[7] >> 6), six(b[7] & 63)};
            for (int y = 0; y < 4; y++) for (int x = 0; x < 4; x++) {
                int q[3];
                for (int i = 0; i < 3; i++) q[i] = (x * (h[i] - o[i]) + y * (v[i] - o[i]) + 4 * o[i] + 2) >> 2;
                put(x, y, q[0], q[1], q[2]);
            }
            return;
        }
        for (int i = 0; i < 3; i++) { c[0][i] = base[i] << 3 | base[i] >> 2; c[1][i] = second[i] << 3 | second[i] >> 2; }
    }
    const int *table[2] = {kEtcMod[b[3] >> 5], kEtcMod[b[3] >> 2 & 7]};
    const bool flip = b[3] & 1;
    for (int y = 0; y < 4; y++) for (int x = 0; x < 4; x++) {
        const int half = (flip ? y : x) >> 1, i = index(x, y), m = table[half][i & 1] * (i & 2 ? -1 : 1);
        put(x, y, c[half][0] + m, c[half][1] + m, c[half][2] + m);
    }
}
inline void decodeAlpha(const uint8_t *b, uint8_t *out) {
    uint64_t bits = 0;
    for (int i = 2; i < 8; i++) bits = bits << 8 | b[i];
    const int8_t *table = kEac[b[1] & 15];
    const int times = b[1] >> 4;
    for (int i = 0; i < 16; i++) out[((i & 3) * 4 + (i >> 2)) * 4 + 3] = (uint8_t) clamp8(b[0] + table[bits >> (45 - 3 * i) & 7] * times);
}

inline void encodeRgb(const uint8_t *in, uint8_t *b) {
    long best = -1;
    for (int flip = 0; flip < 2; flip++) {
        int sum[2][3] = {};
        for (int y = 0; y < 4; y++) for (int x = 0; x < 4; x++) {
            const uint8_t *p = in + (y * 4 + x) * 4;
            for (int i = 0; i < 3; i++) sum[(flip ? y : x) >> 1][i] += p[i];
        }
        int five[2][3], c[2][3];
        bool near = true;
        for (int i = 0; i < 3; i++) {
            for (int s = 0; s < 2; s++) five[s][i] = (sum[s][i] * 31 + 1020) / 2040;  // eight pixels
            const int d = five[1][i] - five[0][i];
            near = near && d >= -4 && d <= 3;
        }
        uint8_t head[4];
        for (int i = 0; i < 3; i++) {
            if (near) {
                head[i] = (uint8_t) (five[0][i] << 3 | ((five[1][i] - five[0][i]) & 7));
                for (int s = 0; s < 2; s++) c[s][i] = five[s][i] << 3 | five[s][i] >> 2;
            } else {
                int four[2];
                for (int s = 0; s < 2; s++) { four[s] = (sum[s][i] * 15 + 1020) / 2040; c[s][i] = four[s] * 17; }
                head[i] = (uint8_t) (four[0] << 4 | four[1]);
            }
        }
        long error = 0;
        int chosen[2] = {};
        uint32_t bits = 0;
        for (int s = 0; s < 2; s++) {
            int off[8], where[8], n = 0;
            for (int y = 0; y < 4; y++) for (int x = 0; x < 4; x++) {
                if (((flip ? y : x) >> 1) != s) continue;
                const uint8_t *p = in + (y * 4 + x) * 4;
                off[n] = p[0] + p[1] + p[2] - c[s][0] - c[s][1] - c[s][2];  // three times how much lighter than the base
                long flat = 0;
                for (int i = 0; i < 3; i++) { const int d = p[i] - c[s][i]; flat += d * d; }
                error += flat;
                where[n++] = x * 4 + y;
            }
            long least = 0;
            uint32_t leastBits = 0;
            for (int t = 0; t < 8; t++) {
                const int a = kEtcMod[t][0], e = kEtcMod[t][1];
                long sumOf = 0;
                uint32_t some = 0;
                for (int k = 0; k < 8; k++) {  // |d - m|^2 over three channels = |d|^2 - 2*m*sum(d) + 3*m*m
                    const int o = off[k] < 0 ? -off[k] : off[k];
                    const bool far = 2 * o > 3 * (a + e);
                    const int m = far ? e : a;
                    sumOf += 3L * m * m - 2L * m * o;
                    some |= (uint32_t) far << where[k] | (uint32_t) (off[k] < 0) << (16 + where[k]);
                }
                if (t == 0 || sumOf < least) { least = sumOf; leastBits = some; chosen[s] = t; }
            }
            error += least;
            bits |= leastBits;
        }
        if (best >= 0 && error >= best) continue;
        best = error;
        head[3] = (uint8_t) (chosen[0] << 5 | chosen[1] << 2 | (near ? 2 : 0) | flip);
        memcpy(b, head, 4);
        for (int i = 0; i < 4; i++) b[4 + i] = (uint8_t) (bits >> (24 - 8 * i));
    }
}
inline void encodeAlpha(const uint8_t *in, uint8_t *b) {
    int a[16], lo = 255, hi = 0;
    for (int i = 0; i < 16; i++) { a[i] = in[((i & 3) * 4 + (i >> 2)) * 4 + 3]; lo = std::min(lo, a[i]); hi = std::max(hi, a[i]); }
    uint64_t bits = 0;
    if (lo == hi) {  // table 13 has a step of nothing
        b[0] = (uint8_t) lo;
        b[1] = 1 << 4 | 13;
        for (int i = 0; i < 16; i++) bits = bits << 3 | 4;
    } else {
        long best = -1;
        for (int t = 0; t < 16; t++) {
            const int8_t *table = kEac[t];
            const int span = table[7] - table[3], times = std::max(1, std::min(15, (hi - lo + span / 2) / span));
            const int base = clamp8((lo + hi - (table[7] + table[3]) * times + 1) / 2);
            long error = 0;
            uint64_t some = 0;
            for (int i = 0; i < 16; i++) {
                int least = 1 << 30, which = 0;
                for (int k = 0; k < 8; k++) {
                    const int d = clamp8(base + table[k] * times) - a[i];
                    if (d * d < least) { least = d * d; which = k; }
                }
                error += least;
                some = some << 3 | (uint64_t) which;
            }
            if (best >= 0 && error >= best) continue;
            best = error;
            bits = some;
            b[0] = (uint8_t) base;
            b[1] = (uint8_t) (times << 4 | t);
            if (!best) break;
        }
    }
    for (int i = 0; i < 6; i++) b[2 + i] = (uint8_t) (bits >> (40 - 8 * i));
}

inline size_t etcSize(int w, int h, bool alpha) { return (size_t) ((w + 3) / 4) * ((h + 3) / 4) * (alpha ? 16 : 8); }

inline Image decode(const uint8_t *data, int w, int h, bool alpha) {
    Image m{w, h, std::vector<uint8_t>((size_t) w * h * 4)};
    uint8_t block[64];
    for (int by = 0; by < h; by += 4) for (int bx = 0; bx < w; bx += 4) {
        if (alpha) { decodeAlpha(data, block); data += 8; } else for (int i = 0; i < 16; i++) block[i * 4 + 3] = 255;
        decodeRgb(data, block);
        data += 8;
        const int nw = std::min(4, w - bx), nh = std::min(4, h - by);
        for (int y = 0; y < nh; y++) memcpy(&m.px[((size_t) (by + y) * w + bx) * 4], block + y * 16, (size_t) nw * 4);
    }
    return m;
}
inline std::vector<uint8_t> encode(const Image &m, bool alpha) {
    std::vector<uint8_t> out(etcSize(m.w, m.h, alpha));
    uint8_t *to = out.data(), block[64];
    for (int by = 0; by < m.h; by += 4) for (int bx = 0; bx < m.w; bx += 4) {
        for (int y = 0; y < 4; y++) {
            const uint8_t *row = &m.px[(size_t) std::min(by + y, m.h - 1) * m.w * 4];
            for (int x = 0; x < 4; x++) memcpy(block + (y * 4 + x) * 4, row + (size_t) std::min(bx + x, m.w - 1) * 4, 4);
        }
        if (alpha) { encodeAlpha(block, to); to += 8; }
        encodeRgb(block, to);
        to += 8;
    }
    return out;
}

// Hair, leaves, fringes: a pixel is there or it isn't. Averaged, such edges would vanish in the distance.
inline bool cutout(const Image &m) {
    size_t clear = 0, solid = 0;
    const size_t n = (size_t) m.w * m.h;
    for (size_t i = 0; i < n; i++) { const int a = m.px[i * 4 + 3]; clear += a < 24; solid += a > 231; }
    return clear * 50 > n && solid * 50 > n && (clear + solid) * 5 > n * 4;
}
inline double covered(const Image &m) {
    size_t c = 0;
    const size_t n = (size_t) m.w * m.h;
    for (size_t i = 0; i < n; i++) c += m.px[i * 4 + 3] >= 128;
    return (double) c / n;
}
inline void keepCovered(Image &m, double wanted) {  // alpha scaled until as much as in the full size is above the middle
    size_t count[256] = {};
    const size_t n = (size_t) m.w * m.h;
    for (size_t i = 0; i < n; i++) count[m.px[i * 4 + 3]]++;
    size_t above = 0;
    int edge = 255;
    for (; edge > 1; edge--) { above += count[edge]; if (above >= wanted * n) break; }
    if (edge >= 128 || edge < 16) edge = edge >= 128 ? 128 : 16;  // never thinner than averaging makes it
    for (size_t i = 0; i < n; i++) m.px[i * 4 + 3] = (uint8_t) std::min(255, m.px[i * 4 + 3] * 128 / edge);
}

struct Curve {  // sRGB pixels are averaged by their light
    uint16_t light[256];
    uint8_t back[4097];
    Curve() {
        for (int i = 0; i < 256; i++) { const double v = i / 255.0; light[i] = (uint16_t) std::lround(65535 * (v <= 0.04045 ? v / 12.92 : std::pow((v + 0.055) / 1.055, 2.4))); }
        for (int i = 0; i <= 4096; i++) { const double v = i / 4096.0; back[i] = (uint8_t) std::lround(255 * (v <= 0.0031308 ? v * 12.92 : 1.055 * std::pow(v, 1 / 2.4) - 0.055)); }
    }
};

inline Image half(const Image &m, bool srgb, bool weighted) {
    static const Curve curve;
    Image o{std::max(1, m.w / 2), std::max(1, m.h / 2), {}};
    o.px.resize((size_t) o.w * o.h * 4);
    for (int y = 0; y < o.h; y++) {
        const uint8_t *r0 = &m.px[(size_t) std::min(2 * y, m.h - 1) * m.w * 4], *r1 = &m.px[(size_t) std::min(2 * y + 1, m.h - 1) * m.w * 4];
        uint8_t *to = &o.px[(size_t) y * o.w * 4];
        for (int x = 0; x < o.w; x++, to += 4) {
            const int x0 = std::min(2 * x, m.w - 1) * 4, x1 = std::min(2 * x + 1, m.w - 1) * 4;
            const uint8_t *p[4] = {r0 + x0, r0 + x1, r1 + x0, r1 + x1};
            const int a = p[0][3] + p[1][3] + p[2][3] + p[3][3];
            const bool heavy = weighted && a > 0;
            const uint32_t all = heavy ? (uint32_t) a : 4u;
            for (int i = 0; i < 3; i++) {
                uint32_t s = 0;
                for (const uint8_t *q : p) s += (srgb ? curve.light[q[i]] : q[i]) * (heavy ? q[3] : 1u);
                s = (s + all / 2) / all;
                to[i] = srgb ? curve.back[std::min<uint32_t>(4096, (s + 8) >> 4)] : (uint8_t) s;
            }
            to[3] = (uint8_t) ((a + 2) >> 2);
        }
    }
    return o;
}

// Sizes 1..count of a texture whose full size is given.
inline std::vector<std::vector<uint8_t>> chain(Image m, int count, bool alpha, bool srgb) {
    std::vector<std::vector<uint8_t>> out;
    const bool holes = alpha && cutout(m);
    const double wanted = holes ? covered(m) : 0;
    for (int i = 0; i < count; i++) {
        m = half(m, srgb, holes);
        if (holes) {
            Image kept = m;  // the next size is made from the plain average
            keepCovered(kept, wanted);
            out.push_back(encode(kept, alpha));
        } else out.push_back(encode(m, alpha));
    }
    return out;
}

}  // namespace fx::mip
