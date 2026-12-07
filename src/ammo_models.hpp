// Giant Clank's two ammunitions as 3D models (playtest 7). MIT licensed.
//
// Derived at run time from the player's own installs and written into the mod's own folder, never bundled:
//   cannon (Triangle) ammo     the Bomb Glove's ammo canister (class 226, level 1's own model) in blue (every colour of its texture becomes its own blue, the
//                              number of colours kept), its printed pictogram replaced by RAC2's ring ball (the cannon's pictogram of the vendor strip)
//   rockets ammo               the rocket Giant Clank fires (class 256 of level 15), stood upright, with its own texture and RAC2's rocket printed on it
// The models read like the game's own pickups: the same units and the same footprint (z up from 0, about 24 high), so one matrix places any of them.
#pragma once

#include <cstdint>
#include <filesystem>
#include <string>
#include <vector>

namespace gcmod {

constexpr const char* kAmmoCannonGlb = "gc/ammo/ammo_cannon.glb";
constexpr const char* kAmmoRocketsGlb = "gc/ammo/ammo_rockets.glb";
constexpr const char* kAmmoChargeGlb = "gc/ammo/part_000.glb";   // the transformation charge: Giant Clank's head (mod.cpp derive_charge_head)

struct AmmoPictogram {
    int w = 0, h = 0;
    std::vector<std::uint8_t> rgba;   // alpha = coverage 0..255 (the colour is ignored: it is printed as ink)
};

// Writes the two models and their textures (<plugin>/gc/ammo, <plugin>/gc/textures) from <data>/port/<version>/level_01 and level_15. `cannon_pic`
// is the ring ball (may be empty: the old printing is then only erased). The blue is a gradient map that keeps the texture's number of distinct colours. Skips work already done (a stamp file).
// Returns true when both files exist afterwards; `why` says what failed.
bool ammo_models_derive(const std::filesystem::path& plugin_dir, const std::filesystem::path& data_dir, const std::string& version,
                        const AmmoPictogram& cannon_pic, const AmmoPictogram& rocket_pic, std::string& why);

// A 32 x 32 picture of an ammunition model for the HUD's ammo boxes: indexed texels (0 transparent) and a palette of RGBA with alpha 0..128 (the game's HUD
// banks' range), rendered at run time from the derived model and its texture.
struct HudPicture {
    static constexpr int kSize = 32;
    bool ok = false;
    std::vector<std::uint8_t> texels;   // kSize * kSize
    std::uint8_t palette[256][4] = {};
};

// Renders the two pictures (cannon, rockets) from the derived files. Returns true when both are ready.
bool ammo_hud_pictures(const std::filesystem::path& plugin_dir, HudPicture& cannon, HudPicture& rockets);

// The transformation charge's picture: its head model rendered (`rgba`: 32 x 32, the alpha is the coverage; `box`: the same quantized for the HUD box).
bool ammo_charge_pictures(const std::filesystem::path& plugin_dir, std::vector<std::uint8_t>& rgba, HudPicture& box);

// 255 colours (index 0 transparent) of a 32 x 32 RGBA8 picture, as the HUD banks hold them.
bool ammo_quantize_rgba(const std::vector<std::uint8_t>& rgba, HudPicture& out);

}  // namespace gcmod
