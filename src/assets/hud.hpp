// HUD header and texture bank decode (RAC1 level HUD and RAC2 G/HUD.WAD). Port of research/tools/rac1disc.py
// Hud class (hud.cpp:41-132, image.h:30-32) and research/tools/rac2_hud_icons.py load().
// No exceptions: failures return false and set `err`.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "disc.hpp"

namespace gcassets {

struct HudIcon {
    uint16_t id = 0;
    uint16_t frame_count = 0;
    uint16_t first_frame = 0;
    uint8_t anim = 0;
    uint8_t ticks_per_frame = 0;
};

struct HudImage {
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<uint8_t> rgba;    // width*height*4 bytes, row-major from the top, RGBA8
};

struct Hud {
    std::vector<uint8_t> header;                  // raw HUD header
    std::vector<std::vector<uint8_t>> banks;      // up to 5 texture/palette banks, already WAD-decompressed
    uint16_t icon_count = 0;
    uint16_t frame_count = 0;
    uint32_t icon_off = 0, frame_off = 0, pal_off = 0, tex_off = 0;
    uint32_t pal_total[8] = {};
    uint32_t tex_total[8] = {};
};

// Parses a HUD header and its banks (banks must already be decompressed).
bool HudParse(std::vector<uint8_t> header, std::vector<std::vector<uint8_t>> banks, Hud& out, std::string& err);

// Lists icons up to the 0xFFFF terminator.
bool HudListIcons(const Hud& hud, std::vector<HudIcon>& out, std::string& err);

// Finds one icon by id. Returns false (with `err` set) if it is not in the table.
bool HudFindIcon(const Hud& hud, uint16_t id, HudIcon& out, std::string& err);

// Decodes frame `frame` to RGBA8 (CSM1 palette swap, alpha 0x80 = opaque).
bool HudDecodeFrame(const Hud& hud, uint32_t frame, HudImage& out, std::string& err);

// The frame as the game stores it, unconverted: one byte per texel ((1 << w_log2) x (1 << h_log2), raster order) and the 1024-byte
// palette exactly as in the bank (CSM1 order). Copy them into the game's memory as they are: the game reads them the same way.
bool HudFrameRaw(const Hud& hud, uint32_t frame, std::vector<uint8_t>& texels, std::vector<uint8_t>& palette, uint8_t& w_log2, uint8_t& h_log2, std::string& err);

// Loads a RAC1 level's HUD (header plus its five banks, WAD-decompressed when needed).
bool HudLoadRac1Level(Disc& disc, const Level& level, Hud& out, std::string& err);

// Loads a RAC2 G/HUD.WAD file (slot 0 = header, slots 1..5 = banks). Layout per research/tools/rac2_hud_icons.py.
bool HudLoadRac2Wad(const std::string& path, Hud& out, std::string& err);

// Returns true when RAC2's G/HUD.WAD is available under `rac2_data` (either extracted at
// iso_data/rac2/G/HUD.WAD or inside iso_data/rac2/disc.iso on --boot-only installs such as Android).
bool HudHasRac2Wad(const std::string& rac2_data);

// Loads RAC2's G/HUD.WAD from `rac2_data` (extracted file first, then ISO-9660 G/HUD.WAD inside iso_data/rac2/disc.iso).
bool HudLoadRac2FromData(const std::string& rac2_data, Hud& out, std::string& err);

}  // namespace gcassets
