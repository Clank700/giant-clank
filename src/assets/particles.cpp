// Port of research/tools/particles.py. Rules and their sources (decomp and OpenRAC port file:line) are in
// research/findings/16-particle-textures.md. Every read is bounds-checked; failures return false with `err` set.
#include "particles.hpp"

#include <algorithm>
#include <cstddef>
#include <utility>

#include "wad.hpp"

namespace gcassets {
namespace {

// Core index header (port assets/disc/level.h LevelCoreHeader; the Python tool reads the same offsets).
constexpr size_t kCoreMobyTextures = 0x38;      // ArrayRange {count, offset}
constexpr size_t kCorePartTextures = 0x50;      // ArrayRange {count, offset}
constexpr size_t kCoreFxTextures = 0x58;        // ArrayRange {count, offset}
constexpr size_t kCoreTexturesBase = 0x60;      // s32, core data offset of the textures block
constexpr size_t kCorePartBank = 0x64;          // s32, core data offset of the part bank
constexpr size_t kCoreFxBank = 0x68;            // s32, core data offset of the FX bank
constexpr size_t kCorePartDefs = 0x6C;          // s32, core index offset of part_defs
constexpr size_t kPartEntry = 0x10;             // part_textures entry: palette, csa, texture, side
constexpr size_t kFxEntry = 0x10;               // fx_textures entry: palette, texture, width, height
constexpr size_t kMobyEntry = 0x10;             // CoreTextureEntry: data_offset, w, h, levels, palette, mip2, mip3
constexpr size_t kPartDefsOffsets = 0x10;       // part_defs: 4 words of header, then one offset per type
constexpr size_t kClutBytes = 1024;             // 256 RGBA32 entries
constexpr uint32_t kGsBlock = 0x100;            // gs_ram is addressed in 0x100-byte blocks

int32_t S32(const uint8_t* p) {
    return int32_t(uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24));
}
int16_t S16(const uint8_t* p) { return int16_t(uint16_t(p[0] | (p[1] << 8))); }

// True when [at, at + n) lies inside v. Offsets come from disc data, so they are signed and checked before use.
bool Fits(const std::vector<uint8_t>& v, int64_t at, uint64_t n) {
    return at >= 0 && uint64_t(at) + n <= uint64_t(v.size());
}

// Reads an ArrayRange-style table header: count at `at`, offset at `at + 4`, with the entry size checked against
// the index. Returns the entry base (index-relative) or fails.
bool TableAt(const std::vector<uint8_t>& index, size_t at, size_t entry, uint32_t& count, uint32_t& offset,
             std::string& err, const char* what) {
    if (!Fits(index, int64_t(at), 8)) {
        err = std::string(what) + ": header outside the core index";
        return false;
    }
    const int32_t c = S32(&index[at]);
    const int32_t o = S32(&index[at + 4]);
    if (c < 0 || o < 0 || !Fits(index, o, uint64_t(c) * entry)) {
        err = std::string(what) + ": table outside the core index";
        return false;
    }
    count = uint32_t(c);
    offset = uint32_t(o);
    return true;
}

// The CSM1 palette swap (image.h:30-32): bits 3 and 4 of the index swap with 0x18 when they differ.
uint32_t ClutIndex(uint32_t i) { return ((i >> 3) & 1) != ((i >> 4) & 1) ? (i ^ 0x18) : i; }

// Indexed pixels + CLUT to RGBA8. GS alpha 0x80 is opaque: alpha doubles and clamps at 255 (as the port does).
void DecodeIndexed(const uint8_t* pixels, uint32_t w, uint32_t h, const uint8_t* clut, ParticleImage& out) {
    uint8_t pal[256][4];
    for (uint32_t i = 0; i < 256; ++i) {
        const uint8_t* e = clut + 4 * ClutIndex(i);
        pal[i][0] = e[0];
        pal[i][1] = e[1];
        pal[i][2] = e[2];
        pal[i][3] = uint8_t(std::min<int>(255, e[3] * 2));
    }
    out.width = w;
    out.height = h;
    out.rgba.resize(size_t(w) * h * 4);
    for (size_t p = 0; p < size_t(w) * h; ++p) {
        std::copy_n(pal[pixels[p]], 4, out.rgba.begin() + std::ptrdiff_t(4 * p));
    }
}

}  // namespace

bool LoadParticleAssets(Disc& disc, uint32_t level, ParticleAssets& out, std::string& err) {
    Level lv;
    if (!disc.ReadLevel(level, lv, err)) return false;
    if (!disc.ReadBlob(lv, lv.core_index, out.index, err)) return false;
    if (!disc.ReadBlob(lv, lv.gs_ram, out.gs_ram, err)) return false;

    std::vector<uint8_t> raw_core;
    if (!disc.ReadBlob(lv, lv.core_data, raw_core, err)) return false;
    std::vector<uint8_t> core;
    if (!WadDecompressIfWad(raw_core, core, err)) return false;

    const std::vector<uint8_t>& ix = out.index;
    if (ix.size() < 0xBC) {  // LevelCoreHeader is 0xbc bytes (level.h static_assert)
        err = "core index shorter than its header";
        return false;
    }
    if (!TableAt(ix, kCorePartTextures, kPartEntry, out.part_count, out.part_offset, err, "part_textures")) return false;
    if (!TableAt(ix, kCoreFxTextures, kFxEntry, out.fx_count, out.fx_offset, err, "fx_textures")) return false;
    if (!TableAt(ix, kCoreMobyTextures, kMobyEntry, out.moby_count, out.moby_offset, err, "moby_textures")) return false;
    if (!Fits(ix, int64_t(kCorePartDefs), 4)) {
        err = "core index too short for part_defs";
        return false;
    }
    const int32_t textures_base = S32(&ix[kCoreTexturesBase]);
    const int32_t part_bank = S32(&ix[kCorePartBank]);
    const int32_t fx_bank = S32(&ix[kCoreFxBank]);
    const int32_t part_defs = S32(&ix[kCorePartDefs]);
    if (textures_base < 0 || part_bank < textures_base || fx_bank < part_bank || part_defs < 0 ||
        uint64_t(fx_bank) > core.size()) {
        err = "core header: texture banks out of order or outside the core data";
        return false;
    }
    out.part_defs_offset = uint32_t(part_defs);

    // Slices of the core data, each running to the next known block start (port level.cpp block boundary rule).
    out.textures.assign(core.begin() + textures_base, core.begin() + part_bank);
    out.part_bank.assign(core.begin() + part_bank, core.begin() + fx_bank);
    out.fx_bank.assign(core.begin() + fx_bank, core.end());
    return true;
}

bool ParticleTypeTexture(const ParticleAssets& a, uint32_t particle_type, uint8_t& texture, std::string& err) {
    std::vector<uint8_t> frames;
    if (!ParticleTypeFrames(a, particle_type, frames, err)) return false;
    if (frames.empty()) {
        err = "particle type has no frame list";
        return false;
    }
    texture = frames[0];
    return true;
}

bool ParticleTypeFrames(const ParticleAssets& a, uint32_t particle_type, std::vector<uint8_t>& frames, std::string& err) {
    const std::vector<uint8_t>& ix = a.index;
    const size_t base = a.part_defs_offset;
    if (!Fits(ix, int64_t(base), kPartDefsOffsets)) {
        err = "part_defs header outside the core index";
        return false;
    }
    const int32_t count = S32(&ix[base]);
    const int32_t data_off = S32(&ix[base + 8]);
    const int32_t data_size = S32(&ix[base + 12]);
    if (count <= 0 || count > 0x100 || data_off < 0 || data_size < 0) {
        err = "part_defs: implausible header";
        return false;
    }
    if (!Fits(ix, int64_t(base) + kPartDefsOffsets, uint64_t(count) * 4) ||
        !Fits(ix, int64_t(base) + data_off, uint64_t(data_size))) {
        err = "part_defs: table outside the core index";
        return false;
    }
    // A type's list starts at its offset - data_off (0 means the blob's start); lists end at the next distinct start.
    auto start_of = [&](uint32_t t) -> int64_t {
        const int32_t o = S32(&ix[base + kPartDefsOffsets + 4 * size_t(t)]);
        return o == 0 ? 0 : int64_t(o) - data_off;
    };
    if (particle_type >= uint32_t(count)) {
        err = "particle type outside part_defs";
        return false;
    }
    const int64_t s = start_of(particle_type);
    if (s < 0 || s >= data_size) {
        err = "particle type has no frame list";
        return false;
    }
    int64_t end = data_size;
    for (uint32_t t = 0; t < uint32_t(count); ++t) {
        const int64_t other = start_of(t);
        if (other > s) end = std::min(end, other);
    }
    frames.assign(ix.begin() + int64_t(base) + data_off + s, ix.begin() + int64_t(base) + data_off + end);
    return true;
}

bool ParticleTextureRgba(const ParticleAssets& a, uint32_t texture, ParticleImage& out, std::string& err) {
    if (texture >= a.part_count) {
        err = "particle texture index outside part_textures";
        return false;
    }
    const uint8_t* e = &a.index[a.part_offset + kPartEntry * size_t(texture)];
    const int32_t palette = S32(e);
    const int32_t tex = S32(e + 8);
    const int32_t side = S32(e + 12);
    if (side <= 0 || side > 256 || !Fits(a.part_bank, palette, kClutBytes) ||
        !Fits(a.part_bank, tex, uint64_t(side) * uint64_t(side))) {
        err = "particle texture outside the part bank";
        return false;
    }
    DecodeIndexed(&a.part_bank[size_t(tex)], uint32_t(side), uint32_t(side), &a.part_bank[size_t(palette)], out);
    return true;
}

bool ParticleTextureRaw(const ParticleAssets& a, uint32_t texture, std::vector<uint8_t>& indices, std::vector<uint8_t>& clut, std::string& err) {
    if (texture >= a.part_count) {
        err = "particle texture index outside part_textures";
        return false;
    }
    const uint8_t* e = &a.index[a.part_offset + kPartEntry * size_t(texture)];
    const int32_t palette = S32(e);
    const int32_t tex = S32(e + 8);
    const int32_t side = S32(e + 12);
    if (side != 32 || !Fits(a.part_bank, palette, kClutBytes) || !Fits(a.part_bank, tex, 32 * 32)) {
        err = "particle texture is not a 32 x 32 texture in the part bank";
        return false;
    }
    indices.assign(a.part_bank.begin() + tex, a.part_bank.begin() + tex + 32 * 32);
    clut.assign(a.part_bank.begin() + palette, a.part_bank.begin() + palette + int32_t(kClutBytes));
    return true;
}

bool FxTextureRgba(const ParticleAssets& a, uint32_t index, ParticleImage& out, std::string& err) {
    if (index >= a.fx_count) {
        err = "fx texture index outside fx_textures";
        return false;
    }
    const uint8_t* e = &a.index[a.fx_offset + kFxEntry * size_t(index)];
    const int32_t palette = S32(e);
    const int32_t tex = S32(e + 4);
    const int32_t w = S32(e + 8);
    const int32_t h = S32(e + 12);
    // An absent entry (no size, or a negative offset) has nothing to decode.
    if (w <= 0 || h <= 0 || w > 1024 || h > 1024 || palette < 0 || tex < 0) {
        err = "fx texture entry is absent";
        return false;
    }
    if (!Fits(a.fx_bank, palette, kClutBytes) || !Fits(a.fx_bank, tex, uint64_t(w) * uint64_t(h))) {
        err = "fx texture outside the FX bank";
        return false;
    }
    DecodeIndexed(&a.fx_bank[size_t(tex)], uint32_t(w), uint32_t(h), &a.fx_bank[size_t(palette)], out);
    return true;
}

bool MobyTextureRgba(const ParticleAssets& a, uint32_t index, ParticleImage& out, std::string& err) {
    if (index >= a.moby_count) {
        err = "moby texture index outside moby_textures";
        return false;
    }
    const uint8_t* e = &a.index[a.moby_offset + kMobyEntry * size_t(index)];
    const int32_t data_off = S32(e);
    const int16_t w = S16(e + 4);
    const int16_t h = S16(e + 6);
    const int16_t palette = S16(e + 10);
    if (data_off < 0 || w <= 0 || h <= 0 || palette < 0) {
        err = "moby texture entry has no pixels";
        return false;
    }
    const uint64_t clut_at = uint64_t(palette) * kGsBlock;
    if (!Fits(a.textures, data_off, uint64_t(w) * uint64_t(h)) || !Fits(a.gs_ram, int64_t(clut_at), kClutBytes)) {
        err = "moby texture outside the textures block or gs_ram";
        return false;
    }
    DecodeIndexed(&a.textures[size_t(data_off)], uint32_t(w), uint32_t(h), &a.gs_ram[size_t(clut_at)], out);
    return true;
}

}  // namespace gcassets
