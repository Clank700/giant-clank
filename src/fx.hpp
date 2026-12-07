// Giant Clank's attack effects. Where the SDK's particle_spawn (interface 1.25) covers an effect, the game's own particle routine makes it
// (fx.cpp, game_particle): the Triangle flight sparks. The Circle effects are the game's own calls (circle_fx.cpp). The other effects are screen-facing
// sprites of the game's own particle textures (decoded at run time from the player's disc, never shipped), as pooled props. The game's missile
// (class 256) and the landing ring (class 1427) are the game's own models, copied from the player's exported data.
// MIT licensed.
#pragma once
#include <string>

#include "openrac/mod.hpp"

namespace gcmod {

// Every sprite is one of the game's own particle / effect textures (decoded at run time from the player's disc, never shipped):
//   Glow  = the hero-glow effect texture (fx 11, a soft glow with a halo)       Core  = particle texture 2 (the bright glowing ball of the blast's glow sprite)
//   Spark = particle texture 57 (the cyan zigzag streak of the blast)           Fire  = particle texture 36 (the missile's orange trail puff)
//   Burst = particle texture 8 (the explosion's fire burst)                     Puff  = particle texture 30 (soft white glow)    Smoke = particle texture 1 (faint grey puff)
enum class FxKind { Glow, Core, Spark, Fire, Burst, Puff, Smoke, Count };

struct FxSpawn {
    FxKind kind = FxKind::Glow;
    float p[3] = {};
    float v[3] = {};          // per tick
    float gravity = 0.0f;     // added to v[2] each tick
    float size0 = 1.0f, size1 = 1.0f;   // world size at the start and at the end
    float a0 = 1.0f, a1 = 0.0f;         // opacity at the start and at the end
    float rgb[3] = {1, 1, 1};
    int life = 10;            // ticks
    float roll = 0.0f, droll = 0.0f;
};

// Decodes the game's particle textures from the disc (data_dir is the launcher's data folder of RAC1) into sprite meshes (gc/fx/) and copies the game's
// missile, landing-ring and glow-sphere models.
void fx_init(openrac::Mod& mod, const std::string& plugin_dir, const std::string& data_dir);
void fx_spawn(const FxSpawn& s);
// Poses every live particle for this tick (the camera is the one drawn this tick), frees the ended ones.
void fx_tick(openrac::Mod& mod, const openrac_camera& cam);
void fx_reset();                                 // level change: the props are gone
void fx_release_props(openrac::Mod& mod);          // gives every effect prop back to the port (the port shares 256 props among everything: a transformation scene needs room)
void fx_hide_all(openrac::Mod& mod);             // transform off: hide everything

// The game's own models.
bool fx_models_ready();
// LAGFIX begin (research/findings/52-first-use-lag.md): every mesh path the effects make props of (relative to the mod folder), so that
// the mod can register them with the port once, at a quiet moment (see mod.cpp, poll). Empty when the sprites / models are not there.
std::vector<std::string> fx_mesh_paths();
// LAGFIX end
int fx_missile_take(openrac::Mod& mod);          // a prop of the missile model (class 256), or -1
int fx_ring_take(openrac::Mod& mod);             // a prop of the landing ring (class 1427), or -1
void fx_model_give(openrac::Mod& mod, int prop, bool ring);
// Missile pose: along `dir`, at the game's scale (0.14518). Ring pose: flat disc, `scale` as the game's moby scale; tint and opacity.
void fx_missile_pose(openrac::Mod& mod, int prop, const float p[3], const float dir[3]);
void fx_ring_pose(openrac::Mod& mod, int prop, const float p[3], float scale, float alpha);

// Ready-made effects (the numbers come from observing the game's own Giant Clank next to the mod; see docs/DESIGN.md).
void fx_missile_smoke(const float p[3]);                         // one puff of the missile's trail (call each tick)
void fx_explosion(const float p[3]);                             // the missile's burst: glow, fire, embers
void fx_clock_tick();                                            // one play tick of the mod's combat (the tick number in the GC_PART_LOG lines)
int fx_clock_now();

}  // namespace gcmod
