// See hudgfx.hpp. MIT licensed.
//
// Where the numbers come from (RAC1 decompilation, rac1-decomp):
//   src/overlays/shared/weapon_hud_and_counters.c:2244-2260  draw_hud_cropped_gauge_panel: the housing (frame 0, 256 x 64), the fill
//       (frame 1, cropped to len = 27 + 221 * value / max, value/max = HP/200 with max 200), the end ball (frame 2, 32 x 32, drawn only
//       while the cannon is cooling down, alpha 0x80 then, else 0). All at picture pixels; the sprites are drawn 1 texel = 1 pixel.
//   weapon_hud_and_counters.c:2475  the gauge is queued with max 200 on the hero's vehicle_hp.
//   weapon_hud_and_counters.c:237-255  hud_screen_position: the anchor (+0x50, +0x54) is moved by the element's own size and flags.
//       The anchor itself is NOT set in code that was found; it comes from the level's HUD animation data (not located).
//   src/game/ui/hud.c:755-786  draw_hud_sprite: GS quad from (x, y) to (x + w, y + h) in picture pixels, origin top left.
//   src/overlays/shared/weapon_hud_and_counters.c:2541  draw_cropped_hud_sprite: UV = (w, h) texels, so the fill's left w texels show.
//   src/game/render/draw.c:1045-1084  InitViewContext: the view context +0xB0 = 0.63 (horizontal tangent), the half picture size
//       at +0x200/+0x204, the picture size comes from fs_aa_buffer (512 x 448 in the port).
//   src/game/render/draw.c:1176  UpdateViewContext: vertical tangent (+0xB4) = horizontal * 0.756 (PAL; 0.775 NTSC).
//   port/game/rac1/game_state.h:33, game_state.cpp:297-301: the port reads the same two tangents from those offsets.
#include "hudgfx.hpp"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <vector>

#include "assets/disc.hpp"
#include "assets/hud.hpp"
#include "gcmod.hpp"   // LAGFIX (research/findings/52): lag::created

#include "gamedata.hpp"
#include "hud_icons.hpp"

namespace gcmod {
namespace fs = std::filesystem;

namespace {

// ---- constants from the game (see the sources above) ------------------------------------------------------------------------------
constexpr float kPicW = 512.0f, kPicH = 448.0f;      // the game's picture
constexpr float kTanX = 0.63f;                       // horizontal tangent of the half field of view (draw.c:1074)
constexpr int kRac1Level = 15;                       // Quartu: Giant Clank's own level (the gauge icon 0x7558 is in its HUD)
constexpr std::uint32_t kGaugeIcon = 0x7558;
// RAC2's Giant Clank arena HUD (level 22 func_L22_003A5018, research/findings/23): both ammunition glyphs are icon 0xEAA5: frame 0 the rocket
// silhouette of the rocket counter, frame 1 the ring of the cannon-ball indicators. Checked by decoding every frame of 0xEAA0..0xEAAA (0xEAA4's frames are the
// Clank / boss / spider portraits, so the first reading of the code was wrong there).
constexpr std::uint32_t kIconRocket = 0xEAA5, kIconCannon = 0xEAA5;
constexpr std::uint32_t kIconRocketFrame = 0, kIconCannonFrame = 1;
constexpr float kFillBase = 27.0f, kFillSpan = 221.0f;              // len = 27 + 221 * hp  (weapon_hud_and_counters.c:2255)
constexpr int kFillSteps = 18;                                       // k = 0..17: hp = k / 17 (one prop per step: the mods share 256 props)

// Layout in the picture: UNVERIFIED placeholders for the top-left corner. The game's own anchor is data (see above); set these from
// a screenshot of the game (Giant Clank's levels, top left).
// RAC1's own anchor of the vehicle gauge: (20, 15), flags top-left (read from the PAL executable image at 0x199CB0.., findings/23)
constexpr float kGaugeX = 20.0f, kGaugeY = 15.0f;
constexpr float kAmmoX = 20.0f, kAmmoY = 15.0f + 64.0f + 6.0f, kAmmoStep = 44.0f;   // the ammunition under the gauge
constexpr float kAmmoTextDx = 36.0f, kAmmoTextDy = 9.0f;   // the "num/max" text, beside the 32 x 32 tile (a placeholder until measured against the native box)
constexpr float kRocketScale = 1.0f, kBallScale = 1.0f;   // RAC2 draws its 64 px rocket box about 37 px wide, the 32 px ball indicators about 29 (measured on its screen)

// Distances along the camera's forward axis (game units). The housing is the reference; the fill is slightly farther and the
// ball slightly nearer, so the depth test (if the renderer does one) stacks them as the game does. Draw order is the same.
constexpr float kDepth = 1.0f, kDepthFill = 1.04f, kDepthBall = 0.96f;

// The decoded sprites, kept for the overlay path (RGBA8, row-major from the top).
struct Pix {
    int w = 0, h = 0;
    std::vector<std::uint8_t> rgba;
};
Pix s_housing, s_fill, s_ball, s_rocket, s_cannon;
Pix take_pix(const gcassets::HudImage& i) { Pix p; p.w = static_cast<int>(i.width); p.h = static_cast<int>(i.height); p.rgba = i.rgba; return p; }

const char* kHousingPng = "hud_housing.png", *kFillPng = "hud_fill.png", *kBallPng = "hud_ball.png";
const char* kRocketPng = "hud_ammo_rocket.png", *kCannonPng = "hud_ammo_cannon.png";

// ---- CRC32 / Adler-32 / PNG (stored deflate, no compression) -------------------------------------------------------------------
std::uint32_t crc_table[256];
bool crc_ready = false;

std::uint32_t crc32_of(const unsigned char* p, std::size_t n) {
    if (!crc_ready) {
        for (std::uint32_t i = 0; i < 256; ++i) {
            std::uint32_t c = i;
            for (int k = 0; k < 8; ++k) c = (c & 1) ? 0xEDB88320u ^ (c >> 1) : c >> 1;
            crc_table[i] = c;
        }
        crc_ready = true;
    }
    std::uint32_t c = 0xFFFFFFFFu;
    for (std::size_t i = 0; i < n; ++i) c = crc_table[(c ^ p[i]) & 0xFF] ^ (c >> 8);
    return c ^ 0xFFFFFFFFu;
}

void be32(std::vector<unsigned char>& o, std::uint32_t v) {
    o.push_back(static_cast<unsigned char>(v >> 24)); o.push_back(static_cast<unsigned char>(v >> 16));
    o.push_back(static_cast<unsigned char>(v >> 8)); o.push_back(static_cast<unsigned char>(v));
}
void le16(std::vector<unsigned char>& o, std::uint32_t v) {
    o.push_back(static_cast<unsigned char>(v)); o.push_back(static_cast<unsigned char>(v >> 8));
}

void png_chunk(std::vector<unsigned char>& out, const char type[4], const std::vector<unsigned char>& data) {
    be32(out, static_cast<std::uint32_t>(data.size()));
    std::vector<unsigned char> td(type, type + 4);
    td.insert(td.end(), data.begin(), data.end());
    out.insert(out.end(), td.begin(), td.end());
    be32(out, crc32_of(td.data(), td.size()));
}

// RGBA8, row-major from the top (HudImage). Returns the file bytes.
std::vector<unsigned char> encode_png(std::uint32_t w, std::uint32_t h, const std::vector<std::uint8_t>& rgba) {
    std::vector<unsigned char> raw;   // scanlines, each with filter byte 0
    raw.reserve(static_cast<std::size_t>(h) * (1 + 4 * w));
    for (std::uint32_t y = 0; y < h; ++y) {
        raw.push_back(0);
        raw.insert(raw.end(), rgba.begin() + static_cast<std::ptrdiff_t>(y * w * 4),
                   rgba.begin() + static_cast<std::ptrdiff_t>((y + 1) * w * 4));
    }
    // zlib stream of stored blocks
    std::vector<unsigned char> z = {0x78, 0x01};
    std::size_t at = 0;
    do {
        const std::size_t n = std::min<std::size_t>(65535, raw.size() - at);
        const bool last = at + n == raw.size();
        z.push_back(last ? 1 : 0);
        le16(z, static_cast<std::uint32_t>(n));
        le16(z, static_cast<std::uint32_t>(~n & 0xFFFF));
        z.insert(z.end(), raw.begin() + static_cast<std::ptrdiff_t>(at), raw.begin() + static_cast<std::ptrdiff_t>(at + n));
        at += n;
    } while (at < raw.size());
    std::uint32_t a = 1, b = 0;
    for (unsigned char c : raw) { a = (a + c) % 65521; b = (b + a) % 65521; }
    be32(z, (b << 16) | a);

    std::vector<unsigned char> out = {0x89, 'P', 'N', 'G', '\r', '\n', 0x1A, '\n'};
    std::vector<unsigned char> ihdr;
    be32(ihdr, w); be32(ihdr, h);
    ihdr.insert(ihdr.end(), {8, 6, 0, 0, 0});   // 8-bit RGBA, deflate, adaptive filter type (0 used), no interlace
    png_chunk(out, "IHDR", ihdr);
    png_chunk(out, "IDAT", z);
    png_chunk(out, "IEND", {});
    return out;
}

bool write_bytes(const fs::path& p, const std::vector<unsigned char>& bytes) {
    std::ofstream f(p, std::ios::binary | std::ios::trunc);
    if (!f) return false;
    f.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
    return static_cast<bool>(f);
}

// ---- a quad .glb: picture-pixel mesh (0..w x 0..h, y down), textured from `tex_uri` over the texture's tex_w x tex_h ----------
bool write_quad_glb(const fs::path& path, const std::string& tex_uri, float w, float h, float tex_w, float tex_h, const char* name) {
    const float pos[12] = {0, 0, 0, w, 0, 0, w, h, 0, 0, h, 0};
    const float nrm[12] = {0, 0, 1, 0, 0, 1, 0, 0, 1, 0, 0, 1};
    const float uv[8] = {0, 0, w / tex_w, 0, w / tex_w, h / tex_h, 0, h / tex_h};
    const float col[16] = {1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1};
    const float light[4] = {0, 0, 0, 0};
    const std::uint16_t idx[6] = {0, 1, 2, 0, 2, 3};
    std::vector<unsigned char> bin;
    auto put = [&](const void* d, std::size_t n) {
        const auto* c = static_cast<const unsigned char*>(d);
        bin.insert(bin.end(), c, c + n);
        while (bin.size() % 4) bin.push_back(0);
    };
    const std::size_t o_pos = bin.size(); put(pos, sizeof pos);
    const std::size_t o_nrm = bin.size(); put(nrm, sizeof nrm);
    const std::size_t o_uv = bin.size(); put(uv, sizeof uv);
    const std::size_t o_col = bin.size(); put(col, sizeof col);
    const std::size_t o_light = bin.size(); put(light, sizeof light);
    const std::size_t o_idx = bin.size(); put(idx, sizeof idx);
    char js[1600];
    std::snprintf(js, sizeof js,
        "{\"asset\":{\"version\":\"2.0\",\"generator\":\"giant-clank hudgfx\"},\"scene\":0,\"scenes\":[{\"nodes\":[0]}],"
        "\"nodes\":[{\"name\":\"%s\",\"mesh\":0}],"
        "\"meshes\":[{\"primitives\":[{\"attributes\":{\"POSITION\":0,\"NORMAL\":1,\"TEXCOORD_0\":2,\"COLOR_0\":3,\"_LIGHT_SLOT\":4},"
        "\"indices\":5,\"material\":0,\"mode\":4}]}],"
        "\"materials\":[{\"name\":\"%s\",\"pbrMetallicRoughness\":{\"baseColorTexture\":{\"index\":0},\"baseColorFactor\":[1,1,1,1],"
        "\"metallicFactor\":0,\"roughnessFactor\":1},\"alphaMode\":\"BLEND\",\"doubleSided\":true}],"
        "\"textures\":[{\"source\":0}],\"images\":[{\"uri\":\"%s\"}],"
        "\"accessors\":["
        "{\"bufferView\":0,\"componentType\":5126,\"count\":4,\"type\":\"VEC3\",\"min\":[0,0,0],\"max\":[%.6g,%.6g,0]},"
        "{\"bufferView\":1,\"componentType\":5126,\"count\":4,\"type\":\"VEC3\"},"
        "{\"bufferView\":2,\"componentType\":5126,\"count\":4,\"type\":\"VEC2\"},"
        "{\"bufferView\":3,\"componentType\":5126,\"count\":4,\"type\":\"VEC4\"},"
        "{\"bufferView\":4,\"componentType\":5126,\"count\":4,\"type\":\"SCALAR\"},"
        "{\"bufferView\":5,\"componentType\":5123,\"count\":6,\"type\":\"SCALAR\"}],"
        "\"bufferViews\":[{\"buffer\":0,\"byteOffset\":%zu,\"byteLength\":%zu},{\"buffer\":0,\"byteOffset\":%zu,\"byteLength\":%zu},"
        "{\"buffer\":0,\"byteOffset\":%zu,\"byteLength\":%zu},{\"buffer\":0,\"byteOffset\":%zu,\"byteLength\":%zu},"
        "{\"buffer\":0,\"byteOffset\":%zu,\"byteLength\":%zu},{\"buffer\":0,\"byteOffset\":%zu,\"byteLength\":%zu}],"
        "\"buffers\":[{\"byteLength\":%zu}]}",
        name, name, tex_uri.c_str(), w, h,
        o_pos, sizeof pos, o_nrm, sizeof nrm, o_uv, sizeof uv, o_col, sizeof col, o_light, sizeof light, o_idx, sizeof idx,
        bin.size());
    std::string json = js;
    while (json.size() % 4) json.push_back(' ');
    std::vector<unsigned char> out;
    auto w32 = [&](std::uint32_t v) { for (int i = 0; i < 4; ++i) out.push_back(static_cast<unsigned char>(v >> (8 * i))); };   // little-endian
    w32(0x46546C67); w32(2); w32(static_cast<std::uint32_t>(12 + 8 + json.size() + 8 + bin.size()));
    w32(static_cast<std::uint32_t>(json.size())); w32(0x4E4F534A);
    out.insert(out.end(), json.begin(), json.end());
    w32(static_cast<std::uint32_t>(bin.size())); w32(0x004E4942);
    out.insert(out.end(), bin.begin(), bin.end());
    return write_bytes(path, out);
}

// ---- decode -------------------------------------------------------------------------------------------------------------------
bool decode_frame(const gcassets::Hud& hud, std::uint32_t icon_id, std::uint32_t sub, gcassets::HudImage& img, std::string& err) {
    gcassets::HudIcon icon;
    if (!gcassets::HudFindIcon(hud, static_cast<std::uint16_t>(icon_id), icon, err)) return false;
    if (sub >= icon.frame_count) { err = "icon has no such frame"; return false; }
    return gcassets::HudDecodeFrame(hud, icon.first_frame + sub, img, err);
}

// Reads the RAC1 HUD of level 15 from data_folder\iso_data\rac1\disc.iso.
bool load_rac1_hud(const fs::path& data, gcassets::Hud& hud, std::string& err) {
    gcassets::Disc disc;
    if (!disc.Open((data / "iso_data" / "rac1" / "disc.iso").string(), err)) return false;
    gcassets::Level lv;
    if (!disc.ReadLevel(kRac1Level, lv, err)) return false;
    return gcassets::HudLoadRac1Level(disc, lv, hud, err);
}

// Writes the files for the gauge (three frames) and the fill steps.
bool write_gauge(const fs::path& out, const fs::path& data, std::string& report) {
    gcassets::Hud hud;
    std::string err;
    if (!load_rac1_hud(data, hud, err)) { report += "gauge: " + err + "; "; return false; }
    gcassets::HudImage housing, fill, ball;
    if (!decode_frame(hud, kGaugeIcon, 0, housing, err) || !decode_frame(hud, kGaugeIcon, 1, fill, err) ||
        !decode_frame(hud, kGaugeIcon, 2, ball, err)) {
        report += "gauge: " + err + "; ";
        return false;
    }
    if (housing.width != 256 || housing.height != 64 || fill.width != 256 || fill.height != 64 || ball.width != 32 || ball.height != 32) {
        report += "gauge: unexpected frame sizes; ";
        return false;
    }
    s_housing = take_pix(housing); s_fill = take_pix(fill); s_ball = take_pix(ball);
    if (!write_bytes(out / kHousingPng, encode_png(housing.width, housing.height, housing.rgba)) ||
        !write_bytes(out / kFillPng, encode_png(fill.width, fill.height, fill.rgba)) ||
        !write_bytes(out / kBallPng, encode_png(ball.width, ball.height, ball.rgba))) {
        report += "gauge: cannot write PNG; ";
        return false;
    }
    bool ok = write_quad_glb(out / "hud_housing.glb", kHousingPng, 256, 64, 256, 64, "hud_housing") &&
              write_quad_glb(out / "hud_ball.glb", kBallPng, 32, 32, 32, 32, "hud_ball");
    for (int k = 0; ok && k < kFillSteps; ++k) {
        const float len = std::round(kFillBase + kFillSpan * static_cast<float>(k) / static_cast<float>(kFillSteps - 1));
        char name[32], file[40];
        std::snprintf(name, sizeof name, "hud_fill_%02d", k);
        std::snprintf(file, sizeof file, "%s.glb", name);
        ok = write_quad_glb(out / file, kFillPng, len, 64, 256, 64, name);
    }
    if (ok) {   // the screen tint: one white texel stretched over the whole picture (the charged blast reddens the screen)
        const std::vector<std::uint8_t> white(2 * 2 * 4, 255);
        ok = write_bytes(out / "hud_screen.png", encode_png(2, 2, white)) && write_quad_glb(out / "hud_screen.glb", "hud_screen.png", kPicW, kPicH, 2, 2, "hud_screen");
    }
    if (!ok) { report += "gauge: cannot write GLB; "; return false; }
    return true;
}

// Writes the RAC2 ammo icons (32 x 32 each).
bool write_icons(const fs::path& out, const fs::path& rac2_data, std::string& report) {
    // RAC2's folder comes from gcmod::game_data_folder (the port's answer, else the guessed layout).
    gcassets::Hud hud;
    std::string err;
    if (!gcassets::HudLoadRac2FromData(rac2_data.string(), hud, err)) { report += "icons: " + err + "; "; return false; }
    gcassets::HudImage rocket, cannon;
    if (!decode_frame(hud, kIconRocket, kIconRocketFrame, rocket, err) || !decode_frame(hud, kIconCannon, kIconCannonFrame, cannon, err)) {
        report += "icons: " + err + "; ";
        return false;
    }
    s_rocket = take_pix(rocket); s_cannon = take_pix(cannon);
    if (!write_bytes(out / kRocketPng, encode_png(rocket.width, rocket.height, rocket.rgba)) ||
        !write_bytes(out / kCannonPng, encode_png(cannon.width, cannon.height, cannon.rgba))) {
        report += "icons: cannot write PNG; ";
        return false;
    }
    if (!write_quad_glb(out / "hud_ammo_rocket.glb", kRocketPng, static_cast<float>(rocket.width), static_cast<float>(rocket.height), static_cast<float>(rocket.width), static_cast<float>(rocket.height), "hud_ammo_rocket") ||
        !write_quad_glb(out / "hud_ammo_cannon.glb", kCannonPng, static_cast<float>(cannon.width), static_cast<float>(cannon.height), static_cast<float>(cannon.width), static_cast<float>(cannon.height), "hud_ammo_cannon")) {
        report += "icons: cannot write GLB; ";
        return false;
    }
    return true;
}

// SDKFEAT begin (the Triangle charge; the vendor's pictures are the game's own, research/findings/90)
std::atomic<int> g_charge{0};
std::atomic<bool> g_blend_seen{false};
// SDKFEAT end

// ---- per-run state ------------------------------------------------------------------------------------------------------------
struct Slot {
    int id = -1;
    bool visible = false;
};
// A sprite as screen-space rectangles: runs of neighbouring pixels of (nearly) one colour, so the game's own pixels reach the screen exactly,
// in the picture's own coordinates and through the port's own overlay, which draws with the camera that is shown (the camera turned by the right
// stick between ticks included: props placed in the world cannot follow that).
struct Run { std::int16_t x, y, w; std::uint32_t rgba; };
struct Runs {
    std::vector<Run> runs;
    int w = 0, h = 0;
};

Runs make_runs(const Pix& px) {
    Runs r;
    r.w = px.w; r.h = px.h;
    constexpr int kTol = 10;   // summed channel difference below which neighbouring pixels share a rectangle
    for (int y = 0; y < px.h; ++y) {
        int x = 0;
        while (x < px.w) {
            const std::uint8_t* a = &px.rgba[(static_cast<std::size_t>(y) * px.w + x) * 4];
            if (a[3] < 8) { ++x; continue; }
            int e = x + 1;
            while (e < px.w) {
                const std::uint8_t* b = &px.rgba[(static_cast<std::size_t>(y) * px.w + e) * 4];
                if (std::abs(int(a[0]) - b[0]) + std::abs(int(a[1]) - b[1]) + std::abs(int(a[2]) - b[2]) + std::abs(int(a[3]) - b[3]) > kTol) break;
                ++e;
            }
            r.runs.push_back({static_cast<std::int16_t>(x), static_cast<std::int16_t>(y), static_cast<std::int16_t>(e - x),
                              (static_cast<std::uint32_t>(a[0]) << 24) | (static_cast<std::uint32_t>(a[1]) << 16) | (static_cast<std::uint32_t>(a[2]) << 8) | a[3]});
            x = e;
        }
    }
    return r;
}

struct OverlayState {
    bool on = false, available = false;
    bool show = false, ball = false;
    float hp = 1.0f, veil[4] = {0, 0, 0, 0};
    Runs housing, fill, ball_runs, rocket, cannon, charge;
    Runs grey_rocket, grey_cannon;          // the RAC2 grey icons: the ammunition boxes' picture while the level holds no injected tile
    std::uint64_t tile_stamp[3] = {};
    int num[3] = {0, 0, -1}, max[3] = {0, 0, S.max_charges};   // cannon, rockets, charge (-1 hides the charge)
} ov;

void draw_runs(const openrac_overlay* o, const Runs& r, float x0, float y0, float alpha, int clip_w = 1 << 20, float scale = 1.0f) {
    for (const Run& u : r.runs) {
        if (u.x >= clip_w) continue;
        const int w = std::min<int>(u.w, clip_w - u.x);
        std::uint32_t c = u.rgba;
        if (alpha < 0.999f) c = (c & 0xFFFFFF00u) | static_cast<std::uint32_t>((c & 0xFF) * alpha);
        o->rect(o->context, x0 + u.x * scale, y0 + u.y * scale, static_cast<float>(w) * scale, std::max(1.0f, scale), c);
    }
}

// The ammunition boxes' picture: the game's own tile (the arena's key, injected while play wants it; hud_icons.cpp) when it is there, else the grey
// RAC2 icon. The runs are made again only when the injected tile changes.
void refresh_ammo_tiles() {
    Runs* tiles[] = {&ov.cannon, &ov.rocket, &ov.charge};
    const Runs* fallback[] = {&ov.grey_cannon, &ov.grey_rocket, nullptr};
    for (int id = 0; id < 3; ++id) {
        const AmmoTile* t = hud_ammo_tile(id);
        const std::uint64_t want = t ? t->stamp : 0;
        if (want == ov.tile_stamp[id]) continue;
        ov.tile_stamp[id] = want;
        Runs& dst = *tiles[id];
        if (!t) {
            dst = fallback[id] ? *fallback[id] : Runs{};
            continue;
        }
        Pix px;
        px.w = t->w;
        px.h = t->h;
        px.rgba = t->rgba;
        dst = make_runs(px);
    }
}

// The number of an ammunition box, "num/max" as the game's box writes it: white, red when empty, a 1 px black shadow. The place is beside the tile.
void draw_count(const openrac_overlay* o, int id, float x, float y) {
    if (!o->text) return;
    char b[24];
    const char* label = id == 2 && ov.charge.runs.empty() ? "Charges " : "";
    std::snprintf(b, sizeof b, "%s%d/%d", label, ov.num[id], ov.max[id]);
    o->text(o->context, x + 1.0f, y + 1.0f, 14.0f, 0x000000FFu, b);
    o->text(o->context, x, y, 14.0f, ov.num[id] <= 0 ? 0xFF4040FFu : 0xFFFFFFFFu, b);
}

// SDKFEAT begin (research/findings/62-mod-sdk-features.md)
// What the frame shows (OPENRAC_OVERLAY_PLAYING or _MENU bit): a callback taken for both phases is told; one taken with on_overlay is only called in play.
bool frame_in_menu([[maybe_unused]] const openrac_overlay* o) {
#ifdef GC_HAVE_OVERLAY_PHASES
    return o->size >= offsetof(openrac_overlay, phase) + sizeof o->phase && (o->phase & OPENRAC_OVERLAY_MENU) != 0;   // PR1 phase domain (interface 1.18): an OPENRAC_OVERLAY_* bit, not OPENRAC_PLAY_MENU
#else
    return false;
#endif
}

// SDKFEAT end

void overlay_cb(void*, const openrac_overlay* o) {
    if (!o) return;
    // Over a menu's frame the mod draws nothing: the vendor's carousel and pill are the game's own pictures (research/findings/90).
    if (frame_in_menu(o)) return;
    if (!ov.on || !o->rect) return;
#ifdef GC_HAVE_BLEND
    // SDKFEAT begin: the Triangle charge's colour change, behind the HUD: cyan (0, 255, 255) SUBTRACTED from the picture, the game's own blend, so green and blue go and red stays
    if (openrac::overlay_has_set_blend(o)) {
        g_blend_seen = true;
        const int a = g_charge.load();
        if (a > 0 && openrac::overlay_set_blend(o, OPENRAC_OVERLAY_BLEND_SUBTRACT)) {
            const std::uint32_t byte = std::min<std::uint32_t>(255u, static_cast<std::uint32_t>((a * 255 + 64) / 128));   // the game's factor is alpha / 128, the overlay's alpha / 255
            o->rect(o->context, 0.0f, 0.0f, kPicW, kPicH, 0x00FFFF00u | byte);
            openrac::overlay_set_blend(o, OPENRAC_OVERLAY_BLEND_ALPHA);
        }
    }
    // SDKFEAT end
#endif
    if (ov.veil[3] > 0.003f)   // the veil of the charge: the whole picture
        o->rect(o->context, 0.0f, 0.0f, kPicW, kPicH, (static_cast<std::uint32_t>(ov.veil[0] * 255) << 24) | (static_cast<std::uint32_t>(ov.veil[1] * 255) << 16) | (static_cast<std::uint32_t>(ov.veil[2] * 255) << 8) | static_cast<std::uint32_t>(std::min(1.0f, ov.veil[3]) * 255));
    if (!ov.show) {
        if (ov.num[2] >= 0) {
            constexpr float charge_y = 50.0f;
            draw_runs(o, ov.charge, kAmmoX, charge_y, 1.0f);
            const float text_x = ov.charge.runs.empty() ? kAmmoX : kAmmoX + kAmmoTextDx;
            draw_count(o, 2, text_x, charge_y + kAmmoTextDy);
        }
        return;
    }
    if (!ov.housing.runs.empty()) {
        draw_runs(o, ov.fill, kGaugeX, kGaugeY, 1.0f, static_cast<int>(std::lround(kFillBase + kFillSpan * ov.hp)));
        draw_runs(o, ov.housing, kGaugeX, kGaugeY, 1.0f);
        if (ov.ball) draw_runs(o, ov.ball_runs, kGaugeX, kGaugeY, 1.0f);
    }
    // The ammunition boxes are the game's own element while it is queued (hud_icons.cpp hud_native_ammo_update); the mod draws none then.
    if (hud_native_ammo_live()) return;
    // Fully opaque like the native box (its alpha is only the open factor, never the count): no dimming at zero.
    if (!ov.rocket.runs.empty()) draw_runs(o, ov.rocket, kAmmoX, kAmmoY, 1.0f, 1 << 20, kRocketScale);
    if (!ov.cannon.runs.empty()) draw_runs(o, ov.cannon, kAmmoX + 4.0f, kAmmoY + kAmmoStep, 1.0f, 1 << 20, kBallScale);
    draw_count(o, 1, kAmmoX + kAmmoTextDx, kAmmoY + kAmmoTextDy);
    draw_count(o, 0, kAmmoX + kAmmoTextDx, kAmmoY + kAmmoStep + kAmmoTextDy);
}

struct State {
    bool gauge = false, icons = false;
    std::string rel = "gc/hud/";   // prop paths, relative to the mod folder
    Slot housing, ball, fill[kFillSteps], ammo[2], screen;   // ammo: 0 rocket, 1 cannonball
};
State g;

void forget_ids() {
    g.housing = Slot();
    g.ball = Slot();
    for (Slot& s : g.fill) s = Slot();
    for (Slot& s : g.ammo) s = Slot();
    g.screen = Slot();
}

bool make(openrac::Mod& mod, Slot& s, const std::string& file) {
    if (s.id >= 0) return true;
    const std::string path = g.rel + file;   // LAGFIX (research/findings/52): the probe notes the first prop of each mesh path
    s.id = lag::created(path, mod.prop_create(path));
    s.visible = false;
    return s.id >= 0;
}

void hide(openrac::Mod& mod, Slot& s) {
    if (s.id >= 0 && s.visible) {
        mod.prop_hide(s.id, true);
        s.visible = false;
    }
}

// Returns false when the prop went with its level (the caller then forgets all ids).
bool place(openrac::Mod& mod, Slot& s, const openrac_camera& cam, float x0, float y0, float depth, const float tint[4]) {
    if (s.id < 0) return true;
    if (!s.visible) {
        if (!mod.prop_hide(s.id, false)) return false;
        s.visible = true;
    }
    float m[16];
    hudgfx_quad_matrix(cam, x0, y0, depth, m);
    return mod.prop_pose(s.id, m, tint, OPENRAC_PROP_ALPHA);
}

}  // namespace

void hudgfx_quad_matrix(const openrac_camera& c, float x0, float y0, float depth, float out[16]) {
    const float fx = kPicW * 0.5f / kTanX;
    const float fy = kPicH * 0.5f / (kTanX * D.hud_tan_ratio);
    const float sx = depth / fx, sy = depth / fy;              // world units per picture pixel, at this depth
    const float R[3] = {-c.left[0], -c.left[1], -c.left[2]};   // screen right
    const float D[3] = {-c.up[0], -c.up[1], -c.up[2]};         // screen down
    const float ox = (x0 - kPicW * 0.5f) * sx, oy = (y0 - kPicH * 0.5f) * sy;
    float o[3];
    for (int i = 0; i < 3; ++i) o[i] = c.eye[i] + c.forward[i] * depth + R[i] * ox + D[i] * oy;
    for (int i = 0; i < 3; ++i) {
        out[i] = R[i] * sx;          // mesh x  -> right
        out[4 + i] = D[i] * sy;      // mesh y  -> down
        out[8 + i] = c.forward[i];   // mesh z (unused by the quads)
        out[12 + i] = o[i];
    }
    out[3] = out[7] = out[11] = 0.0f;
    out[15] = 1.0f;
}

bool hudgfx_write_png(const std::string& path, int w, int h, const std::vector<std::uint8_t>& rgba) {
    return write_bytes(fs::path(path), encode_png(static_cast<std::uint32_t>(w), static_cast<std::uint32_t>(h), rgba));
}

bool hudgfx_write_sprite(const std::string& dir, const std::string& name, int w, int h, const std::vector<std::uint8_t>& rgba) {
    const fs::path out(dir);
    return write_bytes(out / (name + ".png"), encode_png(static_cast<std::uint32_t>(w), static_cast<std::uint32_t>(h), rgba)) &&
           write_quad_glb(out / (name + ".glb"), name + ".png", static_cast<float>(w), static_cast<float>(h), static_cast<float>(w), static_cast<float>(h), name.c_str());
}

bool hudgfx_write_assets(const std::string& data_folder, const std::string& rac2_folder, const std::string& out_dir, std::string& report, bool* gauge_ok, bool* icons_ok) {
    report.clear();
    const fs::path data(data_folder), out(out_dir);
    std::error_code ec;
    fs::create_directories(out, ec);
    if (ec) { report = "cannot create " + out_dir; if (gauge_ok) *gauge_ok = false; if (icons_ok) *icons_ok = false; return false; }
    const bool gauge = write_gauge(out, data, report);
    const bool icons = write_icons(out, fs::path(rac2_folder), report);
    if (gauge) report += "gauge written; ";
    if (icons) report += "icons written; ";
    if (gauge_ok) *gauge_ok = gauge;
    if (icons_ok) *icons_ok = icons;
    return gauge || icons;
}

void hudgfx_init(openrac::Mod& mod, const std::string& data_folder, const std::string& out_dir) {
    std::string report;
    bool gauge = false, icons = false;
    const std::string rac2 = game_data_folder(mod, "rac2", data_folder);
    try {
        hudgfx_write_assets(data_folder, rac2, out_dir, report, &gauge, &icons);
    } catch (const std::exception& e) {   // fail soft: a bad file or a disc error leaves no sprites
        report += std::string("exception: ") + e.what();
        gauge = icons = false;
    }
    fs::path p = fs::path(out_dir).lexically_normal();
    if (p.filename().empty()) p = p.parent_path();
    g.rel = p.parent_path().filename().string() + "/" + p.filename().string() + "/";
    g.gauge = gauge;
    g.icons = icons;
    forget_ids();
    if (mod.has_overlay() && (gauge || icons)) {
        ov.housing = make_runs(s_housing); ov.fill = make_runs(s_fill); ov.ball_runs = make_runs(s_ball);
        ov.rocket = make_runs(s_rocket);   // the cannon's icon is not identified yet (RAC2's Giant Clank HUD draws a ringed ball: research/findings/19): none rather than a wrong one
        ov.cannon = make_runs(s_cannon);
        ov.grey_rocket = ov.rocket;
        ov.grey_cannon = ov.cannon;
        // SDKFEAT: the callback is also called over the game's menus (the vendor's) when the port has on_overlay_phases (interface 1.18); else in play only, as before
        bool phases = false;
#ifdef GC_HAVE_OVERLAY_PHASES
        if (mod.has_overlay_phases()) { ov.available = mod.on_overlay_phases(&overlay_cb, nullptr, OPENRAC_OVERLAY_PLAYING | OPENRAC_OVERLAY_MENU); phases = ov.available; }
#endif
        if (!phases) ov.available = mod.on_overlay(&overlay_cb, nullptr);
        report += "overlay " + std::string(ov.available ? "on" : "refused") + " (" + std::to_string(ov.housing.runs.size() + ov.fill.runs.size() + ov.ball_runs.runs.size() + ov.rocket.runs.size() + ov.cannon.runs.size()) + " rectangles); ";
    }
    mod.info("hudgfx: " + report + (gauge || icons ? "" : "no sprites; the caller should use text"));
}

void hudgfx_reset() {
    forget_ids();
    g_charge = 0;
}

// SDKFEAT begin (research/findings/62-mod-sdk-features.md)
void hudgfx_set_charge(int alpha) { g_charge = std::max(0, std::min(255, alpha)); }
bool hudgfx_blend_ready() { return g_blend_seen.load(); }
// SDKFEAT end
// LAGFIX begin (research/findings/52-first-use-lag.md): the HUD's mesh paths (see hudgfx.hpp)
std::vector<std::string> hudgfx_mesh_paths() {
    std::vector<std::string> out{g.rel + "hud_housing.glb", g.rel + "hud_ball.glb", g.rel + "hud_screen.glb", g.rel + "hud_ammo_rocket.glb",
                                 g.rel + "hud_ammo_cannon.glb"};
    for (int k = 0; k < kFillSteps; ++k) {
        char file[40];
        std::snprintf(file, sizeof file, "hud_fill_%02d.glb", k);
        out.push_back(g.rel + file);
    }
    return out;
}
// LAGFIX end

bool hudgfx_gauge_ready() { return g.gauge; }
bool hudgfx_overlay_active() { return ov.available; }
bool hudgfx_icons_ready() { return g.icons; }

void hudgfx_draw(openrac::Mod& mod, float hp_fraction, int rockets, int rocket_max, int cannon, int cannon_max, bool show, bool ball_on, const float screen_tint[4], const openrac_camera* view, int charges) {
    if (!g.gauge && !g.icons) return;
    if (ov.available) {   // the screen-space path: only the numbers are handed over; the port draws them with the camera it shows
        ov.on = true;
        ov.show = show;
        ov.hp = std::min(1.0f, std::max(0.0f, hp_fraction));
        ov.ball = ball_on;
        ov.num[0] = cannon;
        ov.max[0] = cannon_max;
        ov.num[1] = rockets;
        ov.max[1] = rocket_max;
        ov.num[2] = charges;
        refresh_ammo_tiles();
        for (int i = 0; i < 4; ++i) ov.veil[i] = screen_tint ? screen_tint[i] : 0.0f;
        return;
    }
    auto hide_all = [&] {
        hide(mod, g.housing);
        hide(mod, g.ball);
        for (Slot& s : g.fill) hide(mod, s);
        for (Slot& s : g.ammo) hide(mod, s);
        hide(mod, g.screen);
    };
    if (!show) { hide_all(); return; }
    openrac_camera cam{};
    cam.size = sizeof cam;
    if (view) cam = *view;   // the camera the mod itself set for this tick (camera_view would answer with the game's own underneath)
    else if (!mod.camera_view(cam)) { hide_all(); return; }

    // Make the props that are not there yet (only possible inside a level).
    bool any = false;
    if (g.gauge) {
        any |= make(mod, g.housing, "hud_housing.glb");
        any |= make(mod, g.ball, "hud_ball.glb");
        any |= make(mod, g.screen, "hud_screen.glb");
        for (int k = 0; k < kFillSteps; ++k) {
            char file[40];
            std::snprintf(file, sizeof file, "hud_fill_%02d.glb", k);
            any |= make(mod, g.fill[k], file);
        }
    }
    if (g.icons) {
        any |= make(mod, g.ammo[0], "hud_ammo_rocket.glb");
        any |= make(mod, g.ammo[1], "hud_ammo_cannon.glb");
    }
    if (!any) { hide_all(); return; }

    const float hp = std::min(1.0f, std::max(0.0f, hp_fraction));
    const int step = std::min(kFillSteps - 1, std::max(0, static_cast<int>(std::lround(hp * (kFillSteps - 1)))));
    auto dimmed = [](int left, int mx) {
        if (left <= 0) return 0.3f;
        return mx > 0 ? 0.3f + 0.7f * std::min(1.0f, static_cast<float>(left) / static_cast<float>(mx)) : 1.0f;
    };
    const float white[4] = {1, 1, 1, 1};
    const float dim0[4] = {1, 1, 1, dimmed(rockets, rocket_max)}, dim1[4] = {1, 1, 1, dimmed(cannon, cannon_max)};

    bool ok = true;
    if (g.gauge && ok) {
        for (int k = 0; k < kFillSteps; ++k) {
            if (k == step) continue;
            hide(mod, g.fill[k]);
        }
        ok = place(mod, g.fill[step], cam, kGaugeX, kGaugeY, kDepth * kDepthFill, white);
        ok = ok && place(mod, g.housing, cam, kGaugeX, kGaugeY, kDepth, white);
        if (ball_on) ok = ok && place(mod, g.ball, cam, kGaugeX, kGaugeY, kDepth * kDepthBall, white);
        else hide(mod, g.ball);
    }
    if (g.icons && ok) {
        ok = place(mod, g.ammo[0], cam, kAmmoX, kAmmoY, kDepth, dim0);
        ok = ok && place(mod, g.ammo[1], cam, kAmmoX, kAmmoY + kAmmoStep, kDepth, dim1);
    }
    if (ok && g.gauge) {   // the screen tint, behind the HUD
        if (screen_tint && screen_tint[3] > 0.003f) ok = place(mod, g.screen, cam, 0.0f, 0.0f, kDepth * 1.08f, screen_tint);
        else hide(mod, g.screen);
    }
    if (!ok) {   // a prop went with its level: make them again on the next tick
        forget_ids();
        hide_all();
    }
}

}  // namespace gcmod
