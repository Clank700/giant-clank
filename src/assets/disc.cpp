// Port of research/tools/rac1disc.py Disc/level(). Offsets: toc.cpp:80-90, toc.cpp:152-185, disc.cpp:240-284.
#include "disc.hpp"

#include <cstring>

namespace gcassets {
namespace {

constexpr uint32_t kTocSector = 1500;
constexpr uint32_t kTocSize = 0x2960;
constexpr uint32_t kLevelTableAt = 0x28C8;     // toc.h:120-132, 8 bytes per level: (sector, unknown)
constexpr uint32_t kLevelHeaderSize = 0x2434;
constexpr uint32_t kLevelContainerSize = 0x58;
constexpr uint32_t kLevelCount = 19;

uint32_t U32(const uint8_t* p) {
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}

}  // namespace

bool Disc::Open(const std::string& path, std::string& err) {
    f_.close();
    f_.clear();
    f_.open(path, std::ios::binary);
    if (!f_) {
        err = "cannot open disc image: " + path;
        return false;
    }
    // Volume descriptor at sector 16: byte 0 is the type, bytes 1..5 must be "CD001".
    std::vector<uint8_t> vd;
    if (!Read(16, 0, 6, vd, err)) return false;
    if (std::memcmp(vd.data() + 1, "CD001", 5) != 0) {
        err = "not a cooked 2048-byte image (no CD001 at sector 16)";
        return false;
    }
    if (!Read(kTocSector, 0, kTocSize, toc_, err)) return false;
    if (U32(toc_.data()) != 1) {
        err = "unexpected TOC version";
        return false;
    }
    return true;
}

bool Disc::Read(uint32_t sector, uint32_t offset, uint32_t size, std::vector<uint8_t>& out, std::string& err) {
    out.clear();
    if (!f_.is_open()) {
        err = "disc not open";
        return false;
    }
    const uint64_t pos = uint64_t(sector) * kSectorSize + offset;
    f_.clear();
    f_.seekg(static_cast<std::streamoff>(pos), std::ios::beg);
    out.resize(size);
    if (size != 0) {
        f_.read(reinterpret_cast<char*>(out.data()), static_cast<std::streamsize>(size));
        if (f_.gcount() != static_cast<std::streamsize>(size)) {
            out.clear();
            err = "short read at sector " + std::to_string(sector) + " offset " + std::to_string(offset);
            return false;
        }
    }
    return true;
}

bool Disc::LevelHeaderSector(uint32_t n, uint32_t& sector, std::string& err) const {
    sector = 0;
    if (n >= kLevelCount) {
        err = "level slot out of range: " + std::to_string(n);
        return false;
    }
    const size_t at = kLevelTableAt + 8 * size_t(n);
    if (at + 8 > toc_.size()) {
        err = "TOC too short for level table";
        return false;
    }
    sector = U32(toc_.data() + at);
    return true;
}

bool Disc::ReadLevel(uint32_t n, Level& out, std::string& err) {
    out = Level();
    out.id = n;
    uint32_t hsec = 0;
    if (!LevelHeaderSector(n, hsec, err)) return false;

    std::vector<uint8_t> h;
    if (!Read(hsec, 0, kLevelHeaderSize, h, err)) return false;
    if (U32(h.data()) != n) {
        err = "level header id mismatch for slot " + std::to_string(n);
        return false;
    }
    out.header_sector = hsec;
    out.header = h;
    out.data_sector = U32(h.data() + 8);
    out.data_sectors = U32(h.data() + 12);

    // Container: overlay@0 sound_bank@8 core_index@0x10 gs_ram@0x18 hud_header@0x20 hud_banks[5]@0x28 core_data@0x50.
    std::vector<uint8_t> c;
    if (!Read(out.data_sector, 0, kLevelContainerSize, c, err)) return false;
    auto ext = [&c](size_t at) {
        Extent e;
        e.offset = U32(c.data() + at);
        e.size = U32(c.data() + at + 4);
        return e;
    };
    out.overlay = ext(0x00);
    out.sound_bank = ext(0x08);
    out.core_index = ext(0x10);
    out.gs_ram = ext(0x18);
    out.hud_header = ext(0x20);
    for (int i = 0; i < 5; ++i) out.hud_banks[i] = ext(0x28 + 8 * size_t(i));
    out.core_data = ext(0x50);
    return true;
}

bool Disc::ReadBlob(const Level& lv, const Extent& ext, std::vector<uint8_t>& out, std::string& err) {
    return Read(lv.data_sector, ext.offset, ext.size, out, err);
}

}  // namespace gcassets
