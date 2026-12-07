// The player's data folders of the installed games (OpenRAC interface 1.33, openrac_api.game_data_dir).
// Everything the mod reads from another game's disc (RAC2's HUD.WAD) or from its own (RAC1's disc.iso)
// goes through here: the port answers for the games the manifest's "reads_games" names; a port older than
// 1.34 cannot say, and then the mod uses the layout it used before (the guessed folders).
#pragma once

#include <string>

#include "openrac/mod.hpp"

namespace gcmod {

// The data folder of the installed game `game` ("rac1", "rac2"), or "" when it is not installed, not
// extracted, or refused (not in "reads_games"). `own_data` is the running game's folder (<install>/active/rac1/data).
std::string game_data_folder(openrac::Mod& mod, const std::string& game, const std::string& own_data);

// The running game's folder (<install>/active/rac1/data), set by the mod at load: the fallback's base.
void set_own_data_folder(const std::string& folder);
// Dev probe (GC_GAMEDATA_PROBE): logs the installed games and what game_data_dir answers for rac1 and rac2.
void probe_games(openrac::Mod& mod);
const std::string& own_data_folder();

}  // namespace gcmod
