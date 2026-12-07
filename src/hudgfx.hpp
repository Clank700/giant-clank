// Giant Clank's HUD sprites, drawn as props. MIT licensed.
//   The vehicle gauge (RAC1 HUD icon 0x7558: housing, segmented fill, end ball) and two ammo icons (RAC2 HUD.WAD: rocket 0xEA70,
//   cannonball candidate 0xEA79) are decoded from the player's own discs at run time, written as PNG textures and quad .glb files
//   into the mod's folder, and drawn each tick as screen-locked quads placed just in front of the camera.
//   The SDK has no sprite or picture call, so a quad is a prop posed by matrix (see hudgfx_quad_matrix).
// Everything fails soft: a missing disc or HUD.WAD only leaves that group of sprites out (hudgfx_*_ready() say which).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "openrac/mod.hpp"

namespace gcmod {

// Derives the sprites and writes their files into out_dir, which must be <plugin folder>\gc\hud (the props are created from
// "gc/hud/<file>", relative to the mod folder, as prop_create needs). data_folder is the game's data folder
// (<install>\active\rac1\data): the RAC1 disc is data_folder\iso_data\rac1\disc.iso and RAC2's HUD.WAD is
// data_folder\..\..\rac2\data\iso_data\rac2\G\HUD.WAD. Props are made later, by hudgfx_draw, because prop_create only works in a level.
void hudgfx_init(openrac::Mod& mod, const std::string& data_folder, const std::string& out_dir);

// Poses (show) or hides the sprites for this tick. Call it every tick, during play, after the camera is set for this tick.
//   hp_fraction     vehicle health / 200, 0..1 (the fill's length is 27 + 221 * hp_fraction picture pixels, as the game draws it)
//   rockets, cannon the ammunition and its capacity (the icons dim as it falls)
//   ball_on         the end ball (the game shows it while the Triangle attack is cooling down)
//   view            the camera drawn this tick when the mod set it (camera_set); null: the game's own (camera_view)
//   screen_tint     RGBA of a veil over the whole picture, behind the HUD (null or alpha 0: none)
void hudgfx_draw(openrac::Mod& mod, float hp_fraction, int rockets, int rocket_max, int cannon, int cannon_max, bool show, bool ball_on,
                 const float screen_tint[4] = nullptr, const openrac_camera* view = nullptr, int charges = -1);

// Writes dir/name.png (the RGBA pixels, w x h) and dir/name.glb (a w x h quad textured with it, mesh units = pixels, y down).
bool hudgfx_write_sprite(const std::string& dir, const std::string& name, int w, int h, const std::vector<std::uint8_t>& rgba);

// Writes one PNG file (RGBA8, w x h, row-major from the top). Used for the textures the mod derives at run time.
bool hudgfx_write_png(const std::string& path, int w, int h, const std::vector<std::uint8_t>& rgba);

// Forgets the prop ids (a level change takes the props with it). The next hudgfx_draw makes them again.
void hudgfx_reset();

// LAGFIX begin (research/findings/52-first-use-lag.md): every HUD mesh path (relative to the mod folder), registered once by mod.cpp
// poll with the other meshes; files that were not written are the caller's to skip.
std::vector<std::string> hudgfx_mesh_paths();
// LAGFIX end

// SDKFEAT begin (research/findings/62-mod-sdk-features.md) -----------------------------------------------------------------------------
// The Triangle charge's screen colour change: the game takes green and blue from the picture with a subtractive blend. The mod draws it with the
// SDK's subtract blend (openrac_overlay.set_blend): a full-screen cyan (0, 255, 255) rectangle whose alpha follows the game's own schedule.
//   alpha   the game's own alpha byte of the charge's overlay (0 off, 1 .. 0x25 while charging, 0xFF from tick 58 of the charge); the factor is alpha / 128
void hudgfx_set_charge(int alpha);
bool hudgfx_blend_ready();   // the port draws the subtract blend (an overlay callback has seen it): false until the first frame is drawn, and on a port without it

// SDKFEAT end

bool hudgfx_overlay_active();   // the sprites go through the port's screen-space overlay (SDK 1.14), not props
bool hudgfx_gauge_ready();   // the gauge sprites were written
bool hudgfx_icons_ready();   // the RAC2 ammo icons were written (false: caller should fall back to text)

// Writes the PNG and .glb files only (no props, no mod needed). report gets a one-line status; gauge_ok / icons_ok may be null.
bool hudgfx_write_assets(const std::string& data_folder, const std::string& rac2_folder, const std::string& out_dir, std::string& report, bool* gauge_ok, bool* icons_ok);

// Column-major matrix that maps a quad's mesh units (picture pixels, x right, y down, z ignored) to the world, so that the
// quad covers the picture rectangle starting at (x0, y0) with its mesh's pixel size, placed `depth` game units in front of the
// camera. Uses the game's picture: 512 x 448, centred, with horizontal tangent 0.63 and vertical tangent 0.63 * 0.756 (PAL).
void hudgfx_quad_matrix(const openrac_camera& cam, float x0, float y0, float depth, float out[16]);

}  // namespace gcmod
