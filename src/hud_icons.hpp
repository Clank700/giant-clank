// Giant Clank's HUD icon keys (research/findings/90-vendor-native.md sections 14 and 15). MIT licensed.
//
// The ammunition rows' pills and the ability row are drawn from the icon keys 0xEA60 + id (the level's HUD icon table, hud_icon_table at
// arena +0x1C, searched by Hud_GetIconIndex). Levels 1 and 15 have none of these keys, so the pills show the missing-icon picture.
// While the vendor is open this adds the keys to the HUD arena: the picture (RAC2's icon 0xEAA4 frame 1, the Clank head, decoded at run time
// from the RAC2 HUD.WAD) and four copied tables go in one _malloc_r block, and the arena's pointers move to the copies. The new pages have a
// GS block of 0, so the game's GetFrameTex allocates their blocks and queues their uploads on the first draw. When the vendor closes the
// arena gets the level's own pointers back and the block is freed. The level's own tables are never written.
#pragma once

#include <cstdint>
#include <vector>

#include "ammo_models.hpp"
#include "openrac/mod.hpp"

namespace gcmod {

// The injected ammunition tile (keys 0xEA60 + id, frame 3) as RGBA8, row-major from the top: the same pixels the arena's key shows. `stamp`
// changes with every injection (a caller compares it to redraw). Null while nothing is injected (the level's arena holds none of the keys).
struct AmmoTile {
    std::uint64_t stamp = 0;
    int w = 0, h = 0;
    std::vector<std::uint8_t> rgba;
};
const AmmoTile* hud_ammo_tile(int id);   // 0 cannon, 1 rockets, 2 charge portrait

// Set while Giant Clank is on: the keys are injected during play as well as while the vendor is open (the play HUD draws the tiles).
void hud_icons_play_wanted(bool wanted);
void hud_icons_enable_weapon_grid(bool enabled);
void hud_icons_suspend(openrac::Mod& mod, const char* reason);

// The in-play ammunition box is the game's own element (queued with the real weapons' keys 0xEA6A/0xEA6B and our counters): queued while
// `wanted`, hidden when not, once per level. hud_native_ammo_live() is true while the element is queued (the mod draws no ammo box then).
void hud_native_ammo_update(openrac::Mod& mod, bool weapons, bool charge = false);
bool hud_native_charge_supported(openrac::Mod& mod);
bool hud_native_charge_live();
bool hud_native_ammo_live();

// The RAC2 ammunition pictogram (decoded at run time from the player's RAC2 HUD.WAD, never bundled): `which` 0 the ring ball (the Giant Clank cannon), 1 the
// rocket. RGBA8, row-major from the top, w x h; the alpha (0..255) is the pictogram's coverage, the colour is not meaningful (it is drawn as ink).
bool hud_pictogram_rgba(openrac::Mod& mod, int which, std::vector<std::uint8_t>& rgba, int& w, int& h);

// The renders of the two ammunition models (ammo_models.hpp) for the in-play boxes: set once at load; they are injected as the keys 0xEAB0 / 0xEAB1 and the
// native element (hud_native_ammo_update) shows them. Without them the element shows the real weapons' pictures.
// `charge` is the transformation charge's (Giant Clank's head), `charge_rgba` its 32 x 32 RGBA render (the vendor tile's pictogram); not ready: charge.ok is false.
void hud_set_box_pictures(const HudPicture& cannon, const HudPicture& rockets, const HudPicture& charge, const std::vector<std::uint8_t>& charge_rgba);

// Called every tick. `vendor_open` is the vendor menu's state this tick. Injects while the vendor is open or play wants it.
void hud_icons_update(openrac::Mod& mod, bool vendor_open);

}  // namespace gcmod
