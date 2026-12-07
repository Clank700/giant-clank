#include "gamedata.hpp"
#include "gcmod.hpp"

#include <cstdlib>
#include <string>
#include <filesystem>
#include <system_error>
#include <vector>

namespace fs = std::filesystem;

namespace gcmod {

namespace {

std::string g_own_data;


// The layout the mod used before interface 1.33: a game's folder beside the running game's (the
// launcher's <install>/active/<game>/data), GC_RAC2_DIR for RAC2 (tests), then the launcher's default
// install in the user's home. The first candidate that holds the game's iso_data wins.
std::string guessed_folder(const std::string& game, const std::string& own_data) {
    if (game == "rac1") {
        return own_data;  // the running game's own folder
    }
    std::vector<fs::path> cands;
    cands.push_back(fs::path(own_data) / ".." / ".." / game / "data");
    if (const char* env = dev_env("GC_RAC2_DIR"); env != nullptr && game == "rac2") cands.push_back(env);
#ifdef _WIN32
    if (const char* up = std::getenv("USERPROFILE")) cands.push_back(fs::path(up) / "OpenRAC" / "active" / game / "data");
#else
    if (const char* home = std::getenv("HOME")) cands.push_back(fs::path(home) / "OpenRAC" / "active" / game / "data");
#endif
    std::error_code ec;
    for (const fs::path& c : cands) {
        if (fs::is_directory(c / "iso_data" / game, ec)) return c.string();
    }
    return "";
}

}  // namespace

void set_own_data_folder(const std::string& folder) {
    g_own_data = folder;
}

const std::string& own_data_folder() {
    return g_own_data;
}

std::string game_data_folder(openrac::Mod& mod, const std::string& game, const std::string& own_data) {
    if (mod.has_game_data()) {
        std::string folder;
        const int result = mod.game_data_dir(game, folder);
        if (result > 0) {  // the folder's length: installed, the path is set
            mod.info("game data: " + game + " = " + folder);
            return folder;
        }
        if (result == OPENRAC_HOOK_REFUSED) {
            mod.warn("game data: " + game + " is refused: the manifest does not declare it in \"reads_games\"");
            return "";
        }
        if (result == OPENRAC_HOOK_UNKNOWN) {
            // The port cannot say (its data folder is not in the launcher's layout): the guessed one.
            const std::string guessed = guessed_folder(game, own_data);
            mod.info("game data: " + game + " the port cannot say; guessed " + (guessed.empty() ? std::string("none") : guessed));
            return guessed;
        }
        mod.info("game data: " + game + " is not installed or not extracted");
        return "";
    }
    return guessed_folder(game, own_data);
}

void probe_games([[maybe_unused]] openrac::Mod& mod) {
    mod.info("probe: has_game_data " + std::string(mod.has_game_data() ? "yes" : "no"));
    for (const std::string game : {std::string("rac1"), std::string("rac2")}) {
        std::string folder;
        const int result = mod.game_data_dir(game, folder);
        mod.info("probe: game_data_dir " + game + " = " + std::to_string(result) + " " + folder);
    }
}

}  // namespace gcmod
