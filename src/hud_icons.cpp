// See hud_icons.hpp. MIT licensed.
//
// Where the numbers come from (RAC1 decompilation, rac1-decomp, PAL addresses):
//   src/game/ui/hud.c:160-222        HudAnimDef (icon row, 8 B), HudFrameRef (4 B), HudTexPage (8 B: source, gs block, log2 w/h); hud_state_r at 0x19A4E8:
//                                    +0x10 heap cursor, +0x14 heap end, +0x1C icon rows (hud_icon_table, 0x19A504), +0x20 frame refs,
//                                    +0x24 image pages, +0x28 palette pages.
//   src/game/ui/hud.c:22-30          Hud_GetIconIndex: the rows, ended by id 0xFFFF.
//   src/game/ui/hud.c:576-609        GetIconFrame (func_00200198): row.start + sub when sub < count and both pages' sources have bit 31 clear; else 0.
//   src/game/ui/hud.c:610-745        GetFrameTex (func_00200248): a page with gs block 0 gets one now from g_gs_texture_allocation_cursor (PAL 0x15EF74),
//                                    palette += 0x400, image += 1 << 2*max(log2), and its upload is queued. The HUD draw calls it.
//   src/sdk/libc/malloc (func_00114920 _malloc_r, func_00113B70 _free_r): take the newlib reent (_impure_ptr at PAL 0x12F86C). The game's native
//                                    code takes guest addresses as pointers, so a returned address is a game address (read back to check).
#include "hud_icons.hpp"
#include "gamedata.hpp"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <optional>
#include <string>
#include <vector>

#include "assets/hud.hpp"
#include "gcmod.hpp"
#include "ammo_models.hpp"

namespace gcmod {
namespace fs = std::filesystem;

namespace {

// PAL addresses (relocated per build with mod.relocate).
// kArena: D.hud_arena (PAL 0x19A4E8)      // hud_state_r: the HUD arena (see the header above)
// kImpurePtr: D.impure_ptr (PAL 0x12F86C)  // _impure_ptr: the newlib reent that _malloc_r and _free_r take
// kGsCursor: D.gs_cursor (PAL 0x15EF74)   // g_gs_texture_allocation_cursor (logged)
// kGsBase: D.gs_base (PAL 0x15EF8C)     // g_gs_texture_allocation_base (logged)
// kGsStart: D.gs_start (PAL 0x15EF78)    // g_gs_texture_allocation_start (SetupGifPaging resets the cursor to this)

// The HudTexCounts record (hud.c 160-222), at the arena's +0x18. SetupGifPaging(0) clears the gs block of image pages below ends[4] (+0x44) and
// of palette pages below mid_ends[4] (+0x24) (draw.c 1889-1902). loaded[4] (+0x84) is bank 4's residency flag.
constexpr std::uint32_t kCountsRecord = 0x18, kMidEnds4 = 0x24, kEnds4 = 0x44, kLoaded4 = 0x84;

// The three keys this adds, each with the RAC2 picture it shows (decoded from RAC2's HUD.WAD at run time, never bundled):
//   0xEA60 = ammunition id 0, the Giant Clank cannon row: RAC2 icon 0xEAA5 frame 1 (the ring ball, the cannon-ball indicator), 32 x 32
//   0xEA61 = ammunition id 1, the rockets row:            RAC2 icon 0xEAA5 frame 0 (the grey rocket silhouette), 32 x 32
//   0xEA84 = item 36, the Giant Clank row (listed only before it is bought): RAC2 icon 0xEAA4 frame 1 (the Clank head), 64 x 64
// The Giant Clank's own arena icons (findings/23 sections 2 and 6; the arena HUD draws 0xEAA5 frames 0 and 1 as the rocket and cannon-ball
// indicators). Every key shows its picture in all four frames (the ammunition rows read frame 2, the ability row frame 0).
//   0xEAB0 / 0xEAB1 = the in-play ammunition boxes' pictures (cannon / rockets): renders of our two ammunition models (ammo_models.cpp), 32 x 32, as the game
//                     shows the ammunition models of its other weapons (frame 3 of the keys 0xEA60 + weapon); not from RAC2
//   0xEAB2 = the in-play charge box's picture (Giant Clank's head, a render of the head model, 32 x 32)
//   0xEAB3 = holds the page of the charge's vendor tile (the head over the AMMO caption); key 0xEA84's frame 2 (the strip's ammunition tile of item 36) points to it
constexpr std::uint16_t kKeys[7] = {0xEA60, 0xEA61, 0xEA84, 0xEAB0, 0xEAB1, 0xEAB2, 0xEAB3};
constexpr std::uint16_t kRac2Icon[3] = {0xEAA5, 0xEAA5, 0xEAA4};
constexpr std::uint32_t kRac2Sub[3] = {1, 0, 1};
constexpr std::uint32_t kPics = 7;                         // pictures (and palettes, images, keys) this adds
constexpr std::uint32_t kRac2Pics = 3;                     // the first kRac2Pics come from RAC2's HUD.WAD, then three model pictures (boxes), then the charge's vendor tile
constexpr std::uint32_t kPalBytes = 1024;                  // 256 RGBA entries
constexpr std::uint32_t kAlign = 64;                       // pictures and palettes start on a 64-byte boundary (the DMA's alignment)
constexpr std::uint16_t kFramesPerKey = 4;

using MallocFn = std::uint32_t (*)(std::uint32_t reent, std::uint32_t bytes);
using FreeFn = void (*)(std::uint32_t reent, std::uint32_t address);
using IconFrameFn = std::int32_t (*)(std::int32_t, std::int32_t);

struct Picture {
    std::vector<std::uint8_t> texels;   // w x h indices (32 x 32, or 64 x 64 for the RAC2 portrait), raster order, one byte each
    std::vector<std::uint8_t> palette;  // 256 RGBA entries as the bank stores them (CSM1 order)
    std::uint8_t w_log2 = 0, h_log2 = 0;
};

// The injection of this level's HUD arena. `orig` are the arena's own pointers before the injection, `ours` what the arena holds now.
struct State {
    bool on = false;
    std::uint32_t loads = 0;
    openrac::gaddr counts = 0;
    std::uint32_t block = 0;  // the malloc block (freed when the arena is given back)
    std::uint32_t block_bytes = 0;   // its size
    std::uint32_t orig[4] = {};
    std::uint32_t ours[4] = {};
    std::uint32_t first_frame[kPics] = {}, image_index[kPics] = {}, palette_index[kPics] = {};
    std::uint32_t pixels_at[kPics] = {}, palette_at[kPics] = {}, pixels_n[kPics] = {};
    std::uint64_t texel_sum[kPics] = {}, palette_sum[kPics] = {};  // the port's TEXDUMP sum: sum = sum * 131 + byte
    std::uint64_t native_before = 0, native_after = 0;
    std::uint32_t native_count = 0;
    bool open_tried = false;  // a failed inject is not retried until the wanting ends or retry_in runs out
    int retry_in = 0;         // ticks until a failed inject is tried again (play: the HUD arena may not be loaded yet)
    int tick = 0;
    std::uint32_t ends4_orig = 0, mid4_orig = 0;  // the counts' bounds before the injection
    bool bounds_raised = false;                   // the installation attempted these writes
    std::uint32_t loaded4_orig = 0;               // loaded[4] before the injection
    bool sentinel = false;                        // loaded[4] was 0 and now holds the block's address (LinkHudBank(4) then returns at once)
};
State g_st;

// The two ammunition tiles as they were injected (RGBA8), the pixels the play HUD draws; valid while g_st.on.
AmmoTile g_tiles[3];
HudPicture g_box[3];          // the ammunition models' pictures for the in-play boxes: cannon, rockets, charge (set at load by hud_set_box_pictures)
std::vector<std::uint8_t> g_charge_rgba;   // the charge model's render, RGBA8 32 x 32 (the vendor tile's pictogram)
bool g_box_set = false;
bool g_box_injected = false;  // the keys 0xEAB0 / 0xEAB1 are in the arena now
std::uint64_t g_tile_stamp = 0;
bool g_play_wanted = false;
bool g_weapon_grid_icons = false;

// The CSM1 order of a texel's palette entry (the bank's palette is stored in this order; see sample_native_tile_look).
std::uint32_t csm1_entry(std::uint32_t i) { return (i & 0xE7u) | ((i & 8u) << 1) | ((i & 0x10u) >> 1); }

std::uint64_t sum_of(const std::uint8_t* p, std::size_t n) {
    std::uint64_t s = 0;
    for (std::size_t i = 0; i < n; ++i) s = s * 131 + p[i];
    return s;
}

std::string hex(std::uint64_t v) {
    char b[24];
    std::snprintf(b, sizeof b, "0x%llX", static_cast<unsigned long long>(v));
    return b;
}

// One RAC2 icon frame, decoded once per (icon, frame) and cached: the RAC2 HUD.WAD is read on the first call (GC_RAC2_DIR, else the port's
// game_data_dir, else the launcher's data folder: <install>/active/rac2/data). Returns false with `err` when it cannot be read.
bool rac2_picture(openrac::Mod& mod, std::uint16_t icon, std::uint32_t sub, Picture& pic, std::string& err) {
    static std::optional<gcassets::Hud> hud;
    static bool tried = false;
    static std::string hud_err;
    if (!tried) {
        tried = true;
        // RAC2's folder: the port's answer (interface 1.33), else the guessed layout (gamedata.cpp).
        const std::string rac2 = gcmod::game_data_folder(mod, "rac2", gcmod::own_data_folder());
        gcassets::Hud h;
        std::string e;
        if (!gcassets::HudLoadRac2FromData(rac2, h, e)) hud_err = "RAC2 HUD: " + e;
        else hud = std::move(h);
    }
    if (!hud) {
        err = hud_err;
        return false;
    }
    gcassets::HudIcon row;
    if (!gcassets::HudFindIcon(*hud, icon, row, err)) return false;
    if (sub >= row.frame_count) {
        err = "RAC2 icon " + hex(icon) + " has " + std::to_string(row.frame_count) + " frames, not " + std::to_string(sub + 1);
        return false;
    }
    if (!gcassets::HudFrameRaw(*hud, row.first_frame + sub, pic.texels, pic.palette, pic.w_log2, pic.h_log2, err)) return false;
    if (pic.w_log2 > 8 || pic.h_log2 > 8 || pic.palette.size() != kPalBytes || pic.texels.size() != (std::size_t(1) << (pic.w_log2 + pic.h_log2))) {
        err = "RAC2 icon " + hex(icon) + " frame " + std::to_string(sub) + ": not a 1024-byte palette with w x h texels";
        return false;
    }
    return true;
}


// The old ammunition tile look, used only when the player's disc cannot be read: a black pictogram on a tile of the arena's colours, with no caption. The tile
// itself (blue, with the AMMO caption) is built from the disc's Bomb Glove tile by compose_ammo_tile.
struct TileLook {
    std::uint8_t bg[3] = {110, 110, 110}, ink[3] = {25, 23, 20};  // used only when the level holds no ammunition tile to sample
    bool sampled = false;
};

TileLook sample_native_tile_look(openrac::Mod& mod) {
    // The strip's ammunition tiles are blue (the level's ammunition tiles with a blue most-common colour: that colour is the tile), the pictogram black (the
    // mean of the dark pixels of any ammunition tile whose dark pixels are neutral). Both come from the level's own tiles; nothing is made up.
    TileLook look;
    const auto mem = mod.memory();
    const openrac::gaddr arena = mod.relocate(D.hud_arena);
    const std::uint32_t frames = mem.read<std::uint32_t>(arena + 0x20), images = mem.read<std::uint32_t>(arena + 0x24), pals = mem.read<std::uint32_t>(arena + 0x28);
    const auto get_icon_frame = mod.function<IconFrameFn>(gcmod::fname("func_00200198"));
    if (!get_icon_frame || frames == 0 || images == 0 || pals == 0) return look;
    bool have_bg = false, have_ink = false;
    for (int id = 0; id < 40 && !(have_bg && have_ink); ++id) {
        const std::int32_t f = get_icon_frame(0xEA60 + id, 2);
        if (f <= 0) continue;
        const std::uint16_t pi = mem.read<std::uint16_t>(frames + f * 4u), ii = mem.read<std::uint16_t>(frames + f * 4u + 2);
        const std::uint32_t src = mem.read<std::uint32_t>(images + ii * 8u), psrc = mem.read<std::uint32_t>(pals + pi * 8u);
        const std::uint32_t wl = mem.read<std::uint8_t>(images + ii * 8u + 6), hl = mem.read<std::uint8_t>(images + ii * 8u + 7);
        if (wl > 8 || hl > 8 || src == 0 || psrc == 0) continue;
        std::uint32_t count[256] = {};
        double dsum[3] = {0, 0, 0};
        std::uint32_t dn = 0;
        for (std::uint32_t b = 0; b < (1u << (wl + hl)); ++b) {
            const std::uint32_t i = mem.read<std::uint8_t>(src + b);
            ++count[i];
            const std::uint32_t e = (i & 0xE7u) | ((i & 8u) << 1) | ((i & 0x10u) >> 1);  // CSM1 order
            const int r = mem.read<std::uint8_t>(psrc + e * 4u), g = mem.read<std::uint8_t>(psrc + e * 4u + 1), bl = mem.read<std::uint8_t>(psrc + e * 4u + 2);
            if ((r + g + bl) / 3 <= 40 && std::abs(bl - r) < 20) { dsum[0] += r; dsum[1] += g; dsum[2] += bl; ++dn; }
        }
        std::uint32_t top = 0;
        for (std::uint32_t i = 1; i < 256; ++i) if (count[i] > count[top]) top = i;
        const std::uint32_t e = (top & 0xE7u) | ((top & 8u) << 1) | ((top & 0x10u) >> 1);
        const int r = mem.read<std::uint8_t>(psrc + e * 4u), g = mem.read<std::uint8_t>(psrc + e * 4u + 1), bl = mem.read<std::uint8_t>(psrc + e * 4u + 2);
        if (!have_bg && bl > r + 40 && bl > 100) {
            look.bg[0] = static_cast<std::uint8_t>(r); look.bg[1] = static_cast<std::uint8_t>(g); look.bg[2] = static_cast<std::uint8_t>(bl);
            have_bg = true;
        }
        if (!have_ink && dn >= 8) {
            for (int c = 0; c < 3; ++c) look.ink[c] = static_cast<std::uint8_t>(dsum[c] / dn + 0.5);
            have_ink = true;
        }
    }
    look.sampled = have_bg && have_ink;
    return look;
}


// The Bomb Glove's ammunition tile (key 0xEA6A, frame 2) as the player's own disc holds it (level 1's HUD bank), 32 x 32 RGBA, opaque. The arena's copy of the
// ammunition tiles is not the bank's (findings/119: the texel pointers of the ammunition keys hold other data), so the disc is read, once.
bool native_ammo_tile(std::vector<std::uint8_t>& rgba, std::string& err) {
    static std::vector<std::uint8_t> cache;
    static std::string cache_err;
    static bool tried = false;
    if (!tried) {
        tried = true;
        gcassets::Disc disc;
        gcassets::Level lv;
        gcassets::Hud hud;
        gcassets::HudIcon icon;
        gcassets::HudImage img;
        const fs::path iso = fs::path(own_data_folder()) / "iso_data" / "rac1" / "disc.iso";
        if (disc.Open(iso.string(), cache_err) && disc.ReadLevel(1, lv, cache_err) && gcassets::HudLoadRac1Level(disc, lv, hud, cache_err) &&
            gcassets::HudFindIcon(hud, 0xEA6A, icon, cache_err)) {
            if (icon.frame_count < 3) cache_err = "the Bomb Glove ammunition key has no frame 2";
            else if (!gcassets::HudDecodeFrame(hud, icon.first_frame + 2u, img, cache_err)) {}
            else if (img.width != 32 || img.height != 32 || img.rgba.size() != 32u * 32u * 4u) cache_err = "the Bomb Glove ammunition tile is not 32 x 32";
            else {
                cache = img.rgba;
                for (std::size_t i = 3; i < cache.size(); i += 4) cache[i] = 255;
            }
        }
    }
    if (cache.empty()) {
        err = cache_err.empty() ? "no native tile" : cache_err;
        return false;
    }
    rgba = cache;
    return true;
}

// An ammunition tile like the game's own (playtest 10: weapons have their vendor icon and their ammunition the same with AMMO written below): the native
// Bomb Glove tile's blue ground, its pictogram swapped for ours (`pic`, 32 x 32 RGBA: the alpha is its coverage; `ink_only` draws it in the native
// bomb's black, else its own colours), and the native "AMMO" caption (rows 24..31, findings/119) copied as it is. Everything is made from the player's own
// disc at run time; nothing is bundled.
std::array<double, 4> sample_icon(const std::vector<std::uint8_t>& pixels,
                                 int width, int height, int dst_size, int x, int y) {
    const int left = x * width / dst_size;
    const int top = y * height / dst_size;
    const int right = std::max(left + 1, (x + 1) * width / dst_size);
    const int bottom = std::max(top + 1, (y + 1) * height / dst_size);
    double alpha = 0;
    std::array<double, 4> colour{};
    for (int sy = top; sy < bottom; ++sy) {
        for (int sx = left; sx < right; ++sx) {
            const auto* pixel = &pixels[(static_cast<std::size_t>(sy) * width + sx) * 4];
            alpha += pixel[3];
            for (int c = 0; c < 3; ++c) colour[c] += pixel[c] * pixel[3];
        }
    }
    if (alpha == 0) return colour;
    for (int c = 0; c < 3; ++c) colour[c] /= alpha;
    colour[3] = alpha / ((right - left) * (bottom - top));
    return colour;
}

void compose_ammo_tile(const std::vector<std::uint8_t>& nat, const std::vector<std::uint8_t>& pic,
                       int width, int height, bool ink_only, std::vector<std::uint8_t>& out, bool caption = true) {
    // caption = false: the same tile without the AMMO caption (the weapon tile of the Weapons screen, Quick Select and the purchase row): the ground
    // fills the whole tile and the pictogram is a little larger.
    const int kW = 32, kCaptionY = caption ? 24 : 32, kBox = caption ? 22 : 26, kBoxX = caption ? 5 : 3, kBoxY = caption ? 1 : 3;
    out = nat;
    double ink[3] = {15, 15, 15};
    {   // the native bomb's black
        double sum[3] = {0, 0, 0};
        int n = 0;
        for (int y = 0; y < 24; ++y)
            for (int x = 0; x < kW; ++x) {
                const std::uint8_t* q = &nat[(static_cast<std::size_t>(y) * kW + x) * 4];
                if ((q[0] + q[1] + q[2]) / 3 < 45) { for (int c = 0; c < 3; ++c) sum[c] += q[c]; ++n; }
            }
        if (n >= 16) for (int c = 0; c < 3; ++c) ink[c] = sum[c] / n;
    }
    for (int y = 0; y < kCaptionY; ++y) {   // the ground: each row from its own left edge to its right edge (the bomb never reaches the edges)
        double l[3] = {0, 0, 0}, r[3] = {0, 0, 0};
        const int sy = std::min(y, 23);   // below the bomb's rows (the caption's) the last ground row continues
        for (int x = 0; x < 3; ++x)
            for (int c = 0; c < 3; ++c) { l[c] += nat[(static_cast<std::size_t>(sy) * kW + x) * 4 + c] / 3.0; r[c] += nat[(static_cast<std::size_t>(sy) * kW + kW - 1 - x) * 4 + c] / 3.0; }
        for (int x = 0; x < kW; ++x)
            for (int c = 0; c < 3; ++c) out[(static_cast<std::size_t>(y) * kW + x) * 4 + c] = static_cast<std::uint8_t>(l[c] + (r[c] - l[c]) * x / (kW - 1) + 0.5);
    }
    for (int dy = 0; dy < kBox; ++dy)       // our pictogram, scaled to the bomb's box by area averaging
        for (int dx = 0; dx < kBox; ++dx) {
            const auto colour = sample_icon(pic, width, height, kBox, dx, dy);
            const double cov = colour[3] / 255.0;
            std::uint8_t* o = &out[(static_cast<std::size_t>(kBoxY + dy) * kW + kBoxX + dx) * 4];
            for (int c = 0; c < 3; ++c) {
                const double src = ink_only ? ink[c] : colour[c];
                o[c] = static_cast<std::uint8_t>(o[c] * (1.0 - cov) + src * cov + 0.5);
            }
        }
}

// The picture of a composed tile: 255 colours (index 0 transparent, unused), the palette in the bank's CSM1 order.
bool tile_to_picture(const std::vector<std::uint8_t>& rgba, Picture& pic) {
    HudPicture hp;
    if (!ammo_quantize_rgba(rgba, hp)) return false;
    pic.w_log2 = pic.h_log2 = 5;
    pic.texels = hp.texels;
    pic.palette.assign(kPalBytes, 0);
    for (std::uint32_t e = 0; e < 256; ++e)
        for (int c = 0; c < 4; ++c) pic.palette[csm1_entry(e) * 4u + c] = hp.palette[e][c];
    return true;
}

// The picture's alpha (palette alpha 0..128 per entry) becomes the pictogram's coverage: each entry blends the tile grey to the ink, fully opaque.
void restyle_as_ammo_tile(Picture& pic, const TileLook& look) {
    for (std::size_t e = 0; e + 3 < pic.palette.size(); e += 4) {
        const double cov = std::min(1.0, pic.palette[e + 3] / 128.0);
        for (int c = 0; c < 3; ++c) pic.palette[e + c] = static_cast<std::uint8_t>(look.bg[c] * (1.0 - cov) + look.ink[c] * cov + 0.5);
        pic.palette[e + 3] = 128;
    }
}

// The Giant Clank row: the RAC2 HP-bar portrait exactly as RAC2 draws it (playtest 6: "cut and paste", nothing changed inside), on the strip's tile blue: the
// portrait's transparent and partly transparent texels blend into the blue, every other colour is untouched. Only the palette is rewritten (alpha 0..128 per
// entry), so the picture keeps its own smooth edges.
void restyle_head_as_weapon_tile(Picture& pic, const TileLook& look) {
    for (std::size_t e = 0; e + 3 < pic.palette.size(); e += 4) {
        const double c = std::min(1.0, pic.palette[e + 3] / 128.0);
        for (int k = 0; k < 3; ++k) pic.palette[e + k] = static_cast<std::uint8_t>(look.bg[k] * (1.0 - c) + pic.palette[e + k] * c + 0.5);
        pic.palette[e + 3] = 128;
    }
}

}  // namespace

bool hud_pictogram_rgba(openrac::Mod& mod, int which, std::vector<std::uint8_t>& rgba, int& w, int& h) {
    if (which < 0 || which > 1) return false;
    Picture pic;
    std::string err;
    if (!rac2_picture(mod, kRac2Icon[which], kRac2Sub[which], pic, err)) return false;
    w = 1 << pic.w_log2;
    h = 1 << pic.h_log2;
    rgba.assign(static_cast<std::size_t>(w) * h * 4, 0);
    for (std::size_t i = 0; i < pic.texels.size(); ++i) {
        const std::uint32_t e = csm1_entry(pic.texels[i]);
        const int a = pic.palette[e * 4 + 3];   // 0..128
        rgba[i * 4 + 3] = static_cast<std::uint8_t>(std::min(255, a * 255 / 128));
    }
    return true;
}

namespace {

// Dev probe (GC_DEBUG_DUMPTILE=<dir>): writes every ammunition tile (keys 0xEA60 + id, frame 2) the level's own tables give, as <dir>/tile_<id>.bin =
// w_log2, h_log2, the texels (w x h), the 1024-byte palette. Reads the arena as it is now (before an injection).
void dump_native_tiles(openrac::Mod& mod) {
    const char* dir = dev_env("GC_DEBUG_DUMPTILE");
    if (!dir) return;
    const auto mem = mod.memory();
    const openrac::gaddr arena = mod.relocate(D.hud_arena);
    const std::uint32_t frames = mem.read<std::uint32_t>(arena + 0x20), images = mem.read<std::uint32_t>(arena + 0x24), pals = mem.read<std::uint32_t>(arena + 0x28);
    const auto get_icon_frame = mod.function<IconFrameFn>(gcmod::fname("func_00200198"));
    if (!get_icon_frame) return;
    {   // the strip's own lookup: item_info_table[item] +0x38 = the key, then its frames 0 and 2
        const openrac::gaddr info = mod.relocate(D.info_table);
        std::string line;
        for (int it = 0; it < 40; ++it) {
            const std::int32_t key = mem.read<std::uint16_t>(info + it * 0x4Cu + 0x38);
            line += " " + std::to_string(it) + ":" + hex(static_cast<std::uint32_t>(key)) + "/" + std::to_string(get_icon_frame(key, 0)) + "/" + std::to_string(get_icon_frame(key, 2));
        }
        mod.info("DUMPTILE strip keys item:key/frame0/frame2" + line);
    }
    for (int id = 0; id < 40 + 0x100; ++id) {   // 0..39: the pill keys 0xEA60 + id; 40..: the strip's keys (id - 40), frame 2
        const std::int32_t f = get_icon_frame(id < 40 ? 0xEA60 + id : id - 40, 2);
        if (f <= 0) continue;
        const std::uint16_t pi = mem.read<std::uint16_t>(frames + f * 4u), ii = mem.read<std::uint16_t>(frames + f * 4u + 2);
        const std::uint32_t src = mem.read<std::uint32_t>(images + ii * 8u), psrc = mem.read<std::uint32_t>(pals + pi * 8u);
        const std::uint8_t wl = mem.read<std::uint8_t>(images + ii * 8u + 6), hl = mem.read<std::uint8_t>(images + ii * 8u + 7);
        std::vector<std::uint8_t> out;
        out.push_back(wl);
        out.push_back(hl);
        for (std::uint32_t b = 0; b < (4u << (wl + hl)); ++b) out.push_back(mem.read<std::uint8_t>(src + b));   // 4 bytes a texel in case the page is 32-bit
        for (std::uint32_t b = 0; b < 1024; ++b) out.push_back(mem.read<std::uint8_t>(psrc + b));
        { std::string rec; for (int k = 0; k < 8; ++k) rec += " " + hex(mem.read<std::uint8_t>(images + ii * 8u + k)); mod.info("DUMPTILE image record" + rec + "; palette record" + [&] { std::string q; for (int k = 0; k < 8; ++k) q += " " + hex(mem.read<std::uint8_t>(pals + pi * 8u + k)); return q; }()); }
        const std::string path = std::string(dir) + (id < 40 ? "/tile_" : "/strip_") + std::to_string(id < 40 ? id : id - 40) + ".bin";
        if (FILE* fp = std::fopen(path.c_str(), "wb")) {
            std::fwrite(out.data(), 1, out.size(), fp);
            std::fclose(fp);
        }
        mod.info("DUMPTILE id " + std::to_string(id) + " frame " + std::to_string(f) + " w_log2 " + std::to_string(wl) + " h_log2 " + std::to_string(hl) + " src " + hex(src) + " pal " + hex(psrc));
    }
}

// GetIconFrame of every key the table holds (each row, each sub below its count), folded into one number: equal numbers mean the same answers.
std::uint64_t native_hash(openrac::Mod& mod, const openrac::Memory& mem, std::uint32_t icons, std::uint32_t& count) {
    const auto get_icon_frame = mod.function<IconFrameFn>(gcmod::fname("func_00200198"));
    std::uint64_t h = 1469598103934665603ull;
    count = 0;
    for (std::uint32_t r = 0; r < 512; ++r) {
        const std::uint16_t id = mem.read<std::uint16_t>(icons + r * 8u);
        if (id == 0xFFFF) break;
        if (std::find(std::begin(kKeys), std::end(kKeys), id) != std::end(kKeys)) continue;  // the keys this adds are not the level's own
        const std::uint16_t frames = mem.read<std::uint16_t>(icons + r * 8u + 2);
        for (std::uint16_t s = 0; s < frames && s < 16; ++s) {
            const std::int32_t v = get_icon_frame ? get_icon_frame(id, s) : -1;
            h = (h ^ static_cast<std::uint32_t>(v)) * 1099511628211ull;
            ++count;
        }
    }
    return h;
}

// Frees a block from the game's malloc (func_00114920). Used on every failure after the block is taken, and when the arena gives its block back.
// NTSC-U: the port's NTSC build skips malloc_extend_top (hostgen.json "skip"), so the game's heap never grows and _malloc_r answers 0; the block then comes from
// the game's own _sbrk_r (what malloc_extend_top calls for more heap), once, and is reused by every injection (never freed, a malloc free of it would corrupt).
std::uint32_t g_sbrk_block = 0, g_sbrk_size = 0;

std::uint32_t sbrk_block(openrac::Mod& mod, std::uint32_t reent, std::uint32_t bytes) {
    if (g_sbrk_block != 0 && g_sbrk_size >= bytes) return g_sbrk_block;
    using SbrkFn = std::uint32_t (*)(std::uint32_t reent, std::int32_t increment);
    const auto sbrk_r = reinterpret_cast<SbrkFn>(mod.api().function("_sbrk_r"));
    if (!sbrk_r) return 0;
    const std::uint32_t p = sbrk_r(reent, static_cast<std::int32_t>(bytes));
    if (p == 0 || p == 0xFFFFFFFFu) return 0;
    g_sbrk_block = p; g_sbrk_size = bytes;
    return p;
}

void free_block(openrac::Mod& mod, std::uint32_t block) {
    if (block != 0 && block == g_sbrk_block) return;   // sbrk memory is kept for the next injection
    if (const auto free_r = reinterpret_cast<FreeFn>(mod.api().function(gcmod::fname("func_00113B70"))); free_r && block != 0) {
        free_r(mod.memory().read<std::uint32_t>(mod.relocate(D.impure_ptr)), block);
    }
}

// Gives the arena back to the level's own tables and frees the injection's block. Safe to call when nothing is injected.
void give_back(openrac::Mod& mod, const char* why) {
    if (!g_st.on) return;
    const auto mem = mod.memory();
    const openrac::gaddr arena = mod.relocate(D.hud_arena);
    // Restore each field only while it still contains the value we installed.
    // A bank reload can replace pointers or counts independently.
    const auto restore = [&](openrac::gaddr field, std::uint32_t ours, std::uint32_t original) {
        if (mem.read<std::uint32_t>(field) == ours) mem.write<std::uint32_t>(field, original);
    };
    // Every field is restored only while it still holds the value this installed, whatever the load number says: a reload that kept the arena's
    // pointers (a hero or level reload from the pause menu's Load) leaves the arena on OUR tables, and those must be handed back before the block is
    // freed or the HUD would read freed memory (corrupt icons, then worse; playtest 13).
    const bool same_load = mod.play_status().loads == g_st.loads;
    for (std::uint32_t i = 0; i < 4; ++i) restore(arena + 0x1C + i * 4, g_st.ours[i], g_st.orig[i]);
    if (g_st.bounds_raised && mem.read<std::uint32_t>(arena + kCountsRecord) == g_st.counts) {
        restore(g_st.counts + kEnds4, g_st.image_index[kPics - 1] + 1, g_st.ends4_orig);
        restore(g_st.counts + kMidEnds4, g_st.palette_index[kPics - 1] + 1, g_st.mid4_orig);
        if (g_st.sentinel) restore(g_st.counts + kLoaded4, g_st.block, g_st.loaded4_orig);
    }
    bool still_ours = false;   // an arena pointer still inside the block: the block must stay allocated (a leak is harmless, a freed table is not)
    for (std::uint32_t i = 0; i < 4; ++i) {
        const std::uint32_t at = mem.read<std::uint32_t>(arena + 0x1C + i * 4);
        if (g_st.block != 0 && at >= g_st.block && at < g_st.block + g_st.block_bytes) still_ours = true;
    }
    if (dev_env("GC_DEBUG_HUDSTATE")) {
        unsigned original_tables = 0, original_counts = 0;
        for (std::uint32_t i = 0; i < 4; ++i)
            original_tables += mem.read<std::uint32_t>(arena + 0x1C + i * 4) == g_st.orig[i];
        const bool same_counts = mem.read<std::uint32_t>(arena + kCountsRecord) == g_st.counts;
        if (same_load && same_counts && g_st.bounds_raised) {
            original_counts += mem.read<std::uint32_t>(g_st.counts + kEnds4) == g_st.ends4_orig;
            original_counts += mem.read<std::uint32_t>(g_st.counts + kMidEnds4) == g_st.mid4_orig;
            original_counts += mem.read<std::uint32_t>(g_st.counts + kLoaded4) == g_st.loaded4_orig;
        }
        mod.info(std::string("HUDSTATE ") + why + " same_load=" + std::to_string(same_load) +
                 " tables=" + std::to_string(original_tables) + "/4 counts=" + std::to_string(original_counts) + "/3");
    }
    if (still_ours) mod.warn(std::string("HUDINJECT: the arena still points into the injected block when released before ") + why + "; the block is kept");
    else free_block(mod, g_st.block);
    mod.info(std::string("HUDINJECT released before ") + why);
    g_st = State{};
    g_box_injected = false;
}

// Adds the keys: the pictures, their palettes and four new tables go in one malloc block; the arena's pointers move to the copies; the
// level's own tables stay as they were.
bool inject(openrac::Mod& mod, std::string& report) {
    const auto mem = mod.memory();
    const openrac::gaddr arena = mod.relocate(D.hud_arena);
    const std::uint32_t icons = mem.read<std::uint32_t>(arena + 0x1C), frames = mem.read<std::uint32_t>(arena + 0x20);
    const std::uint32_t images = mem.read<std::uint32_t>(arena + 0x24), pals = mem.read<std::uint32_t>(arena + 0x28);
    const std::uint32_t heap = mem.read<std::uint32_t>(arena + 0x10);
    const std::uint32_t counts = mem.read<std::uint32_t>(arena + kCountsRecord);
    if (icons == 0 || frames == 0 || images == 0 || pals == 0 || counts == 0) {
        report = "the HUD arena is missing a table or counts record (not loaded yet)";
        return false;
    }

    // Icon rows: 8 bytes each, ended by id 0xFFFF. None of the new keys may already be there.
    std::uint32_t rows = 0;
    for (; mem.read<std::uint16_t>(icons + rows * 8u) != 0xFFFF; ++rows) {
        const std::uint16_t id = mem.read<std::uint16_t>(icons + rows * 8u);
        for (const std::uint16_t k : kKeys) {
            if (id == k) {
                report = "key " + hex(k) + " is already in this level's icon table";
                return false;
            }
        }
        if (rows >= 512) {
            report = "icon table has no terminator";
            return false;
        }
    }

    // Frame refs and palette pages: each table ends where the next table starts, or at the heap cursor (the level's tables are bump-allocated
    // in the arena). A copy over-long only copies bytes no index reaches; a short one would lose entries. Image pages are reached only through
    // the frame refs, and the span to the heap cursor overshoots them (other arena data follows), so their count is the largest index a frame
    // uses, plus one.
    const std::uint32_t tables[4] = {icons, frames, images, pals};
    const auto span = [&](std::uint32_t at) -> std::uint32_t {
        std::uint32_t end = heap;
        for (const std::uint32_t t : tables) {
            if (t > at && t < end) end = t;
        }
        return end > at ? end - at : 0;
    };
    const std::uint32_t frame_n = span(frames) / 4, pal_n = span(pals) / 8;
    std::uint32_t image_n = 0, pal_used = 0;
    for (std::uint32_t i = 0; i < frame_n; ++i) {
        const std::int16_t p = static_cast<std::int16_t>(mem.read<std::uint16_t>(frames + i * 4u));
        const std::int16_t im = static_cast<std::int16_t>(mem.read<std::uint16_t>(frames + i * 4u + 2));
        if (im >= 0) image_n = std::max<std::uint32_t>(image_n, static_cast<std::uint32_t>(im) + 1u);
        if (p >= 0) pal_used = std::max<std::uint32_t>(pal_used, static_cast<std::uint32_t>(p) + 1u);
    }
    if (frame_n == 0 || image_n == 0 || pal_n == 0 || pal_used > pal_n || frame_n >= 0x7FF0 || pal_n >= 0x7FF0) {
        report = "table bounds not found: frames " + std::to_string(frame_n) + " images " + std::to_string(image_n) + " palettes " + std::to_string(pal_n) +
                 " (frames use " + std::to_string(pal_used) + ")";
        return false;
    }

    std::string err;
    std::vector<Picture> pics(kPics);
    for (std::uint32_t i = 0; i < kRac2Pics; ++i) {
        if (!rac2_picture(mod, kRac2Icon[i], kRac2Sub[i], pics[i], err)) {
            report = "key " + hex(kKeys[i]) + ": " + err;
            return false;
        }
    }
    // The ammunition model pictures (indexed; the palette goes in the bank's CSM1 order). Not ready: the keys stay empty and the boxes keep the native keys.
    const bool box_ok = g_box_set && g_box[0].ok && g_box[1].ok;
    const bool charge_ok = box_ok;   // the charge's tile and box picture are made below from the RAC2 portrait (the Giant Clank row's icon)
    for (std::uint32_t i = kRac2Pics; i < kPics; ++i) {
        Picture& pic = pics[i];
        if (i - kRac2Pics >= 3) {   // the charge's vendor tile: filled below with the other tiles (a blank page until then)
            pic.w_log2 = pic.h_log2 = 5;
            pic.texels.assign(std::size_t(HudPicture::kSize) * HudPicture::kSize, 0);
            pic.palette.assign(kPalBytes, 0);
            continue;
        }
        const HudPicture& hp = g_box[i - kRac2Pics];
        pic.w_log2 = pic.h_log2 = 5;
        pic.texels.assign(std::size_t(HudPicture::kSize) * HudPicture::kSize, 0);
        pic.palette.assign(kPalBytes, 0);
        if (!box_ok || !hp.ok) continue;
        pic.texels = hp.texels;
        for (std::uint32_t e = 0; e < 256; ++e)
            for (int c = 0; c < 4; ++c) pic.palette[csm1_entry(e) * 4u + c] = hp.palette[e][c];
    }

    // The two ammunition rows read like the game's own ammunition tiles (black pictogram on a grey tile); the Giant Clank row keeps the RAC2 HUD portrait.
    bool caption = false;   // the AMMO caption could be copied from the disc's tile
    bool weapon_tile = false;   // key 0xEA84 now holds the plain charge tile
    if (dev_env("GC_DEBUG_NOTILESTYLE") == nullptr) {
        std::vector<std::uint8_t> nat, pg;
        std::string nerr;
        if (native_ammo_tile(nat, nerr)) {
            caption = true;
            int pw = 0, ph = 0;
            for (int i = 0; i < 2; ++i) {   // the cannon (the ring ball) and the rockets (the rocket): black pictograms like the bomb
                std::vector<std::uint8_t> tile;
                if (!hud_pictogram_rgba(mod, i, pg, pw, ph)) { caption = false; continue; }
                compose_ammo_tile(nat, pg, pw, ph, true, tile);
                Picture np;
                if (tile_to_picture(tile, np)) pics[static_cast<std::size_t>(i)] = std::move(np); else caption = false;
            }
            if (charge_ok) {   // the charge: the Giant Clank row's own icon (the RAC2 portrait, taken before it is restyled below) on the same tile, with the caption
                const std::size_t pn = pics[2].texels.size();
                const int pw2 = 1 << pics[2].w_log2;
                const int ph2 = 1 << pics[2].h_log2;
                std::vector<std::uint8_t> head(pn * 4);
                for (std::size_t i = 0; i < pn; ++i) {
                    const std::uint32_t e = csm1_entry(pics[2].texels[i]);
                    for (int c = 0; c < 3; ++c) head[i * 4 + c] = pics[2].palette[e * 4 + c];
                    head[i * 4 + 3] = static_cast<std::uint8_t>(std::min(255, pics[2].palette[e * 4 + 3] * 255 / 128));
                }
                std::vector<std::uint8_t> tile;
                if (g_charge_rgba.size() == 32u * 32u * 4u)
                    compose_ammo_tile(nat, g_charge_rgba, 32, 32, true, tile);
                else
                    compose_ammo_tile(nat, head, pw2, ph2, false, tile);
                Picture np;
                if (tile_to_picture(tile, np)) pics[6] = std::move(np);
                // The Giant Clank row's icon (key 0xEA84: the purchase row, the Weapons screen and Quick Select) is the same tile without the caption (playtest 13).
                if (g_charge_rgba.size() == 32u * 32u * 4u && dev_env("GC_DEBUG_HEADPORTRAIT") == nullptr) {
                    std::vector<std::uint8_t> plain;
                    compose_ammo_tile(nat, g_charge_rgba, 32, 32, true, plain, false);
                    Picture wp;
                    if (tile_to_picture(plain, wp)) { pics[2] = std::move(wp); weapon_tile = true; }
                }
                std::vector<std::uint8_t> small(32u * 32u * 4u, 0);   // the in-play box: the same icon alone, 32 x 32 (area average)
                for (int y = 0; y < 32; ++y) {
                    for (int x = 0; x < 32; ++x) {
                        const auto colour = sample_icon(head, pw2, ph2, 32, x, y);
                        auto* pixel = &small[(static_cast<std::size_t>(y) * 32 + x) * 4];
                        for (int c = 0; c < 4; ++c) pixel[c] = static_cast<std::uint8_t>(colour[c] + 0.5);
                    }
                }
                // The in-play box shows the ammunition's own model like the other two (the head model's render, g_box[2], filled above); the portrait
                // is only the fallback when that render is not available (playtest 12: "the actual ammo model as a pic, not the vendor icon").
                Picture bp;
                if (!g_box[2].ok && tile_to_picture(small, bp)) pics[5] = std::move(bp);
            }
        } else {
            mod.warn("HUD tiles: the AMMO caption could not be copied from the disc (" + nerr + "): the tiles have none");
        }
        const TileLook look = sample_native_tile_look(mod);
        if (!caption) for (std::uint32_t i = 0; i < 2; ++i) restyle_as_ammo_tile(pics[i], look);   // no disc tile: the old look
        if (!weapon_tile && dev_env("GC_DEBUG_HEADPORTRAIT") == nullptr) restyle_head_as_weapon_tile(pics[2], look);
        mod.info(std::string("HUDINJECT tiles: ") + (caption ? "AMMO caption copied from the disc's Bomb Glove tile" : "no caption") + (charge_ok ? ", charge tile (head) made" : ", no charge tile"));
    }
    if (const char* dd = dev_env("GC_DEBUG_DUMPTILE")) {   // dev: the decoded pictures, w_log2, h_log2, texels, palette
        for (std::uint32_t i = 0; i < kPics; ++i) {
            if (FILE* fp = std::fopen((std::string(dd) + "/ours_" + std::to_string(i) + ".bin").c_str(), "wb")) {
                std::fputc(pics[i].w_log2, fp);
                std::fputc(pics[i].h_log2, fp);
                std::fwrite(pics[i].texels.data(), 1, pics[i].texels.size(), fp);
                std::fwrite(pics[i].palette.data(), 1, pics[i].palette.size(), fp);
                std::fclose(fp);
            }
        }
    }

    // One block: 64 bytes of slack for the alignment, the pictures and their palettes, then the four tables (16-byte aligned).
    const auto align16 = [](std::uint32_t v) { return (v + 15u) & ~15u; };
    const auto align64 = [](std::uint32_t v) { return (v + kAlign - 1u) & ~(kAlign - 1u); };
    std::uint32_t pix_total = 0;
    for (const Picture& p : pics) pix_total += align64(static_cast<std::uint32_t>(p.texels.size()));
    const std::uint32_t icons_bytes = align16((rows + kPics + 1) * 8u), frames_bytes = align16((frame_n + kPics * kFramesPerKey) * 4u);
    const std::uint32_t images_bytes = align16((image_n + kPics) * 8u), pals_bytes = align16((pal_n + kPics) * 8u);
    const std::uint32_t need = kAlign + pix_total + kPics * kPalBytes + icons_bytes + frames_bytes + images_bytes + pals_bytes;

    const auto malloc_r = reinterpret_cast<MallocFn>(mod.api().function(gcmod::fname("func_00114920")));
    if (!malloc_r) {
        report = "no _malloc_r (func_00114920) in this build";
        return false;
    }
    const std::uint32_t reent = mem.read<std::uint32_t>(mod.relocate(D.impure_ptr));
    std::uint32_t block = malloc_r(reent, need);
    if (block == 0 && mod.version() == "ntsc") block = sbrk_block(mod, reent, need);
    if (block == 0) {
        report = "_malloc_r gave 0 for " + std::to_string(need) + " bytes";
        return false;
    }
    const std::uint32_t al = align64(block);
    std::uint32_t pixels_at[kPics], palette_at[kPics];
    std::uint32_t cur = al;
    for (std::uint32_t i = 0; i < kPics; ++i) {
        pixels_at[i] = cur;
        cur += align64(static_cast<std::uint32_t>(pics[i].texels.size()));
    }
    for (std::uint32_t i = 0; i < kPics; ++i) {
        palette_at[i] = cur;
        cur += kPalBytes;
    }
    const std::uint32_t icons_new = cur;
    const std::uint32_t frames_new = icons_new + icons_bytes, images_new = frames_new + frames_bytes, pals_new = images_new + images_bytes;
    if (pals_new + pals_bytes > block + need) {
        free_block(mod, block);
        report = "malloc block too small: " + std::to_string(need) + " bytes for " + hex(block);
        return false;
    }

    const auto wr16 = [&](openrac::gaddr a, std::uint16_t v) { mem.write<std::uint16_t>(a, v); };
    const auto wr32 = [&](openrac::gaddr a, std::uint32_t v) { mem.write<std::uint32_t>(a, v); };
    const auto wr8 = [&](openrac::gaddr a, std::uint8_t v) { mem.write<std::uint8_t>(a, v); };
    const auto copy = [&](openrac::gaddr dst, openrac::gaddr src, std::uint32_t n) {
        for (std::uint32_t i = 0; i < n; ++i) wr8(dst + i, mem.read<std::uint8_t>(src + i));
    };

    // The native keys' answers before the arena moves (the same keys, read from the level's tables).
    std::uint32_t native_before_n = 0;
    const std::uint64_t native_before = native_hash(mod, mem, icons, native_before_n);

    // Pictures and palettes: the bytes as decoded, the same as the bank stores them.
    for (std::uint32_t i = 0; i < kPics; ++i) {
        for (std::size_t b = 0; b < pics[i].texels.size(); ++b) wr8(pixels_at[i] + static_cast<std::uint32_t>(b), pics[i].texels[b]);
        for (std::size_t b = 0; b < pics[i].palette.size(); ++b) wr8(palette_at[i] + static_cast<std::uint32_t>(b), pics[i].palette[b]);
    }

    // Icon rows: the level's own, then the three keys (four frames each, from the first new frame), then the terminator.
    copy(icons_new, icons, rows * 8u);
    std::uint32_t w = icons_new + rows * 8u;
    for (std::uint32_t i = 0; i < kPics; ++i) {
        wr16(w, kKeys[i]);
        wr16(w + 2, kFramesPerKey);
        wr16(w + 4, static_cast<std::uint16_t>(frame_n + i * kFramesPerKey));
        wr8(w + 6, 0);
        wr8(w + 7, 0);
        w += 8;
    }
    wr16(w, 0xFFFF);
    wr16(w + 2, 0);
    wr16(w + 4, 0);
    wr8(w + 6, 0);
    wr8(w + 7, 0);

    // Frame refs: the level's own, then four refs per key to that key's palette and image page (the new pages are the last entries).
    copy(frames_new, frames, frame_n * 4u);
    for (std::uint32_t i = 0; i < kPics; ++i) {
        for (std::uint32_t s = 0; s < kFramesPerKey; ++s) {
            const openrac::gaddr f = frames_new + (frame_n + i * kFramesPerKey + s) * 4u;
            // Frame 3 is the box picture the HUD element asks for (the vendor's top-left box for a selected ammunition row asks for key 0xEA60 + id): the
            // two ammunition rows' keys give it our model picture (the in-play box's), the other frames stay the strip's tile.
            std::uint32_t page = (i < 2 && s == 3 && box_ok) ? kRac2Pics + i : i;
            if (i == 2 && charge_ok) {   // item 36's key: frame 0 stays the ability row's portrait; its ammunition row (the charge) reads frame 2 (the tile) and the box frame 3 (the head)
                if (s == 2) page = 6;
                else if (s == 3) page = 5;
            }
            wr16(f, static_cast<std::uint16_t>(pal_n + page));
            wr16(f + 2, static_cast<std::uint16_t>(image_n + page));
        }
    }

    // Image and palette pages: the level's own, then one new page of each. Source: the game address (bit 31 clear, as LinkHudBank leaves it).
    // gs block 0: GetFrameTex allocates it from the game's cursor on the first draw.
    copy(images_new, images, image_n * 8u);
    for (std::uint32_t i = 0; i < kPics; ++i) {
        const openrac::gaddr p = images_new + (image_n + i) * 8u;
        wr32(p, pixels_at[i]);
        wr16(p + 4, 0);
        wr8(p + 6, pics[i].w_log2);
        wr8(p + 7, pics[i].h_log2);
    }
    copy(pals_new, pals, pal_n * 8u);
    for (std::uint32_t i = 0; i < kPics; ++i) {
        const openrac::gaddr p = pals_new + (pal_n + i) * 8u;
        wr32(p, palette_at[i]);
        wr16(p + 4, 0);
        wr8(p + 6, 0);
        wr8(p + 7, 0);
    }

    // Read back: the copies equal the level's tables where they were copied, and the pictures and palettes are what was decoded.
    std::uint32_t mismatch = 0;
    for (std::uint32_t i = 0; i < rows * 8u; ++i) mismatch += mem.read<std::uint8_t>(icons_new + i) != mem.read<std::uint8_t>(icons + i);
    for (std::uint32_t i = 0; i < frame_n * 4u; ++i) mismatch += mem.read<std::uint8_t>(frames_new + i) != mem.read<std::uint8_t>(frames + i);
    for (std::uint32_t i = 0; i < image_n * 8u; ++i) mismatch += mem.read<std::uint8_t>(images_new + i) != mem.read<std::uint8_t>(images + i);
    for (std::uint32_t i = 0; i < pal_n * 8u; ++i) mismatch += mem.read<std::uint8_t>(pals_new + i) != mem.read<std::uint8_t>(pals + i);
    bool pics_ok = true;
    std::uint64_t texel_back[kPics], palette_back[kPics];
    for (std::uint32_t i = 0; i < kPics; ++i) {
        std::vector<std::uint8_t> px(pics[i].texels.size()), pb(pics[i].palette.size());
        for (std::size_t b = 0; b < px.size(); ++b) px[b] = mem.read<std::uint8_t>(pixels_at[i] + static_cast<std::uint32_t>(b));
        for (std::size_t b = 0; b < pb.size(); ++b) pb[b] = mem.read<std::uint8_t>(palette_at[i] + static_cast<std::uint32_t>(b));
        texel_back[i] = sum_of(px.data(), px.size());
        palette_back[i] = sum_of(pb.data(), pb.size());
        pics_ok = pics_ok && texel_back[i] == sum_of(pics[i].texels.data(), pics[i].texels.size()) &&
                  palette_back[i] == sum_of(pics[i].palette.data(), pics[i].palette.size());
    }

    // A copy or a picture that did not read back is a failed injection: the block goes, and the arena has not moved yet.
    if (mismatch != 0 || !pics_ok) {
        free_block(mod, block);
        report = "read-back differs (" + std::to_string(mismatch) + " bytes in the copies): block freed, the arena is unchanged";
        return false;
    }

    // Move the arena to the copies. The level's tables stay where they are (restored by give_back).
    g_st.orig[0] = icons;
    g_st.orig[1] = frames;
    g_st.orig[2] = images;
    g_st.orig[3] = pals;
    g_st.ours[0] = icons_new;
    g_st.ours[1] = frames_new;
    g_st.ours[2] = images_new;
    g_st.ours[3] = pals_new;
    mem.write<std::uint32_t>(arena + 0x1C, icons_new);
    mem.write<std::uint32_t>(arena + 0x20, frames_new);
    mem.write<std::uint32_t>(arena + 0x24, images_new);
    mem.write<std::uint32_t>(arena + 0x28, pals_new);

    std::uint32_t native_after_n = 0;
    const std::uint64_t native_after = native_hash(mod, mem, icons_new, native_after_n);

    g_st.on = true;
    g_st.loads = mod.play_status().loads;
    g_st.block = block;
    g_st.block_bytes = need;
    for (std::uint32_t i = 0; i < kPics; ++i) {
        g_st.first_frame[i] = frame_n + i * kFramesPerKey;
        g_st.image_index[i] = image_n + i;
        g_st.palette_index[i] = pal_n + i;
        g_st.pixels_at[i] = pixels_at[i];
        g_st.palette_at[i] = palette_at[i];
        g_st.pixels_n[i] = static_cast<std::uint32_t>(pics[i].texels.size());
        g_st.texel_sum[i] = sum_of(pics[i].texels.data(), pics[i].texels.size());
        g_st.palette_sum[i] = sum_of(pics[i].palette.data(), pics[i].palette.size());
    }
    g_st.native_before = native_before;
    g_st.native_after = native_after;
    g_st.native_count = native_after_n;

    // The ammunition tiles as RGBA8 for the play HUD: the picture's palette entries (alpha 0..128 as the bank has them) through the CSM1 order.
    for (int i = 0; i < 3; ++i) {
        AmmoTile& t = g_tiles[i];
        if (i == 2 && !charge_ok) {
            t = AmmoTile{};
            continue;
        }
        const Picture& pic = pics[i == 2 ? 5 : i];
        t.w = 1 << pic.w_log2;
        t.h = 1 << pic.h_log2;
        t.rgba.assign(pic.texels.size() * 4u, 0);
        for (std::size_t b = 0; b < pic.texels.size(); ++b) {
            const std::uint32_t e = csm1_entry(pic.texels[b]);
            for (int c = 0; c < 4; ++c) {
                const std::uint32_t v = pic.palette[e * 4u + c];
                t.rgba[b * 4u + c] = static_cast<std::uint8_t>(c == 3 ? std::min<std::uint32_t>(255u, v * 2u) : v);
            }
        }
        t.stamp = ++g_tile_stamp;
    }

    // The game clears a page's gs block at each frame's start only below these bounds (SetupGifPaging(0)); our pages are the last entries of
    // both lists, so the bounds are raised by the number of our pages when they still end where the lists end. give_back restores them.
    g_st.counts = counts;
    g_st.ends4_orig = mem.read<std::uint32_t>(counts + kEnds4);
    g_st.mid4_orig = mem.read<std::uint32_t>(counts + kMidEnds4);
    if (g_st.ends4_orig == image_n && g_st.mid4_orig == pal_n) {
        // LinkHudBank(4) (hud.c 118-149, called by pause_menu.c 292-294 for a bank that has content) walks [ends[3], ends[4]) and [mid[3], mid[4])
        // while loaded[4] is 0, adding the bank's address to each entry: our entries would be corrupted. A nonzero loaded[4] makes it return at
        // once, so while the bounds are raised loaded[4] holds the block's address when it was 0. give_back clears it again.
        g_st.loaded4_orig = mem.read<std::uint32_t>(counts + kLoaded4);
        if (g_st.loaded4_orig == 0) {
            mem.write<std::uint32_t>(counts + kLoaded4, block);
            g_st.sentinel = true;
        }
        mem.write<std::uint32_t>(counts + kEnds4, image_n + kPics);
        mem.write<std::uint32_t>(counts + kMidEnds4, pal_n + kPics);
        g_st.bounds_raised = true;
    }

    report = "rows " + std::to_string(rows) + "+" + std::to_string(kPics) + ", frames " + std::to_string(frame_n) + " (new from " +
             std::to_string(frame_n) + "), images " + std::to_string(image_n) + " (new from " + std::to_string(image_n) + "), palettes " +
             std::to_string(pal_n) + " (new from " + std::to_string(pal_n) + "); malloc block " + hex(block) + " (aligned " + hex(al) + ", " +
             std::to_string(need) + " bytes); copies differ at " + std::to_string(mismatch) + " bytes; ";
    g_box_injected = box_ok;
    for (std::uint32_t i = 0; i < kPics; ++i) {
        report += hex(kKeys[i]) + (i < kRac2Pics ? " from RAC2 " + hex(kRac2Icon[i]) + "/" + std::to_string(kRac2Sub[i]) : std::string(" ammunition model picture")) + ": texels " + hex(pixels_at[i]) + " sum " +
                  hex(texel_back[i]) + (texel_back[i] == g_st.texel_sum[i] ? " (matches)" : " (MISMATCH)") + ", palette " + hex(palette_at[i]) + " sum " +
                  hex(palette_back[i]) + (palette_back[i] == g_st.palette_sum[i] ? " (matches)" : " (MISMATCH)") + "; ";
    }
    report += "native keys " + std::to_string(native_after_n) + (native_after == native_before ? " unchanged" : " CHANGED");
    return true;
}

// The counts record's bounds (SetupGifPaging clears below ends[4] and mid_ends[4]) and the banks' loaded flags (LinkHudBank). full: every bank.
std::string bounds_of(const openrac::Memory& mem, openrac::gaddr arena, bool full) {
    const std::uint32_t counts = mem.read<std::uint32_t>(arena + kCountsRecord);
    const auto at = [&](std::uint32_t off) { return std::to_string(mem.read<std::uint32_t>(counts + off)); };
    std::string s = " | images<" + at(kEnds4) + " palettes<" + at(kMidEnds4) + " loaded[4] " + at(kLoaded4);
    if (full) {
        s += " | ends";
        for (std::uint32_t b = 0; b < 5; ++b) s += " " + at(0x34 + b * 4);
        s += " mid";
        for (std::uint32_t b = 0; b < 5; ++b) s += " " + at(0x14 + b * 4);
        s += " loaded";
        for (std::uint32_t b = 0; b < 5; ++b) s += " " + at(0x74 + b * 4);
    }
    return s;
}

// The state of the keys now: GetIconFrame, each key's page as the game reads it, the bytes the game reads at the sources.
void report_state(openrac::Mod& mod) {
    const auto mem = mod.memory();
    const openrac::gaddr arena = mod.relocate(D.hud_arena);
    const std::uint32_t frames = mem.read<std::uint32_t>(arena + 0x20), images = mem.read<std::uint32_t>(arena + 0x24);
    const std::uint32_t pals = mem.read<std::uint32_t>(arena + 0x28);
    const auto get_icon_frame = mod.function<IconFrameFn>(gcmod::fname("func_00200198"));

    std::string keys;
    for (std::uint32_t i = 0; i < kPics; ++i) {
        const std::uint16_t k = kKeys[i];
        keys += " " + hex(k) + ":" + std::to_string(get_icon_frame ? get_icon_frame(k, 2) : -1) + "/" + std::to_string(get_icon_frame ? get_icon_frame(k, 3) : -1);
    }
    std::string pages;
    std::uint32_t cnt = 0;
    for (std::uint32_t i = 0; i < kPics; ++i) {
        const openrac::gaddr f = frames + g_st.first_frame[i] * 4u;
        const openrac::gaddr img = images + g_st.image_index[i] * 8u;
        const openrac::gaddr pal = pals + g_st.palette_index[i] * 8u;
        const std::uint32_t pix_src = mem.read<std::uint32_t>(img), pal_src = mem.read<std::uint32_t>(pal);
        std::vector<std::uint8_t> px(g_st.pixels_n[i]), pb(kPalBytes);
        for (std::size_t b = 0; b < px.size(); ++b) px[b] = mem.read<std::uint8_t>(pix_src + static_cast<std::uint32_t>(b));
        for (std::size_t b = 0; b < pb.size(); ++b) pb[b] = mem.read<std::uint8_t>(pal_src + static_cast<std::uint32_t>(b));
        const std::uint64_t ts = sum_of(px.data(), px.size()), ps = sum_of(pb.data(), pb.size());
        pages += " | " + hex(kKeys[i]) + " frame " + std::to_string(g_st.first_frame[i]) + " refs pal " + std::to_string(mem.read<std::int16_t>(f)) + " img " +
                 std::to_string(mem.read<std::int16_t>(f + 2)) + " | img src " + hex(pix_src) + " tbp(gs) " + std::to_string(mem.read<std::uint16_t>(img + 4)) +
                 " log2 " + std::to_string(mem.read<std::uint8_t>(img + 6)) + "x" + std::to_string(mem.read<std::uint8_t>(img + 7)) + " texel sum " + hex(ts) +
                 (ts == g_st.texel_sum[i] ? " (=decoded)" : " (DIFFERS)") + " | pal src " + hex(pal_src) + " cbp " + std::to_string(mem.read<std::uint16_t>(pal + 4)) +
                 " palette sum " + hex(ps) + (ps == g_st.palette_sum[i] ? " (=decoded)" : " (DIFFERS)");
    }
    const std::uint64_t now = native_hash(mod, mem, mem.read<std::uint32_t>(arena + 0x1C), cnt);

    mod.info("HUDINJECT keys (GetIconFrame sub2/sub3)" + keys + pages + " | native keys " + (now == g_st.native_after ? "same as at inject" : "CHANGED since inject") +
             " | GS cursor " + hex(mem.read<std::uint32_t>(mod.relocate(D.gs_cursor))) + " base " + hex(mem.read<std::uint32_t>(mod.relocate(D.gs_base))) +
             bounds_of(mem, arena, true));
}

// One page as the game sees it now for a key: the frame's palette and image index, and each page's gs block (0 when not yet allocated).
std::string page_of(openrac::Mod& mod, std::int32_t key) {
    const auto mem = mod.memory();
    const openrac::gaddr arena = mod.relocate(D.hud_arena);
    const auto get_icon_frame = mod.function<IconFrameFn>(gcmod::fname("func_00200198"));
    const std::int32_t f2 = get_icon_frame ? get_icon_frame(key, 2) : 0;
    if (f2 <= 0) return hex(static_cast<std::uint64_t>(key)) + ":absent";
    const std::uint32_t frames = mem.read<std::uint32_t>(arena + 0x20), images = mem.read<std::uint32_t>(arena + 0x24), pals = mem.read<std::uint32_t>(arena + 0x28);
    const openrac::gaddr fr = frames + static_cast<std::uint32_t>(f2) * 4u;
    const std::int16_t pi = static_cast<std::int16_t>(mem.read<std::uint16_t>(fr));
    const std::int16_t ii = static_cast<std::int16_t>(mem.read<std::uint16_t>(fr + 2));
    if (pi < 0 || ii < 0) return hex(static_cast<std::uint64_t>(key)) + ":f" + std::to_string(f2) + " bad refs";
    const std::uint16_t igs = mem.read<std::uint16_t>(images + static_cast<std::uint32_t>(ii) * 8u + 4);
    const std::uint16_t pgs = mem.read<std::uint16_t>(pals + static_cast<std::uint32_t>(pi) * 8u + 4);
    return hex(static_cast<std::uint64_t>(key)) + ":f" + std::to_string(f2) + " pal" + std::to_string(pi) + "/gs" + std::to_string(pgs) + " img" +
           std::to_string(ii) + "/gs" + std::to_string(igs);
}

// Dev probe (GC_DEBUG_ROWTAB): one line per vendor row while the menu is open. The row's carousel tile key (info record +0x38), the frame the
// carousel draws (frame 2 for an ammunition row, 0 for the ability: vendor.c 217-221, 251-255), that frame's palette and image pages (index, gs
// block, source address) and the sums of the bytes the game uploads from those sources (sum = sum * 131 + byte, as the port's TEXDUMP).
void rows_table(openrac::Mod& mod, int tick) {
    const auto mem = mod.memory();
    const openrac::gaddr arena = mod.relocate(D.hud_arena);
    const auto get_icon_frame = mod.function<IconFrameFn>(gcmod::fname("func_00200198"));
    const openrac::gaddr dlg = mod.api().relocate_level_data(0, D.dialog_l0);
    const std::uint32_t count = mem.read<std::uint32_t>(dlg + 0x210);
    const std::uint32_t frames = mem.read<std::uint32_t>(arena + 0x20), images = mem.read<std::uint32_t>(arena + 0x24), pals = mem.read<std::uint32_t>(arena + 0x28);
    for (std::uint32_t r = 0; r < count && r < 16; ++r) {
        const openrac::gaddr row = dlg + 0xD0 + r * 0x14;
        const std::int32_t item = mem.read<std::int32_t>(row), kind = mem.read<std::int32_t>(row + 4);
        const std::uint32_t key = mem.read<std::uint16_t>(mod.relocate(D.info_table) + static_cast<openrac::gaddr>(item) * 0x4C + 0x38);
        const std::int32_t sub = kind == 1 ? 2 : 0;
        const std::int32_t f = get_icon_frame ? get_icon_frame(static_cast<std::int32_t>(key), sub) : -1;
        std::string line = "ROWTAB tick " + std::to_string(tick) + " row " + std::to_string(r) + " item " + std::to_string(item) + " kind " + std::to_string(kind) +
                           " key " + hex(key) + " sub " + std::to_string(sub) + " frame " + std::to_string(f);
        if (f > 0) {
            const openrac::gaddr fr = frames + static_cast<std::uint32_t>(f) * 4u;
            const std::int16_t pi = static_cast<std::int16_t>(mem.read<std::uint16_t>(fr));
            const std::int16_t ii = static_cast<std::int16_t>(mem.read<std::uint16_t>(fr + 2));
            if (pi >= 0 && ii >= 0) {
                const openrac::gaddr img = images + static_cast<std::uint32_t>(ii) * 8u, pal = pals + static_cast<std::uint32_t>(pi) * 8u;
                const std::uint32_t isrc = mem.read<std::uint32_t>(img), psrc = mem.read<std::uint32_t>(pal);
                const std::uint32_t iw = mem.read<std::uint8_t>(img + 6), ih = mem.read<std::uint8_t>(img + 7);
                const std::uint32_t n = (iw < 16 && ih < 16) ? (1u << iw) * (1u << ih) : 0;
                std::uint64_t ts = 0, ps = 0;
                for (std::uint32_t i = 0; i < n; ++i) ts = ts * 131 + mem.read<std::uint8_t>(isrc + i);
                for (std::uint32_t i = 0; i < kPalBytes; ++i) ps = ps * 131 + mem.read<std::uint8_t>(psrc + i);
                line += " pal " + std::to_string(pi) + " palgs " + std::to_string(mem.read<std::uint16_t>(pal + 4)) + " img " + std::to_string(ii) + " imggs " +
                        std::to_string(mem.read<std::uint16_t>(img + 4)) + " dims " + std::to_string(iw) + "x" + std::to_string(ih) + " imgsrc " + hex(isrc) +
                        " texsum " + hex(ts) + " palsrc " + hex(psrc) + " palsum " + hex(ps);
            }
        }
        mod.info(line);
    }
}

}  // namespace

const AmmoTile* hud_ammo_tile(int id) {
    if (!g_st.on || id < 0 || id > 2 || g_tiles[id].rgba.empty()) return nullptr;
    return &g_tiles[id];
}

void hud_icons_play_wanted(bool wanted) { g_play_wanted = wanted && !dev_env("GC_DEBUG_NOHUD"); }
void hud_icons_enable_weapon_grid(bool enabled) { g_weapon_grid_icons = enabled; }

void hud_set_box_pictures(const HudPicture& cannon, const HudPicture& rockets, const HudPicture& charge, const std::vector<std::uint8_t>& charge_rgba) {
    g_box[0] = cannon;
    g_box[1] = rockets;
    g_box[2] = charge;
    g_charge_rgba = charge_rgba;
    g_box_set = true;
}

// The game's own weapon ammo element (update_weapon_hud_state, weapon_hud_and_counters.c 2448-2485), queued for Giant Clank's two ammunitions:
// the picture is the real weapon's key (0xEA60 + item: Bomb Glove 10 for the cannon, Devastator 11 for the rockets; both in the level tables),
// the counter is D.ammo[0/1] (the game's own weapon_ammo_counts), the max is the mod's 100 / 500. Queued once per level; hidden with
// set_animation_parameter(handle, 0) when Giant Clank ends. The game's own D_hud_pair handle is never touched.
namespace {
// The callbacks' guest addresses in each level's overlay (PAL; generated function table, k_overlay_NN): initialize_numeric_hud_timer_and_base_dimensions,
// draw_weapon_ammo_hud_panel, hud_weapon_update. The same functions sit at other addresses in every overlay, so the row is the loaded level's.
struct ElemCallbacks { std::uint32_t init, draw, update; };
constexpr ElemCallbacks kElemByLevel[19] = {
    {0x0023B0F8, 0x0023B140, 0x0023D750}, {0x0024FC78, 0x0024FCC0, 0x002522D0}, {0x0023D2C8, 0x0023D310, 0x0023FDD0}, {0x00229DA0, 0x00229DE8, 0x0022C3F8},
    {0x0022E658, 0x0022E6A0, 0x00230CB0}, {0x002644F0, 0x00264538, 0x00266C28}, {0x0024A978, 0x0024A9C0, 0x0024CFD0}, {0x00263268, 0x002632B0, 0x002658C0},
    {0x00245850, 0x00245898, 0x00247EA8}, {0x0025ACD8, 0x0025AD20, 0x0025D330}, {0x0022E6E0, 0x0022E728, 0x00230D38}, {0x00261008, 0x00261050, 0x00263660},
    {0x00253E58, 0x00253EA0, 0x002564B0}, {0x00246EE8, 0x00246F30, 0x00249540}, {0x002430D0, 0x00243118, 0x00245728}, {0x0022B1F0, 0x0022B238, 0x0022D848},
    {0x00236B70, 0x00236BB8, 0x002392A8}, {0x00236458, 0x002364A0, 0x00238AB0}, {0x0023DF60, 0x0023DFA8, 0x002405B8},
};
// NTSC-U 1.00: the same three functions in each level's overlay (FUN_L00_0023a760, FUN_L00_0023a7a8, FUN_L00_0023cdb8 in the NTSC decomp's
// config/us/levels/functions.tsv, and the port's generated k_overlay_00..18). Run-time proof: no "call to code address ... no function of the port has".
constexpr ElemCallbacks kElemByLevelNtsc[19] = {
    {0x0023A760, 0x0023A7A8, 0x0023CDB8}, {0x0024F368, 0x0024F3B0, 0x002519C0}, {0x0023C990, 0x0023C9D8, 0x0023F498}, {0x002294A0, 0x002294E8, 0x0022BAF8},
    {0x0022DD40, 0x0022DD88, 0x00230398}, {0x00263B00, 0x00263B48, 0x00266238}, {0x0024A010, 0x0024A058, 0x0024C668}, {0x00262950, 0x00262998, 0x00264FA8},
    {0x00244F40, 0x00244F88, 0x00247598}, {0x0025A440, 0x0025A488, 0x0025CA98}, {0x0022DDC8, 0x0022DE10, 0x00230420}, {0x00260700, 0x00260748, 0x00262D58},
    {0x00253540, 0x00253588, 0x00255B98}, {0x002465D0, 0x00246618, 0x00248C28}, {0x00242738, 0x00242780, 0x00244D90}, {0x0022A8C8, 0x0022A910, 0x0022CF20},
    {0x00236210, 0x00236258, 0x00238948}, {0x00235A48, 0x00235A90, 0x002380A0}, {0x0023D638, 0x0023D680, 0x0023FC90},
};
constexpr std::int32_t kKeyCannon = 0xEA60 + 10, kKeyRockets = 0xEA60 + 11;                          // Bomb Glove, Devastator
using QueueFn = std::int32_t (*)(std::int32_t, std::int32_t, std::int32_t, std::int32_t, std::int32_t, std::int32_t, std::int32_t);
using RemoveFn = std::int32_t (*)(std::int32_t);
using ApplyFn = void (*)(openrac::gaddr);
struct NativeAmmo {
    bool queued = false;
    bool charge = false;
    std::uint32_t loads = 0;
    std::uint32_t arena_tag = 0;   // the level's icon table pointer when queued: a change means the bank was reloaded
    std::int32_t handle[2] = {-1, -1};
    std::int32_t saved_anchor[2][2] = {};
    std::int32_t applied_anchor[2][2] = {};
    bool anchored[2] = {};
    int waited = 0;                // ticks spent waiting for the pictures' injection
};
NativeAmmo g_native;
std::atomic_bool g_draw_native_weapons{false};
}  // namespace

bool hud_native_ammo_live() {
    return g_draw_native_weapons.load(std::memory_order_relaxed);
}

bool hud_native_charge_live() {
    return g_native.queued && g_native.charge && g_native.handle[0] >= 0;
}

bool hud_native_charge_supported([[maybe_unused]] openrac::Mod& mod) {
    return (mod.version() == "pal" || mod.version() == "ntsc") && mod.api().rac1_ammo_panel_offset != nullptr;
}

static bool set_panel_offset([[maybe_unused]] openrac::Mod& mod, [[maybe_unused]] int handle,
                             [[maybe_unused]] int y) {
    if (mod.api().rac1_ammo_panel_offset != nullptr)
        return mod.api().rac1_ammo_panel_offset(mod.handle(), handle, 0, y) == OPENRAC_HOOK_OK;
    return false;
}

// The channel records (D_00199C60, 0x90 each; channel 8 = slot 8, 9 = slot 9). The element's signed x is at +0x50: it places the box and sets its
// width (x + width * open, the far cap at x + 4 + wd), so it must be in bounds (the picture is 512 wide). y is fixed by the game.
// kChanRecords: D.chan_records (PAL 0x199C60)
constexpr std::int32_t kAnchorCannon = 22, kAnchorRockets = 22;   // x of the boxes (playtest 8: 16 units further left than the gauge's left, 20 before); beneath the health gauge, one under the other:
constexpr std::int32_t kDownCannon = 40, kDownRockets = 76;       // y shift in HUD units from the panel's fixed y (10): the PORT reads slot+0x54 for slots 8 and 9 (host/hud.c func_L00_0023B140)

void hud_native_ammo_update(openrac::Mod& mod, bool weapons, bool charge) {
    if (mod.version() != "pal" && mod.version() != "ntsc") return;   // the callback tables are PAL's and NTSC-U's
    // The shipped 1.20 renderer places both native panels on one line. The
    // existing screen overlay stacks both ammo counters on that port.
    const bool wanted = weapons || (charge && g_box_injected);
    const int panel_count = charge ? 1 : 2;
    const auto mem = mod.memory();
    const openrac::gaddr arena = mod.relocate(D.hud_arena);
    const std::uint32_t tag = mem.read<std::uint32_t>(arena + 0x1C);
    const auto loads = mod.play_status().loads;
    if (g_native.queued && loads != g_native.loads) {
        g_native = NativeAmmo{};
        g_draw_native_weapons.store(false, std::memory_order_relaxed);
    }
    if (!wanted || (g_native.queued && (tag != g_native.arena_tag || charge != g_native.charge ||
                                        g_native.handle[0] < 0 || (!charge && g_native.handle[1] < 0)))) {
        if (g_native.queued) {
            const auto remove = mod.function<RemoveFn>(gcmod::fname("func_001FFCB0"));
            const auto apply = mod.function<ApplyFn>(gcmod::fname("func_001FFC48"));
            const auto base = mod.relocate(D.chan_records);
            for (std::uint32_t i = 0; remove && apply && i < 2; ++i) {
                const auto rec = base + (8 + i) * 0x90;
                const auto handle = g_native.handle[i];
                if (handle < 0) continue;
                set_panel_offset(mod, handle, 0);
                if (mem.read<std::int32_t>(rec + 0x64) != handle) continue;
                if (g_native.anchored[i]) {
                    for (std::uint32_t axis = 0; axis < 2; ++axis) {
                        const auto field = rec + 0x50 + axis * 4;
                        if (mem.read<std::int32_t>(field) == g_native.applied_anchor[i][axis])
                            mem.write<std::int32_t>(field, g_native.saved_anchor[i][axis]);
                    }
                }
                if (remove(handle) != 0 && mem.read<std::int32_t>(rec + 0x20) == 0xFFFF &&
                    mem.read<std::int32_t>(rec + 0x68) != 0) {
                    // Commit the native remove before dropping the icon table.
                    apply(rec);
                }
                if (dev_env("GC_DEBUG_HUDSTATE")) {
                    mod.info("HUDSTATE slot " + std::to_string(8 + i) + " retired=" +
                             std::to_string(mem.read<std::int32_t>(rec + 0x18) == 0 && mem.read<std::int32_t>(rec + 0x68) == 0) +
                             " x=" + std::to_string(mem.read<std::int32_t>(rec + 0x50)) +
                             " y=" + std::to_string(mem.read<std::int32_t>(rec + 0x54)));
                }
            }
            mod.info("NATIVEAMMO removed before arena release");
        }
        g_native = NativeAmmo{};
        g_draw_native_weapons.store(false, std::memory_order_relaxed);
        if (!wanted) return;
    }
    if (weapons && dev_env("GC_DEBUG_AMMOFULL") != nullptr) {   // dev test knob only: fill the game's two counters so the element shows (it draws only above 0)
        mod.memory().write<std::int32_t>(gcmod::D.ammo + 0, S.max_cannon);
        mod.memory().write<std::int32_t>(gcmod::D.ammo + 4, S.max_rockets);
    }
    if (g_native.queued && dev_env("GC_DEBUG_NATIVEDUMP")) {   // developers: the two channel records and the counters, once a second
        static int n = 0;
        if (++n % 120 == 1) {
            const openrac::gaddr rec0 = mod.relocate(D.chan_records);
            for (int i = 0; i < 2; ++i) {
                const auto r = rec0 + static_cast<std::uint32_t>(8 + i) * 0x90;
                std::string line = "NATIVEDUMP slot " + std::to_string(8 + i) + ":";
                for (std::uint32_t o = 0; o < 0x90; o += 4) { char b[24]; std::snprintf(b, sizeof b, " %x", mem.read<std::uint32_t>(r + o)); line += b; }
                mod.info(line);
            }
            mod.info("NATIVEDUMP counters " + std::to_string(mem.read<std::int32_t>(gcmod::D.ammo)) + " " + std::to_string(mem.read<std::int32_t>(gcmod::D.ammo + 4)) +
                     " play phase " + std::to_string(static_cast<int>(mod.play_status().phase)));
        }
    }
    if (g_native.queued) {   // keep the anchors: the game's own record, rewritten each tick (the queue's arguments do not carry x)
        const openrac::gaddr rec = mod.relocate(D.chan_records);
        const std::int32_t ax = dev_env("GC_DEBUG_HUDX") ? std::atoi(dev_env("GC_DEBUG_HUDX")) : kAnchorCannon;   // dev knob: calibrate the box x
        const std::int32_t anchors[2][2] = {{ax, kDownCannon}, {ax + (kAnchorRockets - kAnchorCannon), kDownRockets}};
        for (int i = 0; i < panel_count; ++i) {
            const auto slot = rec + static_cast<std::uint32_t>(8 + i) * 0x90;
            if (g_native.handle[i] < 0 || mem.read<std::int32_t>(slot + 0x64) != g_native.handle[i]) {
                set_panel_offset(mod, g_native.handle[i], 0);
                g_native.handle[i] = -1;
                g_draw_native_weapons.store(false, std::memory_order_relaxed);
                continue;
            }
            mem.write<std::int32_t>(slot + 0x50, anchors[i][0]);
            g_native.applied_anchor[i][0] = anchors[i][0];
            if (!set_panel_offset(mod, g_native.handle[i], anchors[i][1])) {
                mem.write<std::int32_t>(slot + 0x54, anchors[i][1]);
                g_native.applied_anchor[i][1] = anchors[i][1];
            }
            g_native.anchored[i] = true;
        }
        return;
    }
    const int level = mod.loaded_level();
    if (level < 0 || level >= 19) return;
    // The pictures are our injected keys 0xEAB0 / 0xEAB1 (the models' renders); the element is queued once they are in the arena (the key is read at draw
    // time, but a key not in the tables draws nothing). Without them (not rendered) the real weapons' keys show the Bomb Glove and Devastator pictures.
    // Never the real weapons' pictures (Bomb Glove, Devastator: playtest 12 saw them on Umbris): without our keys in the arena nothing is queued; the
    // injection is retried by hud_icons_update, and the element comes up the tick it succeeds.
    if (dev_env("GC_DEBUG_NATIVEKEYS") == nullptr && !g_box_injected) return;
    const std::int32_t key_left = charge ? 0xEAB2 : (g_box_injected ? 0xEAB0 : kKeyCannon);
    const std::int32_t key_rockets = g_box_injected ? 0xEAB1 : kKeyRockets;
    const ElemCallbacks cb = (mod.version() == "ntsc" ? kElemByLevelNtsc : kElemByLevel)[level];
    const auto queue = mod.function<QueueFn>(gcmod::fname("func_001FFB38"));
    if (!queue) return;
    const std::int32_t ammo = static_cast<std::int32_t>(gcmod::D.ammo);
    const std::int32_t init = static_cast<std::int32_t>(cb.init), upd = static_cast<std::int32_t>(cb.update), draw = static_cast<std::int32_t>(cb.draw);
    const auto base = mod.relocate(D.chan_records);
    for (int i = 0; i < panel_count; ++i) {
        const auto rec = base + static_cast<std::uint32_t>(8 + i) * 0x90;
        if (mem.read<std::int32_t>(rec + 0x18) != 0 || mem.read<std::int32_t>(rec + 0x68) != 0)
            return;  // another caller owns this channel
        for (std::uint32_t axis = 0; axis < 2; ++axis)
            g_native.saved_anchor[i][axis] = mem.read<std::int32_t>(rec + 0x50 + axis * 4);
    }
    const int first_counter = charge ? ammo + kItemGiantClank * 4 : ammo;
    g_native.handle[0] = queue(0x18, key_left, init, upd, draw, first_counter, charge ? S.max_charges : S.max_cannon);
    if (!charge) g_native.handle[1] = queue(0x19, key_rockets, init, upd, draw, ammo + 4, S.max_rockets);
    set_panel_offset(mod, g_native.handle[0], kDownCannon);
    if (!charge) set_panel_offset(mod, g_native.handle[1], kDownRockets);
    g_native.queued = true;
    g_native.charge = charge;
    g_draw_native_weapons.store(!charge && g_native.handle[0] >= 0 && g_native.handle[1] >= 0,
                                std::memory_order_relaxed);
    g_native.loads = loads;
    g_native.arena_tag = tag;
    if (const auto icon_frame = mod.function<IconFrameFn>(gcmod::fname("func_00200198"))) {   // dev probe: the game's frame for the two keys (3 = the box's picture)
        mod.info("NATIVEAMMO frames: 0xEA6A/3 -> " + std::to_string(icon_frame(kKeyCannon, 3)) + ", 0xEA6A/0 -> " + std::to_string(icon_frame(kKeyCannon, 0)) +
                 ", 0xEA6B/3 -> " + std::to_string(icon_frame(kKeyRockets, 3)) + ", 0xEA6B/0 -> " + std::to_string(icon_frame(kKeyRockets, 0)) + ", level " + std::to_string(level));
    }
    mod.info(std::string("NATIVEAMMO queued: ") + (charge ? "charge" : "cannon") +
             " handle " + std::to_string(g_native.handle[0]) + " (key " + hex(key_left) +
             ", counter " + hex(first_counter) + ")" +
             (charge ? "" : ", rockets handle " + std::to_string(g_native.handle[1])));
}

void hud_icons_suspend(openrac::Mod& mod, const char* reason) {
    g_play_wanted = false;
    hud_native_ammo_update(mod, false);
    give_back(mod, reason);
}

void hud_icons_update(openrac::Mod& mod, bool vendor_open) {
    if (!D.hud_icons || dev_env("GC_DEBUG_NOHUD")) return;   // (D.hud_icons is true on both discs: the arena addresses are verified for NTSC-U)
    const auto mem = mod.memory();
    const openrac::gaddr arena = mod.relocate(D.hud_arena);
    const auto status = mod.play_status();
    bool tables_replaced = false;
    if (g_st.on) {
        // The arena's own pointers and counts decide, not the load number: a reload that left them on our tables left our data valid.
        tables_replaced = mem.read<std::uint32_t>(arena + kCountsRecord) != g_st.counts;
        for (std::uint32_t i = 0; i < 4; ++i) {
            tables_replaced |= mem.read<std::uint32_t>(arena + 0x1C + i * 4) != g_st.ours[i];
        }
    }

    const bool playing = status.phase == OPENRAC_PLAY_PLAYING;
    bool weapons = false;
    if (g_weapon_grid_icons && W.owned && status.phase == OPENRAC_PLAY_MENU && !vendor_open) {
        const auto page = mem.read<openrac::gaddr>(mod.relocate(D.pause_menu) + 4);
        if (page != 0) {
            const auto grid = mem.read<openrac::gaddr>(page + 0x40);
            weapons = grid != 0 &&
                mem.read<openrac::gaddr>(grid + 0x48) == mod.relocate(D.weapon_cells) &&
                mem.read<std::int32_t>(grid + 0x40) == 3 &&
                mem.read<std::int32_t>(grid + 0x44) == 5;
        }
    }
    const bool want = (playing && g_play_wanted) || weapons ||
        (vendor_open && (playing || status.phase == OPENRAC_PLAY_MENU));
    if (!want || tables_replaced) {
        hud_native_ammo_update(mod, false);
        give_back(mod, tables_replaced ? "HUD rebind" : "leaving HUD context");
        if (!want) {
            g_st.open_tried = false;
            return;
        }
    }
    if (!g_st.on && g_st.open_tried && --g_st.retry_in <= 0) g_st.open_tried = false;   // a failed inject is retried now and then while wanted
    if (!g_st.on && !g_st.open_tried) {
        g_st.open_tried = true;
        std::string rep;
        dump_native_tiles(mod);
        const bool ok = inject(mod, rep);
        mod.info(std::string("HUDINJECT ") + (ok ? "injected: " : "not injected: ") + rep);
        if (!ok) g_st.retry_in = 120;
        if (ok && dev_env("GC_DEBUG_HUDINJECT") != nullptr) report_state(mod);
        return;
    }
    static int rowtab_tick = 0;
    if (vendor_open && dev_env("GC_DEBUG_ROWTAB") != nullptr && ++rowtab_tick % 100 == 1) rows_table(mod, rowtab_tick);
    if (g_st.on) {
        if (++g_st.tick % 60 == 0 && dev_env("GC_DEBUG_HUDINJECT") != nullptr) report_state(mod);
        // No reset here: the game clears the lazily allocated pages itself each frame (SetupGifPaging(0), draw.c 1872-1900: the palette
        // pages' gs fields all, the image pages' at or above base >> 8), and the cursor restarts at g_gs_texture_allocation_start.
        if (dev_env("GC_DEBUG_HUDTICK") != nullptr) {
            mod.info("HUDTICK t=" + std::to_string(g_st.tick) + " native " + page_of(mod, 0xEA6B) + " | " + page_of(mod, 0xEA77) + " | ours " +
                     page_of(mod, kKeys[0]) + " " + page_of(mod, kKeys[1]) + " | cursor " + hex(mem.read<std::uint32_t>(mod.relocate(D.gs_cursor))) + " start " +
                     hex(mem.read<std::uint32_t>(mod.relocate(D.gs_start))) + bounds_of(mem, arena, false));
        }
    }
}

}  // namespace gcmod
