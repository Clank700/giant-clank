// Read-only reader for a cooked 2048-byte-sector Ratchet & Clank (RAC1, PAL) disc image.
// Port of research/tools/rac1disc.py (Disc, level container). No exceptions: failures return false and set `err`.
#pragma once

#include <cstdint>
#include <fstream>
#include <string>
#include <vector>

namespace gcassets {

constexpr uint32_t kSectorSize = 2048;

// (offset, size) pair as stored in the level container. The offset is relative to the level's data sector.
struct Extent {
    uint32_t offset = 0;
    uint32_t size = 0;
};

// One level's data container and header (disc.cpp: level(); level.h:35-45).
struct Level {
    uint32_t id = 0;
    uint32_t header_sector = 0;
    uint32_t data_sector = 0;
    uint32_t data_sectors = 0;
    std::vector<uint8_t> header;      // raw level header (0x2434 bytes)

    Extent overlay;
    Extent sound_bank;                // 989snd bank (not WAD-compressed)
    Extent core_index;
    Extent gs_ram;
    Extent hud_header;                // HUD header, raw
    Extent hud_banks[5];              // HUD banks, usually WAD-compressed
    Extent core_data;                 // WAD-compressed core data
};

class Disc {
public:
    // Opens the image and checks the ISO9660 "CD001" signature and the TOC version.
    bool Open(const std::string& path, std::string& err);

    // Reads `size` bytes at `sector * 2048 + offset`. Fails on a short read.
    bool Read(uint32_t sector, uint32_t offset, uint32_t size, std::vector<uint8_t>& out, std::string& err);

    // Reads and parses level slot `n` (0..18). Fills everything except the blobs.
    bool ReadLevel(uint32_t n, Level& out, std::string& err);

    // Reads a part of a level's data container (`ext` relative to the level's data sector).
    bool ReadBlob(const Level& lv, const Extent& ext, std::vector<uint8_t>& out, std::string& err);

    // Header sector of level slot n, from the TOC (0 on failure).
    bool LevelHeaderSector(uint32_t n, uint32_t& sector, std::string& err) const;

private:
    std::ifstream f_;
    std::vector<uint8_t> toc_;        // 0x2960 bytes at sector 1500
};

}  // namespace gcassets
