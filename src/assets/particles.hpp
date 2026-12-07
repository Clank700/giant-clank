// Particle, FX and moby texture decode for the Giant Clank effects, read at run time from the player's own disc.
// Port of research/tools/particles.py (the Python decoder is the reference; research/findings/16-particle-textures.md
// names the decomp and port lines behind every rule). Nothing here is bundled: every pixel comes from the disc.
// No exceptions: every call returns false and sets `err` on failure.
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "disc.hpp"

namespace gcassets {

// An RGBA8 image, row-major from the top, alpha 0..255 (GS alpha 0x80 = opaque, as the port maps it).
struct ParticleImage {
    uint32_t width = 0;
    uint32_t height = 0;
    std::vector<uint8_t> rgba;  // width * height * 4
};

// The texture tables of one level that the effects read, copied out of the disc (core index, core data slices, gs_ram).
// Built by LoadParticleAssets; the decoders below read it and never touch the disc again.
struct ParticleAssets {
    std::vector<uint8_t> index;        // core index (raw)
    std::vector<uint8_t> textures;     // core data [textures block .. part bank): moby pixels
    std::vector<uint8_t> part_bank;    // core data [part bank .. fx bank): particle palettes and 32 x 32 pixels
    std::vector<uint8_t> fx_bank;      // core data [fx bank .. end): FX palettes and pixels (GetEffectTex)
    std::vector<uint8_t> gs_ram;       // the level container's gs_ram: moby CLUTs at block * 0x100
    uint32_t part_count = 0;           // core +0x50 (58 on level 15)
    uint32_t part_offset = 0;          // core index offset of the part_textures table (+0x54)
    uint32_t fx_count = 0;             // core +0x58 (46 on level 15)
    uint32_t fx_offset = 0;            // core index offset of the fx_textures table (+0x5C)
    uint32_t moby_count = 0;           // core +0x38
    uint32_t moby_offset = 0;          // core index offset of the moby_textures table (+0x3C)
    uint32_t part_defs_offset = 0;     // core +0x6C
};

// Particle types (the decomp's PartTypeNN; the spawn function is in brackets) and what the Giant Clank effects use.
namespace gc_particles {
constexpr uint32_t kBlastFade = 0x45;      // spawn_mode_controlled_rotating_alpha_fade_particle, sentrybot.c:2266
constexpr uint32_t kMissileSmoke = 0x22;   // quartu_missile_smoke_texture_ptr (sentrybot.c:1820)
constexpr uint32_t kTrailPuff = 0x2C;      // PartType44Spawn (sentrybot.c:1823)
constexpr uint32_t kBurstSpark = 0x15;     // spawn_burst (sentrybot.c:1828)
constexpr uint32_t kSpark = 0x0F;          // spawn_shrinking... default texture (sentrybot.c:1932)
constexpr uint32_t kExplosionPuff = 0x0B;  // PartType11Spawn (sentrybot.c:1976)
constexpr uint32_t kExplosionFade = 0x08;  // spawn_particle_alt_9768 (sentrybot.c:1999), animated 10 frames
constexpr uint32_t kBlastGlow = 0x05;      // PartType05Spawn (sentrybot.c:2198)
constexpr uint32_t kBlastSpark = 0x16;     // quartu_charged_blast_texture_ptr (sentrybot.c:2255)
constexpr uint32_t kAttachedFade = 0x1A;   // spawn_source_attached_fading_effect_particle (sentrybot.c:2246)
constexpr uint32_t kHeroGlowFx = 11;       // GetEffectTex(11) in draw_offset_textured_effect_quad (hero glow)
constexpr uint32_t kGlowMoby = 44;         // moby texture of the explosion glow moby, class 0x70 (moby_0044)
}  // namespace gc_particles

// Reads the level's core index, core data (WAD) and gs_ram from the disc. `level` is a level slot (15 = Quartu).
bool LoadParticleAssets(Disc& disc, uint32_t level, ParticleAssets& out, std::string& err);

// The particle texture index a particle of `particle_type` is spawned with: the first byte of its frame list in
// part_defs (decomp loaders.c:188-210, partupd.c:64).
bool ParticleTypeTexture(const ParticleAssets& a, uint32_t particle_type, uint8_t& texture, std::string& err);

// The frame list of a particle type (the texture indices it cycles through), for animated types.
bool ParticleTypeFrames(const ParticleAssets& a, uint32_t particle_type, std::vector<uint8_t>& frames, std::string& err);

// A particle texture from the part_textures table: 32 x 32 PSMT8 (linear) with a CSM1 CLUT, decoded to RGBA8.
bool ParticleTextureRgba(const ParticleAssets& a, uint32_t texture, ParticleImage& out, std::string& err);

// A particle texture's raw data, as the game stores it: its 1024 linear 8-bit indices and its 1024-byte palette (the
// SDK's openrac_api.particle_texture_register takes these). False unless it is a 32 x 32 texture in the part bank.
bool ParticleTextureRaw(const ParticleAssets& a, uint32_t texture, std::vector<uint8_t>& indices, std::vector<uint8_t>& clut, std::string& err);

// An FX texture (GetEffectTex index): PSMT8 with a CSM1 CLUT from the FX bank, decoded to RGBA8.
bool FxTextureRgba(const ParticleAssets& a, uint32_t index, ParticleImage& out, std::string& err);

// A moby texture (moby_textures table): pixels in the textures block, CLUT in gs_ram, decoded to RGBA8.
bool MobyTextureRgba(const ParticleAssets& a, uint32_t index, ParticleImage& out, std::string& err);

}  // namespace gcassets
