// Giant Clank's ammunition models, derived at run time (see ammo_models.hpp). MIT licensed.
#include "ammo_models.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <iterator>
#include <map>
#include <array>
#include <set>

#include "hudgfx.hpp"
#include "gcmod.hpp"

namespace gcmod {
namespace fs = std::filesystem;

namespace {

// ---- a small inflate (the algorithm of zlib's puff.c) and PNG reader: the port's textures are 8-bit PNGs, non-interlaced -------------------------
struct Bits {
    const std::uint8_t* p;
    std::size_t n, pos = 0;
    std::uint32_t buf = 0;
    int cnt = 0;
    bool bad = false;
    int bit() {
        if (cnt == 0) {
            if (pos >= n) { bad = true; return 0; }
            buf = p[pos++];
            cnt = 8;
        }
        const int b = static_cast<int>(buf & 1u);
        buf >>= 1;
        --cnt;
        return b;
    }
    int bits(int k) { int v = 0; for (int i = 0; i < k; ++i) v |= bit() << i; return v; }
};

struct Huff {
    std::uint16_t count[16] = {};
    std::uint16_t symbol[320] = {};
};

void huff_build(Huff& h, const std::uint16_t* len, int n) {
    std::memset(h.count, 0, sizeof h.count);
    for (int i = 0; i < n; ++i) ++h.count[len[i]];
    std::uint16_t offs[16] = {};
    for (int l = 1; l < 15; ++l) offs[l + 1] = static_cast<std::uint16_t>(offs[l] + h.count[l]);
    for (int i = 0; i < n; ++i) if (len[i]) h.symbol[offs[len[i]]++] = static_cast<std::uint16_t>(i);
}

int huff_decode(Bits& b, const Huff& h) {
    int code = 0, first = 0, index = 0;
    for (int len = 1; len <= 15; ++len) {
        code |= b.bit();
        const int count = h.count[len];
        if (code - count < first) return h.symbol[index + (code - first)];
        index += count;
        first += count;
        first <<= 1;
        code <<= 1;
        if (b.bad) return -1;
    }
    return -1;
}

bool inflate_raw(const std::uint8_t* src, std::size_t n, std::vector<std::uint8_t>& out) {
    static const std::uint16_t lbase[29] = {3, 4, 5, 6, 7, 8, 9, 10, 11, 13, 15, 17, 19, 23, 27, 31, 35, 43, 51, 59, 67, 83, 99, 115, 131, 163, 195, 227, 258};
    static const std::uint16_t lext[29] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 1, 1, 2, 2, 2, 2, 3, 3, 3, 3, 4, 4, 4, 4, 5, 5, 5, 5, 0};
    static const std::uint16_t dbase[30] = {1, 2, 3, 4, 5, 7, 9, 13, 17, 25, 33, 49, 65, 97, 129, 193, 257, 385, 513, 769, 1025, 1537, 2049, 3073, 4097, 6145, 8193, 12289, 16385, 24577};
    static const std::uint16_t dext[30] = {0, 0, 0, 0, 1, 1, 2, 2, 3, 3, 4, 4, 5, 5, 6, 6, 7, 7, 8, 8, 9, 9, 10, 10, 11, 11, 12, 12, 13, 13};
    Bits b{src, n};
    int last = 0;
    do {
        last = b.bit();
        const int type = b.bits(2);
        if (b.bad) return false;
        if (type == 0) {
            b.cnt = 0;
            if (b.pos + 4 > b.n) return false;
            const unsigned len = b.p[b.pos] | (b.p[b.pos + 1] << 8);
            b.pos += 4;
            if (b.pos + len > b.n) return false;
            out.insert(out.end(), b.p + b.pos, b.p + b.pos + len);
            b.pos += len;
        } else if (type == 1 || type == 2) {
            Huff lit, dist;
            if (type == 1) {
                std::uint16_t l[320];
                int i = 0;
                for (; i < 144; ++i) l[i] = 8;
                for (; i < 256; ++i) l[i] = 9;
                for (; i < 280; ++i) l[i] = 7;
                for (; i < 288; ++i) l[i] = 8;
                huff_build(lit, l, 288);
                for (i = 0; i < 30; ++i) l[i] = 5;
                huff_build(dist, l, 30);
            } else {
                static const int order[19] = {16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15};
                const int nlen = b.bits(5) + 257, ndist = b.bits(5) + 1, ncode = b.bits(4) + 4;
                if (nlen > 286 || ndist > 30) return false;
                std::uint16_t l[320] = {};
                for (int i = 0; i < ncode; ++i) l[order[i]] = static_cast<std::uint16_t>(b.bits(3));
                Huff lc;
                huff_build(lc, l, 19);
                std::uint16_t ll[320] = {};
                int idx = 0;
                while (idx < nlen + ndist) {
                    const int sym = huff_decode(b, lc);
                    if (sym < 0) return false;
                    if (sym < 16) { ll[idx++] = static_cast<std::uint16_t>(sym); continue; }
                    int rep, val = 0;
                    if (sym == 16) { if (idx == 0) return false; val = ll[idx - 1]; rep = 3 + b.bits(2); }
                    else if (sym == 17) rep = 3 + b.bits(3);
                    else rep = 11 + b.bits(7);
                    if (idx + rep > nlen + ndist) return false;
                    while (rep--) ll[idx++] = static_cast<std::uint16_t>(val);
                }
                huff_build(lit, ll, nlen);
                huff_build(dist, ll + nlen, ndist);
            }
            for (;;) {
                const int sym = huff_decode(b, lit);
                if (sym < 0) return false;
                if (sym < 256) { out.push_back(static_cast<std::uint8_t>(sym)); continue; }
                if (sym == 256) break;
                const int s = sym - 257;
                if (s >= 29) return false;
                const int len = lbase[s] + b.bits(lext[s]);
                const int ds = huff_decode(b, dist);
                if (ds < 0 || ds >= 30) return false;
                const std::size_t d = dbase[ds] + static_cast<std::size_t>(b.bits(dext[ds]));
                if (d > out.size()) return false;
                for (int i = 0; i < len; ++i) out.push_back(out[out.size() - d]);
            }
        } else {
            return false;
        }
        if (b.bad) return false;
    } while (!last);
    return true;
}

std::uint32_t be32(const std::uint8_t* p) { return (std::uint32_t(p[0]) << 24) | (std::uint32_t(p[1]) << 16) | (std::uint32_t(p[2]) << 8) | p[3]; }

struct Image {
    int w = 0, h = 0;
    std::vector<std::uint8_t> rgba;
};

bool read_file(const fs::path& p, std::vector<std::uint8_t>& out) {
    std::ifstream in(p, std::ios::binary);
    if (!in) return false;
    out.assign(std::istreambuf_iterator<char>(in), std::istreambuf_iterator<char>());
    return !out.empty();
}

bool read_png(const fs::path& path, Image& img) {
    std::vector<std::uint8_t> f;
    if (!read_file(path, f) || f.size() < 33 || std::memcmp(f.data(), "\x89PNG\r\n\x1a\n", 8) != 0) return false;
    std::vector<std::uint8_t> idat, plte, trns;
    int w = 0, h = 0, depth = 0, ctype = 0, interlace = 0;
    for (std::size_t pos = 8; pos + 12 <= f.size();) {
        const std::uint32_t n = be32(&f[pos]);
        const char* t = reinterpret_cast<const char*>(&f[pos + 4]);
        if (pos + 12 + n > f.size()) return false;
        const std::uint8_t* d = &f[pos + 8];
        if (!std::memcmp(t, "IHDR", 4)) { w = static_cast<int>(be32(d)); h = static_cast<int>(be32(d + 4)); depth = d[8]; ctype = d[9]; interlace = d[12]; }
        else if (!std::memcmp(t, "PLTE", 4)) plte.assign(d, d + n);
        else if (!std::memcmp(t, "tRNS", 4)) trns.assign(d, d + n);
        else if (!std::memcmp(t, "IDAT", 4)) idat.insert(idat.end(), d, d + n);
        pos += 12 + n;
    }
    if (w <= 0 || h <= 0 || w > 1024 || h > 1024 || depth != 8 || interlace != 0 || idat.size() < 6) return false;
    const int ch = ctype == 6 ? 4 : ctype == 2 ? 3 : ctype == 0 ? 1 : ctype == 4 ? 2 : ctype == 3 ? 1 : 0;
    if (ch == 0 || (ctype == 3 && plte.empty())) return false;
    std::vector<std::uint8_t> raw;
    if (!inflate_raw(idat.data() + 2, idat.size() - 2, raw)) return false;
    const std::size_t stride = static_cast<std::size_t>(w) * ch;
    if (raw.size() < (stride + 1) * h) return false;
    std::vector<std::uint8_t> pix(stride * h);
    for (int y = 0; y < h; ++y) {
        const int ft = raw[(stride + 1) * y];
        std::uint8_t* line = &pix[stride * y];
        const std::uint8_t* src = &raw[(stride + 1) * y + 1];
        const std::uint8_t* prev = y ? &pix[stride * (y - 1)] : nullptr;
        for (std::size_t i = 0; i < stride; ++i) {
            const int a = i >= static_cast<std::size_t>(ch) ? line[i - ch] : 0, up = prev ? prev[i] : 0, c = (prev && i >= static_cast<std::size_t>(ch)) ? prev[i - ch] : 0;
            int v = src[i];
            if (ft == 1) v += a;
            else if (ft == 2) v += up;
            else if (ft == 3) v += (a + up) / 2;
            else if (ft == 4) { const int p = a + up - c, pa = std::abs(p - a), pb = std::abs(p - up), pc = std::abs(p - c); v += (pa <= pb && pa <= pc) ? a : (pb <= pc ? up : c); }
            line[i] = static_cast<std::uint8_t>(v);
        }
    }
    img.w = w;
    img.h = h;
    img.rgba.assign(static_cast<std::size_t>(w) * h * 4, 255);
    for (int i = 0; i < w * h; ++i) {
        const std::uint8_t* s = &pix[static_cast<std::size_t>(i) * ch];
        std::uint8_t* o = &img.rgba[static_cast<std::size_t>(i) * 4];
        if (ctype == 6) std::memcpy(o, s, 4);
        else if (ctype == 2) std::memcpy(o, s, 3);
        else if (ctype == 0) o[0] = o[1] = o[2] = s[0];
        else if (ctype == 4) { o[0] = o[1] = o[2] = s[0]; o[3] = s[1]; }
        else {
            const std::size_t e = s[0];
            if (e * 3 + 2 >= plte.size()) return false;
            o[0] = plte[e * 3]; o[1] = plte[e * 3 + 1]; o[2] = plte[e * 3 + 2];
            o[3] = e < trns.size() ? trns[e] : 255;
        }
    }
    return true;
}

// ---- the edits -----------------------------------------------------------------------------------------------------------------------------

// Blue, with the texture's own number of colours and its own variety. Every distinct colour of the texture becomes its own blue (a one-to-one map, so the
// count of distinct colours stays; a collision is nudged), by its hue, saturation and value: the greys (steel) turn steel-blue, and each saturated hue
// keeps its own place in the blue family (green -> blue, brown/orange -> royal blue, yellow -> deeper blue, red -> cyan), so panels, trims and accents
// stay apart as they are in the game's own texture instead of one blue scaled darker and lighter.
struct Hsv { float h, s, v; };   // h in degrees, s and v 0..1

Hsv to_hsv(const std::uint8_t* p) {
    const float r = p[0] / 255.0f, g = p[1] / 255.0f, b = p[2] / 255.0f;
    const float mx = std::max({r, g, b}), mn = std::min({r, g, b}), d = mx - mn;
    float h = 0.0f;
    if (d > 1e-6f) {
        if (mx == r) h = 60.0f * std::fmod((g - b) / d, 6.0f);
        else if (mx == g) h = 60.0f * ((b - r) / d + 2.0f);
        else h = 60.0f * ((r - g) / d + 4.0f);
        if (h < 0.0f) h += 360.0f;
    }
    return {h, mx > 1e-6f ? d / mx : 0.0f, mx};
}

void from_hsv(const Hsv& c, int out[3]) {
    const float h = std::fmod(c.h, 360.0f) / 60.0f, ch = c.v * c.s, x = ch * (1.0f - std::fabs(std::fmod(h, 2.0f) - 1.0f)), m = c.v - ch;
    float r = 0, g = 0, b = 0;
    if (h < 1) { r = ch; g = x; } else if (h < 2) { r = x; g = ch; } else if (h < 3) { g = ch; b = x; }
    else if (h < 4) { g = x; b = ch; } else if (h < 5) { r = x; b = ch; } else { r = ch; b = x; }
    out[0] = static_cast<int>((r + m) * 255.0f + 0.5f);
    out[1] = static_cast<int>((g + m) * 255.0f + 0.5f);
    out[2] = static_cast<int>((b + m) * 255.0f + 0.5f);
}

float lerpf(float a, float b, float t) { return a + (b - a) * t; }

// Where each hue of the game's texture goes (degrees in, degrees out; piecewise linear around the circle).
float blue_hue(float h) {
    static const float in[] = {0, 25, 60, 120, 180, 240, 300, 360}, out[] = {192, 226, 218, 212, 200, 232, 250, 192};
    for (int k = 0; k < 7; ++k)
        if (h <= in[k + 1]) return lerpf(out[k], out[k + 1], (h - in[k]) / (in[k + 1] - in[k]));
    return out[0];
}

// before / after: the number of distinct colours (for the log).
void recolor_blue(Image& img, int& before, int& after) {
    std::map<std::uint32_t, std::array<std::uint8_t, 3>> to;   // original colour -> its blue
    std::set<std::uint32_t> used;
    auto key_of = [](const std::uint8_t* p) { return (std::uint32_t(p[0]) << 16) | (std::uint32_t(p[1]) << 8) | std::uint32_t(p[2]); };
    for (int i = 0; i < img.w * img.h; ++i) {
        const std::uint8_t* p = &img.rgba[static_cast<std::size_t>(i) * 4];
        const std::uint32_t k = key_of(p);
        if (to.count(k)) continue;
        const Hsv c = to_hsv(p);
        const float chroma = std::clamp((c.s - 0.08f) / 0.17f, 0.0f, 1.0f);   // 0: a grey, 1: a colour
        Hsv n;
        n.h = lerpf(214.0f, blue_hue(c.h), chroma);
        n.s = lerpf(0.52f, std::clamp(c.s * 1.1f + 0.08f, 0.0f, 1.0f), chroma);
        n.v = std::clamp(lerpf(c.v * 0.93f, c.v * 0.97f + 0.03f, chroma), 0.0f, 1.0f);
        int rgb[3];
        from_hsv(n, rgb);
        for (int tries = 0; tries < 200; ++tries) {   // two colours must not share a blue
            const std::uint32_t key = (std::uint32_t(rgb[0]) << 16) | (std::uint32_t(rgb[1]) << 8) | std::uint32_t(rgb[2]);
            if (used.insert(key).second) break;
            const int step = tries / 2 + 1;
            rgb[tries % 3] = std::clamp(rgb[tries % 3] + ((tries / 3) % 2 ? -step : step), 0, 255);
        }
        to[k] = {static_cast<std::uint8_t>(rgb[0]), static_cast<std::uint8_t>(rgb[1]), static_cast<std::uint8_t>(rgb[2])};
    }
    before = static_cast<int>(to.size());
    for (int i = 0; i < img.w * img.h; ++i) {
        std::uint8_t* p = &img.rgba[static_cast<std::size_t>(i) * 4];
        const auto& c = to[key_of(p)];
        p[0] = c[0]; p[1] = c[1]; p[2] = c[2];
    }
    after = static_cast<int>(used.size());
}

// Prints the picture over `img` in black ink: its coverage (alpha) blends the texel to the ink. The picture is a `size` x `size` texel square centred at
// (cx, cy), turned clockwise by `degrees` (90: up becomes right); only texels in [x0..x1] x [y0..y1] are written, and only
// those with x <= x_limit (the model mirrors the texture there).
void print_picture(Image& img, const AmmoPictogram& pic, float cx, float cy, float size, float degrees, int x0, int x1, int y0, int y1, float x_limit) {
    if (pic.w <= 0 || pic.h <= 0 || pic.rgba.size() < static_cast<std::size_t>(pic.w) * pic.h * 4) return;
    const std::uint8_t ink[3] = {8, 10, 22};
    const float ca = std::cos(degrees * 3.14159265f / 180.0f), sa = std::sin(degrees * 3.14159265f / 180.0f);
    for (int y = y0; y <= y1; ++y)
        for (int x = x0; x <= x1; ++x) {
            if (x + 0.5f > x_limit) continue;
            const float dx = x + 0.5f - cx, dy = y + 0.5f - cy;
            const float u = (dx * ca + dy * sa) / size + 0.5f, v = (-dx * sa + dy * ca) / size + 0.5f;
            if (u < 0.0f || u >= 1.0f || v < 0.0f || v >= 1.0f) continue;
            const float su = u, sv = v;
            const int sx = std::min(pic.w - 1, static_cast<int>(su * pic.w)), sy = std::min(pic.h - 1, static_cast<int>(sv * pic.h));
            const float cov = pic.rgba[(static_cast<std::size_t>(sy) * pic.w + sx) * 4 + 3] / 255.0f;
            std::uint8_t* p = &img.rgba[(static_cast<std::size_t>(y) * img.w + x) * 4];
            for (int c = 0; c < 3; ++c) p[c] = static_cast<std::uint8_t>(p[c] * (1.0f - cov) + ink[c] * cov + 0.5f);
        }
}

// The Bomb Glove ammo's pictogram (a bomb, in the half of the front panel's UV island at the left of the texture: x 0..24, the island is mirrored about x 24.5
// by the model) is painted out with the panel's own gradient (the column at x 8 of each row), and the ring ball is printed in its place.
// Region measured from the level's moby_0052 texture and the model's UVs (research/findings/112).
void swap_bomb_for_pictogram(Image& img, const AmmoPictogram& pic) {
    if (img.w != 64 || img.h != 64) return;
    constexpr int kX0 = 9, kX1 = 24, kRows = 44;
    for (int y = 0; y < kRows; ++y) {
        const std::uint8_t* ref = &img.rgba[(static_cast<std::size_t>(y) * 64 + 8) * 4];
        for (int x = kX0; x <= kX1; ++x) std::memcpy(&img.rgba[(static_cast<std::size_t>(y) * 64 + x) * 4], ref, 4);
    }
    print_picture(img, pic, 24.5f, 22.0f, 30.0f, 0.0f, kX0, kX1, 0, kRows - 1, 25.0f);
}

// The rocket Giant Clank fires keeps its own texture; our rocket is printed on the body, which is one diagonal band of the 64 x 64 texture (tail at the
// top left, nose at the bottom right), the picture turned to point along it.
void print_rocket_on_body(Image& img, const AmmoPictogram& pic) {
    if (img.w != 64 || img.h != 64) return;
    print_picture(img, pic, 30.5f, 30.0f, 19.0f, 135.0f, 0, 63, 0, 63, 1000.0f);
}

// ---- the glb: the mesh stays the game's, only the texture's name changes (and, for the rocket, its pose) ------------------------------------
struct Glb {
    std::string json;
    std::vector<std::uint8_t> bin;
};

bool read_glb(const fs::path& path, Glb& g) {
    std::vector<std::uint8_t> f;
    if (!read_file(path, f) || f.size() < 28 || std::memcmp(f.data(), "glTF", 4) != 0) return false;
    const std::uint32_t jl = f[12] | (f[13] << 8) | (f[14] << 16) | (std::uint32_t(f[15]) << 24);
    if (20 + std::size_t(jl) + 8 > f.size() || std::memcmp(&f[16], "JSON", 4) != 0) return false;
    g.json.assign(reinterpret_cast<const char*>(&f[20]), jl);
    const std::size_t b0 = 20 + jl;
    const std::uint32_t bl = f[b0] | (f[b0 + 1] << 8) | (f[b0 + 2] << 16) | (std::uint32_t(f[b0 + 3]) << 24);
    if (b0 + 8 + bl > f.size()) return false;
    g.bin.assign(f.begin() + static_cast<std::ptrdiff_t>(b0 + 8), f.begin() + static_cast<std::ptrdiff_t>(b0 + 8 + bl));
    return true;
}

bool write_glb(const fs::path& path, Glb g) {
    while (g.json.size() % 4) g.json.push_back(' ');
    while (g.bin.size() % 4) g.bin.push_back(0);
    auto le32 = [](std::vector<std::uint8_t>& o, std::uint32_t v) { for (int i = 0; i < 4; ++i) o.push_back(static_cast<std::uint8_t>(v >> (8 * i))); };
    std::vector<std::uint8_t> o = {'g', 'l', 'T', 'F'};
    le32(o, 2);
    le32(o, static_cast<std::uint32_t>(12 + 8 + g.json.size() + 8 + g.bin.size()));
    le32(o, static_cast<std::uint32_t>(g.json.size()));
    o.insert(o.end(), {'J', 'S', 'O', 'N'});
    o.insert(o.end(), g.json.begin(), g.json.end());
    le32(o, static_cast<std::uint32_t>(g.bin.size()));
    o.insert(o.end(), {'B', 'I', 'N', 0});
    o.insert(o.end(), g.bin.begin(), g.bin.end());
    std::error_code ec;
    fs::create_directories(path.parent_path(), ec);
    std::ofstream f(path, std::ios::binary | std::ios::trunc);
    if (!f) return false;
    f.write(reinterpret_cast<const char*>(o.data()), static_cast<std::streamsize>(o.size()));
    return static_cast<bool>(f);
}

bool replace_text(std::string& s, const std::string& from, const std::string& to) {
    const std::size_t at = s.find(from);
    if (at == std::string::npos) return false;
    s.replace(at, from.size(), to);
    return true;
}

// Stands the level-15 rocket upright: its nose (+x) up (+z), its base at z 0, scaled by `k` (positions and the accessor's min and max; normals turned only).
bool stand_up(Glb& g, float k) {
    if (g.json.find("\"POSITION\":0") == std::string::npos || g.json.find("\"NORMAL\":1") == std::string::npos) return false;
    const std::size_t ca = g.json.find("\"count\":");
    if (ca == std::string::npos) return false;
    const int n = std::atoi(g.json.c_str() + ca + 8);
    if (n <= 0 || g.bin.size() < static_cast<std::size_t>(n) * 24) return false;
    float* pos = reinterpret_cast<float*>(g.bin.data());
    float* nrm = pos + static_cast<std::size_t>(n) * 3;
    float xmin = pos[0];
    for (int i = 0; i < n; ++i) xmin = std::min(xmin, pos[i * 3]);
    float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
    for (int i = 0; i < n; ++i) {
        const float x = pos[i * 3], y = pos[i * 3 + 1], z = pos[i * 3 + 2];
        const float np[3] = {-z * k, y * k, (x - xmin) * k};   // a turn of -90 degrees about y: +x becomes +z
        for (int c = 0; c < 3; ++c) { pos[i * 3 + c] = np[c]; lo[c] = std::min(lo[c], np[c]); hi[c] = std::max(hi[c], np[c]); }
        const float nx = nrm[i * 3], ny = nrm[i * 3 + 1], nz = nrm[i * 3 + 2];
        nrm[i * 3] = -nz; nrm[i * 3 + 1] = ny; nrm[i * 3 + 2] = nx;
    }
    auto arr = [](const float* v) { char b[160]; std::snprintf(b, sizeof b, "[%.9g,%.9g,%.9g]", static_cast<double>(v[0]), static_cast<double>(v[1]), static_cast<double>(v[2])); return std::string(b); };
    for (const char* key : {"\"min\":[", "\"max\":["}) {
        const std::size_t at = g.json.find(key);
        if (at == std::string::npos) return false;
        const std::size_t open = at + std::strlen(key) - 1, close = g.json.find(']', open);
        if (close == std::string::npos) return false;
        g.json.replace(open, close - open + 1, arr(key[2] == 'i' ? lo : hi));
    }
    return true;
}

std::string notes;   // what the last derivation did (the colour counts)

bool make_model(const fs::path& level, const std::string& moby, const std::string& tex_name, const std::string& new_tex, const fs::path& plugin_dir, const std::string& out_rel,
                bool blue, int swap, const AmmoPictogram* pic, float stand_up_scale, std::string& why) {
    Glb g;
    if (!read_glb(level / "mobys" / ("moby_" + moby + ".glb"), g)) { why = "cannot read moby_" + moby + ".glb"; return false; }
    Image img;
    if (!read_png(level / "textures" / (tex_name + ".png"), img)) { why = "cannot read texture " + tex_name; return false; }
    int before = 0, after = 0;
    if (blue) {
        recolor_blue(img, before, after);
        notes += tex_name + ": " + std::to_string(before) + " colours, " + std::to_string(after) + " after; ";
    }
    if (pic && swap == 1) swap_bomb_for_pictogram(img, *pic);
    if (pic && swap == 2) print_rocket_on_body(img, *pic);
    if (!replace_text(g.json, "../textures/" + tex_name + ".png", "../textures/" + new_tex + ".png")) { why = "moby_" + moby + ".glb does not name " + tex_name; return false; }
    if (stand_up_scale > 0.0f && !stand_up(g, stand_up_scale)) { why = "cannot stand moby_" + moby + " up"; return false; }
    std::error_code ec;
    fs::create_directories(plugin_dir / "gc" / "textures", ec);
    if (!hudgfx_write_png((plugin_dir / "gc" / "textures" / (new_tex + ".png")).string(), img.w, img.h, img.rgba)) { why = "cannot write " + new_tex + ".png"; return false; }
    if (!write_glb(plugin_dir / out_rel, g)) { why = "cannot write " + out_rel; return false; }
    return true;
}

// ---- the HUD pictures: a 32 x 32 picture of each model, as the game's HUD shows the ammunition models of its other weapons ---------------------------

struct Mesh {
    std::vector<float> pos, nrm, uv;
    std::vector<std::uint32_t> idx;
};

// The port's glb layout: POSITION, NORMAL (vec3), TEXCOORD_0 (vec2), COLOR_0 (vec4), the light slot (scalar), then the indices (u32), in this order in one buffer.
bool read_mesh(const Glb& g, Mesh& m) {
    const std::size_t ca = g.json.find("\"count\":");
    if (ca == std::string::npos) return false;
    // the indices: 32-bit (the port's own models) or 16-bit (the parts this mod writes for fewer than 65536 vertices), after the other attributes
    std::size_t ci = g.json.find("\"componentType\":5125,\"count\":");
    std::size_t isz = 4;
    std::size_t marker = std::strlen("\"componentType\":5125,\"count\":");
    if (ci == std::string::npos) { ci = g.json.find("\"componentType\":5123,\"count\":"); isz = 2; }
    if (ci == std::string::npos) return false;
    const std::size_t n = static_cast<std::size_t>(std::atoi(g.json.c_str() + ca + 8)), k = static_cast<std::size_t>(std::atoi(g.json.c_str() + ci + marker));
    const std::size_t need = n * (12 + 12 + 8 + 16 + 4) + k * isz;
    if (n == 0 || k == 0 || k % 3 != 0 || g.bin.size() < need) return false;
    const std::uint8_t* b = g.bin.data();
    m.pos.resize(n * 3); m.nrm.resize(n * 3); m.uv.resize(n * 2); m.idx.resize(k);
    std::memcpy(m.pos.data(), b, n * 12);
    std::memcpy(m.nrm.data(), b + n * 12, n * 12);
    std::memcpy(m.uv.data(), b + n * 24, n * 8);
    const std::uint8_t* ix = b + n * (12 + 12 + 8 + 16 + 4);
    for (std::size_t i = 0; i < k; ++i) {
        if (isz == 4) { std::uint32_t v; std::memcpy(&v, ix + i * 4, 4); m.idx[i] = v; }
        else { std::uint16_t v; std::memcpy(&v, ix + i * 2, 2); m.idx[i] = v; }
    }
    for (std::uint32_t i : m.idx) if (i >= n) return false;
    return true;
}

// The camera looks along +y; the model is turned by `yaw` about z (degrees), then tipped by `pitch` (the top toward the camera). The result is `size` x `size`
// RGBA8 (alpha = coverage), the model centred and filling the square, lit from the upper left front.
bool render_picture(const Mesh& m, const Image& tex, float yaw_deg, float pitch_deg, int size, std::vector<std::uint8_t>& out) {
    constexpr int kSs = 8;
    const int S = size * kSs;
    const float yaw = yaw_deg * 3.14159265f / 180.0f, pitch = pitch_deg * 3.14159265f / 180.0f;
    const float cy = std::cos(yaw), sy = std::sin(yaw), cp = std::cos(pitch), sp = std::sin(pitch);
    const std::size_t n = m.pos.size() / 3;
    std::vector<float> P(n * 3), N(n * 3);
    float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
    for (std::size_t i = 0; i < n; ++i) {
        for (int pass = 0; pass < 2; ++pass) {
            const float* s = pass == 0 ? &m.pos[i * 3] : &m.nrm[i * 3];
            float x = s[0] * cy - s[1] * sy, y = s[0] * sy + s[1] * cy, z = s[2];
            const float y2 = y * cp - z * sp, z2 = y * sp + z * cp;
            float* d = pass == 0 ? &P[i * 3] : &N[i * 3];
            d[0] = x; d[1] = y2; d[2] = z2;
        }
        for (int c = 0; c < 3; ++c) { lo[c] = std::min(lo[c], P[i * 3 + c]); hi[c] = std::max(hi[c], P[i * 3 + c]); }
    }
    const float ext = std::max(hi[0] - lo[0], hi[2] - lo[2]);
    if (ext <= 0.0f) return false;
    const float k = 0.94f * S / ext, mx = 0.5f * (lo[0] + hi[0]), mz = 0.5f * (lo[2] + hi[2]);
    std::vector<float> depth(static_cast<std::size_t>(S) * S, 1e30f), col(static_cast<std::size_t>(S) * S * 3, 0.0f);
    std::vector<std::uint8_t> cov(static_cast<std::size_t>(S) * S, 0);
    const float L[3] = {-0.4f, -0.6f, 0.7f};
    const float ln = std::sqrt(L[0] * L[0] + L[1] * L[1] + L[2] * L[2]);
    for (std::size_t t = 0; t + 2 < m.idx.size(); t += 3) {
        const std::uint32_t v[3] = {m.idx[t], m.idx[t + 1], m.idx[t + 2]};
        float X[3], Y[3], Z[3];
        for (int c = 0; c < 3; ++c) { X[c] = S * 0.5f + (P[v[c] * 3] - mx) * k; Y[c] = S * 0.5f - (P[v[c] * 3 + 2] - mz) * k; Z[c] = P[v[c] * 3 + 1]; }
        const float den = (Y[1] - Y[2]) * (X[0] - X[2]) + (X[2] - X[1]) * (Y[0] - Y[2]);
        if (std::fabs(den) < 1e-9f) continue;
        const int x0 = std::max(0, static_cast<int>(std::floor(std::min({X[0], X[1], X[2]})))), x1 = std::min(S - 1, static_cast<int>(std::ceil(std::max({X[0], X[1], X[2]}))));
        const int y0 = std::max(0, static_cast<int>(std::floor(std::min({Y[0], Y[1], Y[2]})))), y1 = std::min(S - 1, static_cast<int>(std::ceil(std::max({Y[0], Y[1], Y[2]}))));
        for (int yy = y0; yy <= y1; ++yy)
            for (int xx = x0; xx <= x1; ++xx) {
                const float px = xx + 0.5f, py = yy + 0.5f;
                const float l0 = ((Y[1] - Y[2]) * (px - X[2]) + (X[2] - X[1]) * (py - Y[2])) / den, l1 = ((Y[2] - Y[0]) * (px - X[2]) + (X[0] - X[2]) * (py - Y[2])) / den, l2 = 1.0f - l0 - l1;
                if (l0 < 0 || l1 < 0 || l2 < 0) continue;
                const float z = l0 * Z[0] + l1 * Z[1] + l2 * Z[2];
                const std::size_t at = static_cast<std::size_t>(yy) * S + xx;
                if (z >= depth[at]) continue;
                depth[at] = z;
                const float u = l0 * m.uv[v[0] * 2] + l1 * m.uv[v[1] * 2] + l2 * m.uv[v[2] * 2], w = l0 * m.uv[v[0] * 2 + 1] + l1 * m.uv[v[1] * 2 + 1] + l2 * m.uv[v[2] * 2 + 1];
                const int tx = ((static_cast<int>(std::floor(u * tex.w)) % tex.w) + tex.w) % tex.w, ty = ((static_cast<int>(std::floor(w * tex.h)) % tex.h) + tex.h) % tex.h;
                const std::uint8_t* tp = &tex.rgba[(static_cast<std::size_t>(ty) * tex.w + tx) * 4];
                float nx = l0 * N[v[0] * 3] + l1 * N[v[1] * 3] + l2 * N[v[2] * 3], ny = l0 * N[v[0] * 3 + 1] + l1 * N[v[1] * 3 + 1] + l2 * N[v[2] * 3 + 1], nz = l0 * N[v[0] * 3 + 2] + l1 * N[v[1] * 3 + 2] + l2 * N[v[2] * 3 + 2];
                const float nl = std::sqrt(nx * nx + ny * ny + nz * nz);
                if (nl > 1e-6f) { nx /= nl; ny /= nl; nz /= nl; }
                if (ny > 0.0f) { nx = -nx; ny = -ny; nz = -nz; }   // a back face seen through the inside: lit as the side facing the camera
                const float shade = std::clamp(0.62f + 0.55f * std::max(0.0f, (nx * L[0] + ny * L[1] + nz * L[2]) / ln), 0.0f, 1.2f);
                for (int c = 0; c < 3; ++c) col[at * 3 + c] = std::min(255.0f, tp[c] * shade);
                cov[at] = 1;
            }
    }
    out.assign(static_cast<std::size_t>(size) * size * 4, 0);
    for (int y = 0; y < size; ++y)
        for (int x = 0; x < size; ++x) {
            float sum[3] = {0, 0, 0};
            int n_cov = 0;
            for (int j = 0; j < kSs; ++j)
                for (int i = 0; i < kSs; ++i) {
                    const std::size_t at = static_cast<std::size_t>(y * kSs + j) * S + (x * kSs + i);
                    if (!cov[at]) continue;
                    ++n_cov;
                    for (int c = 0; c < 3; ++c) sum[c] += col[at * 3 + c];
                }
            std::uint8_t* o = &out[(static_cast<std::size_t>(y) * size + x) * 4];
            if (n_cov == 0) continue;
            for (int c = 0; c < 3; ++c) o[c] = static_cast<std::uint8_t>(sum[c] / n_cov + 0.5f);
            o[3] = static_cast<std::uint8_t>(255.0f * n_cov / (kSs * kSs) + 0.5f);
        }
    return true;
}

// 255 colours (index 0 is transparent) by median cut over colour and coverage; the palette's alpha is 0..128 as the game's HUD banks hold it.
void quantize(const std::vector<std::uint8_t>& rgba, int pixels, HudPicture& out) {
    struct Box { std::vector<int> px; };
    std::vector<Box> boxes(1);
    out.texels.assign(static_cast<std::size_t>(pixels), 0);
    for (int i = 0; i < pixels; ++i) if (rgba[static_cast<std::size_t>(i) * 4 + 3] >= 16) boxes[0].px.push_back(i);
    while (boxes.size() < 255) {
        int pick = -1, chan = 0;
        float best = 0.0f;
        for (std::size_t b = 0; b < boxes.size(); ++b) {
            if (boxes[b].px.size() < 2) continue;
            for (int c = 0; c < 4; ++c) {
                int lo = 255, hi = 0;
                for (int i : boxes[b].px) { const int v = rgba[static_cast<std::size_t>(i) * 4 + c]; lo = std::min(lo, v); hi = std::max(hi, v); }
                const float range = static_cast<float>(hi - lo) * (c == 3 ? 0.6f : 1.0f);
                if (range * std::sqrt(static_cast<float>(boxes[b].px.size())) > best) { best = range * std::sqrt(static_cast<float>(boxes[b].px.size())); pick = static_cast<int>(b); chan = c; }
            }
        }
        if (pick < 0 || best <= 0.0f) break;
        std::vector<int> v = boxes[static_cast<std::size_t>(pick)].px;
        std::sort(v.begin(), v.end(), [&](int a, int b) { return rgba[static_cast<std::size_t>(a) * 4 + chan] < rgba[static_cast<std::size_t>(b) * 4 + chan]; });
        Box a, c;
        a.px.assign(v.begin(), v.begin() + static_cast<std::ptrdiff_t>(v.size() / 2));
        c.px.assign(v.begin() + static_cast<std::ptrdiff_t>(v.size() / 2), v.end());
        boxes[static_cast<std::size_t>(pick)] = std::move(a);
        boxes.push_back(std::move(c));
    }
    std::memset(out.palette, 0, sizeof out.palette);
    for (std::size_t b = 0; b < boxes.size(); ++b) {
        double sum[4] = {0, 0, 0, 0};
        for (int i : boxes[b].px) for (int c = 0; c < 4; ++c) sum[c] += rgba[static_cast<std::size_t>(i) * 4 + c];
        const double n = static_cast<double>(boxes[b].px.size());
        if (n == 0) continue;
        for (int c = 0; c < 3; ++c) out.palette[b + 1][c] = static_cast<std::uint8_t>(sum[c] / n + 0.5);
        out.palette[b + 1][3] = static_cast<std::uint8_t>(std::min(128.0, sum[3] / n * 128.0 / 255.0 + 0.5));
        for (int i : boxes[b].px) out.texels[static_cast<std::size_t>(i)] = static_cast<std::uint8_t>(b + 1);
    }
    out.ok = true;
}

constexpr const char* kVersion = "ammo-models-6 cannon blue (colour count kept), rockets own texture + icon, bomb x9..24 y0..43 swapped, rocket b k0.75";

}  // namespace

bool ammo_models_derive(const fs::path& plugin_dir, const fs::path& data_dir, const std::string& version, const AmmoPictogram& cannon_pic, const AmmoPictogram& rocket_pic, std::string& why) {
    std::error_code ec;
    const fs::path l1 = data_dir / "port" / version / "level_01", l15 = data_dir / "port" / version / "level_15";
    const fs::path stamp = plugin_dir / "gc" / "ammo" / "ready.txt";
    std::uint64_t pic_sum = 0;
    for (std::uint8_t b : cannon_pic.rgba) pic_sum = pic_sum * 131 + b;
    for (std::uint8_t b : rocket_pic.rgba) pic_sum = pic_sum * 131 + b;
    const std::string want = std::string(kVersion) + "\n" + std::to_string(fs::file_size(l1 / "mobys" / "moby_226.glb", ec)) + "\n" +
                             std::to_string(fs::file_size(l15 / "mobys" / "moby_256.glb", ec)) + "\n" + std::to_string(pic_sum) + "\n";
    std::string have;
    { std::ifstream in(stamp); std::getline(in, have, '\0'); }
    bool all = have == want;
    for (const char* f : {kAmmoCannonGlb, kAmmoRocketsGlb}) all = all && fs::exists(plugin_dir / f, ec);
    if (all) return true;
    bool ok = make_model(l1, "226", "moby_0052", "gcammo_cannon", plugin_dir, kAmmoCannonGlb, true, 1, &cannon_pic, 0.0f, why) &&
              make_model(l15, "256", "moby_0057", "gcammo_rockets", plugin_dir, kAmmoRocketsGlb, false, 2, &rocket_pic, 0.75f, why);
    if (ok) {
        std::ofstream(stamp) << want;
        why = notes;
        for (const char* old : {"gc/ammo/ammo_rockets_a.glb", "gc/ammo/ammo_rockets_b.glb", "gc/textures/gcammo_rockets_a.png", "gc/textures/gcammo_rockets_b.png"}) fs::remove(plugin_dir / old, ec);
    } else fs::remove(stamp, ec);
    return ok;
}

// A picture of a derived model, as the game's HUD shows the ammunition of its other weapons: the model seen from the front, tight in a 32 x 32 square.
bool render_model_picture(const fs::path& plugin_dir, const char* glb_rel, const char* tex_name, float yaw, float pitch, HudPicture& out) {
    Glb g;
    Mesh m;
    Image img;
    if (!read_glb(plugin_dir / glb_rel, g) || !read_mesh(g, m)) return false;
    if (!read_png(plugin_dir / "gc" / "textures" / (std::string(tex_name) + ".png"), img)) return false;
    std::vector<std::uint8_t> rgba;
    if (!render_picture(m, img, yaw, pitch, HudPicture::kSize, rgba)) return false;
    quantize(rgba, HudPicture::kSize * HudPicture::kSize, out);
    return out.ok;
}

bool ammo_hud_pictures(const fs::path& plugin_dir, HudPicture& cannon, HudPicture& rockets) {
    const char* dev = dev_env("GC_DEBUG_AMMOPIC");   // developers: "cannon yaw,pitch,rockets yaw"
    float yaw_c = 270.0f, yaw_r = 0.0f, pitch = 0.0f;   // the sides with the printed pictogram face the camera
    if (dev) { std::sscanf(dev, "%f,%f,%f", &yaw_c, &pitch, &yaw_r); }
    const bool a = render_model_picture(plugin_dir, kAmmoCannonGlb, "gcammo_cannon", yaw_c, pitch, cannon);
    const bool b = render_model_picture(plugin_dir, kAmmoRocketsGlb, "gcammo_rockets", yaw_r, pitch, rockets);
    if (dev) {   // developers: the pictures at 8x next to the models
        for (int which = 0; which < 2; ++which) {
            const HudPicture& p = which ? rockets : cannon;
            if (!p.ok) continue;
            std::vector<std::uint8_t> big(static_cast<std::size_t>(256) * 256 * 4);
            for (int y = 0; y < 256; ++y)
                for (int x = 0; x < 256; ++x) {
                    const std::uint8_t idx = p.texels[static_cast<std::size_t>(y / 8) * HudPicture::kSize + x / 8];
                    std::uint8_t* o = &big[(static_cast<std::size_t>(y) * 256 + x) * 4];
                    const float al = std::min(1.0f, p.palette[idx][3] / 128.0f);
                    for (int c = 0; c < 3; ++c) o[c] = static_cast<std::uint8_t>(p.palette[idx][c] * al + 40 * (1.0f - al));
                    o[3] = 255;
                }
            hudgfx_write_png((plugin_dir / (which ? "gc_pic_rockets.png" : "gc_pic_cannon.png")).string(), 256, 256, big);
        }
    }
    return a && b;
}

bool ammo_quantize_rgba(const std::vector<std::uint8_t>& rgba, HudPicture& out) {
    if (rgba.size() != static_cast<std::size_t>(HudPicture::kSize) * HudPicture::kSize * 4) return false;
    quantize(rgba, HudPicture::kSize * HudPicture::kSize, out);
    return out.ok;
}

// The charge's picture: the head model (mod.cpp derive_charge_head) rendered like the ammunition models. The texture's name is the one the part names.
bool ammo_charge_pictures(const fs::path& plugin_dir, std::vector<std::uint8_t>& rgba, HudPicture& box) {
    Glb g;
    Mesh m;
    Image img;
    if (!read_glb(plugin_dir / kAmmoChargeGlb, g) || !read_mesh(g, m)) return false;
    const std::string key = "../textures/";
    const std::size_t at = g.json.find(key);
    if (at == std::string::npos) return false;
    const std::size_t end = g.json.find('"', at);
    std::string name = g.json.substr(at + key.size(), end - at - key.size());
    if (name.size() > 4 && name.compare(name.size() - 4, 4, ".png") == 0) name.resize(name.size() - 4);
    if (!read_png(plugin_dir / "gc" / "textures" / (name + ".png"), img)) return false;
    float yaw = 270.0f, pitch = 0.0f;
    if (const char* dev = dev_env("GC_DEBUG_HEADPIC")) std::sscanf(dev, "%f,%f", &yaw, &pitch);   // developers: "yaw,pitch" of the head render
    if (!render_picture(m, img, yaw, pitch, HudPicture::kSize, rgba)) return false;
    quantize(rgba, HudPicture::kSize * HudPicture::kSize, box);
    if (dev_env("GC_DEBUG_HEADPIC")) {   // developers: the render at 8x
        std::vector<std::uint8_t> big(static_cast<std::size_t>(256) * 256 * 4);
        for (int y = 0; y < 256; ++y)
            for (int x = 0; x < 256; ++x) {
                const std::uint8_t* s = &rgba[(static_cast<std::size_t>(y / 8) * HudPicture::kSize + x / 8) * 4];
                std::uint8_t* o = &big[(static_cast<std::size_t>(y) * 256 + x) * 4];
                const float al = s[3] / 255.0f;
                for (int c = 0; c < 3; ++c) o[c] = static_cast<std::uint8_t>(s[c] * al + 40 * (1.0f - al));
                o[3] = 255;
            }
        hudgfx_write_png((plugin_dir / "gc_pic_head.png").string(), 256, 256, big);
    }
    return box.ok;
}

}  // namespace gcmod
