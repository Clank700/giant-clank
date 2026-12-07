// Where Giant Clank's ammunition models (ammo_models.hpp) are drawn: the vendor's pad and the crate drops. MIT licensed.
#pragma once

#include <cstdint>
#include <string>

#include "openrac/mod.hpp"

namespace gcmod {

// At load: derives the models (ammo_models.cpp) from the player's installs and renders the HUD boxes' pictures from them (hud_icons.hpp).
void ammo_view_init(openrac::Mod& mod, const std::string& plugin_dir, const std::string& data_dir);
bool ammo_view_ready();

// The model handle of an ammunition (item 0 the cannon, 1 the rockets; made on first use in
// this level (-1: none). `matrix` is the mesh's placement for `where`: 0 a world pickup, 1 the vendor's pad.
int ammo_view_model(openrac::Mod& mod, int item);
void ammo_view_matrix(int item, int where, float out[16]);
void ammo_view_forget();   // the level changed: the handles are no more

// Called every tick while Giant Clank is owned: the pickups the crates dropped (their items are 0 and 1) are drawn with the models; the
// moby slots listed are overridden and the override is taken off when the moby goes. `crate_at` (the crate's position, null: none) tells the
// pickups of a break that is happening now from the game's own pickups of the same class.
void ammo_view_expect_drop(const float crate_at[3]);
void ammo_view_tick(openrac::Mod& mod, bool owned);

}  // namespace gcmod
