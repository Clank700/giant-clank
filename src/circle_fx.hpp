// The Circle missiles' effects, made by the game's own routines (sentrybot.c giant_clank_missile_update, 1700-2033). MIT licensed.
// The mod keeps the missile's flight and its hit for gameplay; every effect is a call of the game's routine with the arguments the
// game's own code passes (findings/86-circle-native.md). The missile body is the game's class-256 model, drawn by fx.cpp.
#pragma once
#include <cstdint>
#include <string>

#include "openrac/mod.hpp"

namespace gcmod {

// Once, at load: resolves the game's routines by name, reads the level-15 data the update reads from the player's disc (the two colour
// palettes and the camera blast's parameter template) and the game's frame time. Missing pieces only switch their effects off.
void circle_fx_init(openrac::Mod& mod, const std::string& data_dir);
void circle_fx_dev_check(openrac::Mod& mod, int tick);   // GC_DEBUG_L15CHECK (developers)

// One Circle missile's homing state: the game's moby data of the update (sentrybot.c D_29E8A0 / the spawn's HomingBoltVars, findings/86 O2).
struct CircleMissile {
    float speed = 0.0f, speed1 = 0.0f;      // d->speed (ramps to speed1) and d->speed1
    float yawvel = 0.0f, pitchvel = 0.0f;   // d->yawvel, d->pitchvel (the springs' velocities)
    float yaw0 = 0.0f, pitch0 = 0.0f;       // d->yaw0, d->pitch0: the heading it flies with while it has no target
    float zoff = 0.5f;                      // d->zoff: the aim height over the target
    float yaw = 0.0f, pitch = 0.0f;         // m->rot[2], m->rot[1]
    float prev_aim[3] = {};                 // d->v: the target's aim point last tick (the intercept's target velocity)
    int timer = 0;                          // d->timer: ticks left (the life)
    std::uintptr_t target = 0;              // d->target: the game's moby (0 none)
    std::uintptr_t owner = 0;               // d->owner: the hero's moby
    bool can_retarget = true;               // d->f38
    bool close_assist = false;              // modest close-foot assist for small/low targets under the high arm pods
    float vel[3] = {};                      // this tick's move (BuildSphericalOffset, sentrybot.c:1806)
};

// What the missile hit this tick (sentrybot.c:1850-1880): Terrain and Moby contacts make the contact; Despawn removes it silently.
enum class CircleHit { None, Terrain, Moby, Despawn };

// Acquire close targets around the body at `feet` and use the game's selector at the pod `pos` for longer shots.
void circle_missile_spawn(openrac::Mod& mod, CircleMissile& m, float pos[3], const float feet[3], float yaw);

// One missile's motion for this tick (sentrybot.c:1727-1806): the speed ramp, the aim at its target (the intercept), the springs and the
// velocity; fills m.vel. Call before circle_fx_flight, which takes m.vel.
void circle_missile_motion(openrac::Mod& mod, CircleMissile& m, const float pos[3]);

// One missile, one tick, before it moves (the game's flight block, sentrybot.c:1808-1828): the trail's two smoke particles and the burst.
// pos is the missile's place, vel its move this tick, dir its heading (unit).
void circle_fx_flight(openrac::Mod& mod, const float pos[3], const float vel[3], const float dir[3]);

// The hit test after the move (sentrybot.c:1837-1886): the coll_line record decides Terrain or Moby (hit point, normal and surface tangent
// from the record); no hit runs the timer and the hero-range test. `pos` is the missile's place after the move.
CircleHit circle_missile_hit(openrac::Mod& mod, CircleMissile& m, const float from[3], float pos[3], const float hero_pos[3], float hit[3],
                             float normal[3], float tangent[3], std::uintptr_t* contacted_moby = nullptr);

// The hero's yaw as the game's spawn call passes it: g_hero.motion.rot.f[2] (hero_movement.c:2392), not the moby's rotation.
float circle_hero_yaw(openrac::Mod& mod);

// The spawn's own coll_line from the owner's place to the muzzle (bolts_and_wrench.c:2350-2355): a hit moves `pos` to collision_hit_point.
void circle_spawn_check(openrac::Mod& mod, std::uintptr_t owner, float pos[3]);

// One missile at its contact, after it moved (the game's contact block, sentrybot.c:1915-2027, without the damage message and the sound):
// the sparks, the falling spark, the puffs, the glows and the camera blast (which makes the contact light and the blast moby).
// normal and tangent are the hit record's (unit); terrain selects the terrain branch (bc == 1) of the sparks.
void circle_fx_contact(openrac::Mod& mod, const float pos[3], const float vel[3], const float normal[3], const float tangent[3], bool terrain);

// The camera words the contact writes (sentrybot.c:2016-2025): distance from the camera eye, `eye`.
float circle_fx_shake_amplitude(float dist);

}  // namespace gcmod
