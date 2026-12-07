// Giant Clank mod: his attacks. MIT licensed.
//   Circle    two homing rockets from his arm pods (costs rocket ammo)
//   Square    punch combo: a hit sphere in front of him (free)
//   Triangle  charged cannon blast: an expanding sphere (costs a cannon ball, then a cooldown)
// The effects are glowing spheres drawn as props from a small mesh the mod writes itself; damage goes to enemies through the
// game's own hit message (openrac_api.moby_hit) with the masks the original attacks use.
#include <algorithm>
#include <cstdlib>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>

#include "blast_native.hpp"
#include "circle_fx.hpp"
#include "fx.hpp"
#include "gcmod.hpp"
#include "hudgfx.hpp"
#include "sounds.hpp"

namespace gcmod {
namespace {

// ---- Numbers copied from the game's own Giant Clank code (docs/DESIGN.md has the sources; "60" = per frame at 60 Hz) -----------
constexpr std::uint32_t kMaskRocket = 0x810000, kMaskSweep = 0x30000, kMaskBlast = 0x8B0000;
// Circle: S.rocket_damage 3.0 and S.rocket_radius 3.0 (settings): SendRadialMessageToMobys(0x810000, 3, 1, 3.0, 1.0, 1.0)
// Circle (findings/46-circle-trace.md, the native run circ46n, ticks from the state change to 0x5F = entry): clip 8 starts at entry + 8;
// the missiles leave at entry + 17 and every 27 ticks after (two per volley, when clip 8 crosses frame 4); the state ends at the first
// animation wrap (entry + 32, then every 27) at which Circle is up, so a release is felt at the next wrap and no volley follows it.
constexpr int kRocketClip60 = 8;                                  // clip 8 (the rocket loop) starts this many ticks after the press
constexpr int kRocketFire60 = 16;                                 // the first volley (the game's spawn: 16 ticks after the press, findings/86), and the period after it
constexpr int kRocketPeriod60 = 27;                               // clip 8 loops every 27 ticks (0.45 s)
constexpr int kRocketWrap60 = 32;                                 // the first animation wrap while Circle is held or released
constexpr int kRocketIdleClip = 0;                                // the idle clip the action hands back at its end
constexpr float kSweepRadius = 2.2f, kSweepDist = 1.8f;  // MobySphereHitDirectional(2.2, 0x30000, 40.0, 1.0): the damage is S.punch_damage (40)
constexpr int kClassDrekBoss = 1422;   // drek_final_boss_robot (editor/moby_classes.tsv)
constexpr float kBossReach = 40.0f;   // the punch also reaches him from this far (horizontal), see punch_sweeps
constexpr float kSweepAngle = 45.0f * 3.14159265f / 180.0f;        // three sweeps per frame at -45, 0 and +45 degrees
// Square (findings 89, native census and the Quartu code: hero_hud_and_actions.c case 96, hero_idle_animation.c case 0x60, hero_movement.c case 0x60):
// the press starts clip 9 at its gate, 6 ticks later; the gate's three sweeps run 28 ticks, the chain decision comes at the 28th (anim frame > 21,
// 25.5 for clip 11) with a press in the last 17 ticks, the next clip's gate is 13 ticks after the decision; no chain: the state ends at anim frame 28.5.
constexpr int kSqGate0 = 6, kSqBlend = 13, kSqWindow = 17;
// the blast's damage is S.blast_damage (20): SendRadialMessageToMobys(..., 0x8B0000, 2, 1, 20.0, ...)
constexpr float kBlastR0 = 3.0f, kBlastGrow60 = 1.0f / 3.0f;        // radius 3 + 40 * dt * frames * 0.5 (= 20 dt frames): 3 -> 23
constexpr int kBlastTicks60 = 60;
constexpr int kBlastRehit60 = 0;                                   // damage every tick (the findings: every frame)
constexpr int kBlastCharge60 = 86;                                 // findings/39, the game's own trace: the launch is 86 ticks after the press (the charge object stops being refreshed at 85)
constexpr int kBlastActLen60 = 95;                                 // the hero leaves state 0x61 at tick 95; the cooldown (301) starts then
constexpr int kBlastVoice60 = 35;                                  // voice 221 (class sound 0, bank 221) at tick 35
constexpr float kBlastFwd = 3.0f, kBlastUp = 5.0f;                 // the charge's centre (measured: 3 ahead, 5 up from his feet); once launched it flies on
// the Triangle cooldown is S.blast_cooldown_ticks (301 ticks at 60 a second: vehicle_triangle_cooldown = scale_ticks(0x12D))
constexpr float kRocketSpawnForward = 1.4f;                        // from the pod, along the heading
// Cross landing (findings/77): the game's sphere starts at half-scale 2.0 and grows by 15 * g_frame_time (0.3 a PAL update) per update,
// lives scale_ticks(25) = 30 updates and hurts through MobySphereHitDirectional each update (sentrybot.c:2049-2063).
// The Cross touchdown sphere (findings/89: the game's class 1427 moby, census of the native run): its update hurts with
// MobySphereHitDirectional each tick for 25 ticks from the tick after the touchdown: radius 2.25 + 0.25 a tick, damage 40, mask 0x30000, at the
// touchdown point. Its alpha is (25 - tick) * 127 / 40 of 128, and it is tinted 128,128,112.
constexpr float kRingR0 = 2.25f, kRingGrow = 0.25f;   // the damage is S.landing_damage (40)
constexpr int kRingLife = 25;
// The Cross descent (findings/77, native nat77d/e): from the apex to the touchdown, each tick, what stands at his feet within 3.5 (+1.0, the
// horizontal distance) is hurt for 40 (the game's case 94 of state 0x5E, hero_hud_and_actions.c:1786).
constexpr float kDescentR = 3.5f;   // the damage is S.landing_damage (40)

// the animation clips of Giant Clank's attacks (model clips seq_NN): Circle 8, Square 9..11, Triangle 12
constexpr int kClipRocket = 8, kClipPunch0 = 9, kClipBlast = 12;

struct Rocket {   // one Circle missile: its model (prop), its place and its heading; the game's homing state is in circle_fx (CircleMissile)
    int prop = -1;
    float p[3] = {}, dir[3] = {};
    CircleMissile m;
    bool fresh = true;   // spawned this tick: the game's moby first moves on the next update (sentrybot.c is a moby; the spawn is the hero's)
};
struct Glow {   // an explosion or the blast: a sphere that grows and fades
    int prop = -1;
    float c[3] = {};
    float r0 = 0, r1 = 0;
    int age = 0, life = 1;
    std::vector<std::pair<int, int>> hit;  // enemies this one has hurt: slot and the age at which (the blast hurts again after 30 frames)
    bool hurts = false;
    float damage = 0;
    std::uint32_t mask = 0;
    float rgb[3] = {1.0f, 0.55f, 0.15f};
    bool bolt = false;            // the blast in flight: its look and its growing damage radius
};

struct Ring { int prop = -1; float p[3] = {}; int age = 0; };   // the landing sphere (class 1427)
std::vector<Ring> g_rings;

enum class Act { None, Rocket, Punch, Blast };

std::vector<Rocket> g_rockets;
std::vector<Glow> g_glows;
Act g_act = Act::None;
int g_act_age = 0, g_act_len = 0;
int g_punch_cur = 0;                      // the combo step (attack_record 0..2) of the punch in progress
bool g_sq_blend = false;                  // the clip is blending in (no sweeps until its gate)
int g_sq_gate = 0;                        // the attack age at which the current clip's gate opens
int g_sq_clock = 0, g_sq_last = -1000;    // ticks counted for the chain window, and the tick of the last Square press
int g_cannon_cd = 0;
float g_tint[4] = {0, 0, 0, 0};  // the veil over the picture while charging (the game turns the screen red)
float g_punch_hand_prev[2][3] = {};
bool g_punch_hand_valid[2] = {};
int g_punch_hand_rec = -1;

int ticks60(int n) { return static_cast<int>(n * D.ticks_per_second / 60.0f + 0.5f); }

float dist(const float a[3], const float b[3]) {
    const float x = a[0] - b[0], y = a[1] - b[1], z = a[2] - b[2];
    return std::sqrt(x * x + y * y + z * z);
}

std::vector<openrac_moby> creatures(openrac::Mod& mod) {
    std::vector<openrac_moby> out;
    for (const openrac_moby& m : mod.moby_list())
        if ((m.flags & OPENRAC_MOBY_CREATURE) && !(m.flags & (OPENRAC_MOBY_DEAD | OPENRAC_MOBY_HIDDEN)) && m.state < 0x80 && m.oclass != 0) out.push_back(m);
    return out;
}

// LANDPROBE begin (findings/77): developers, GC_PROBE_LAND=1. The landing sphere and the creatures placed at known distances, logged the
// same way in the game's own run (REF mode, probe_native below) and in the mod's run (MHIT lines here). Logs only; no behaviour change.
namespace probe {
int t = 0;          // frames since the probe started (one per game tick)
int land_t = -1;    // the mod's landing tick (combat_landing)
bool on() { return dev_env("GC_PROBE_LAND") != nullptr; }
}  // namespace probe
// LANDPROBE end

void hurt(openrac::Mod& mod, const openrac_moby& m, float damage, std::uint32_t mask, int attacker, const float from[3]) {
    if (probe::on())
        mod.info("MHIT t=" + std::to_string(probe::t) + " rel=" + std::to_string(probe::t - probe::land_t) + " victim=" + std::to_string(m.slot) +
                 " class=" + std::to_string(m.oclass) + " dist=" + std::to_string(dist(m.position, from)) + " dmg=" + std::to_string(damage) +
                 " mask=" + std::to_string(mask));
    openrac_hit h{};
    h.size = sizeof h;
    h.victim = m.slot;
    h.attacker = attacker;
    h.mask = mask;
    h.damage = damage;
    std::memcpy(h.position, m.position, sizeof h.position);
    for (int i = 0; i < 3; ++i) h.velocity[i] = (m.position[i] - from[i]) * 0.1f;
    mod.moby_hit(h);
}

void burst(openrac::Mod& mod, const float c[3], float radius, float damage, std::uint32_t mask, int attacker, const std::vector<openrac_moby>& targets,
           std::vector<std::pair<int, int>>* history = nullptr, int age = 0, int rehit = 0, int skip_slot = -1) {
    for (const openrac_moby& m : targets) {
        if (m.slot == skip_slot) continue;
        if (dist(m.position, c) > radius + 1.0f) continue;
        if (history) {   // the game gives each victim one hit per timer period
            auto it = std::find_if(history->begin(), history->end(), [&](const std::pair<int, int>& h) { return h.first == m.slot; });
            if (it != history->end()) {
                if (age - it->second < rehit) continue;
                it->second = age;
            } else {
                history->push_back({m.slot, age});
            }
        }
        hurt(mod, m, damage, mask, attacker, c);
        if (gcmod::dev_env("GC_DEBUG_COMBAT")) mod.info("hit slot " + std::to_string(m.slot) + " class " + std::to_string(m.oclass) + " dmg " + std::to_string(damage));
    }
}

// The Circle contact's screen shake: the words the game's own contact writes (sentrybot.c:2016-2025): l15_camera +0x160 = 0.4 - 0.0175 * distance
// when the contact is nearer than 20 (else 0.05), +0x168 = 25 ticks. The contact's light and effects are the game's own (circle_fx.cpp): the
// camera blast the contact makes is a moby whose own update makes the light.
namespace {

void contact_shake(openrac::Mod& mod, const float p[3]) {
    openrac_camera cv{};
    cv.size = sizeof cv;
    if (mod.api().camera_view(&cv) != OPENRAC_HOOK_OK) return;
    const float dx = cv.eye[0] - p[0], dy = cv.eye[1] - p[1], dz = cv.eye[2] - p[2];
    const float dist = std::sqrt(dx * dx + dy * dy + dz * dz);
    const float amp = dist < 20.0f ? 0.4f - dist * 0.0175f : 0.05f;
    // The game's own contact shake (sentrybot.c:2016-2025): amplitude 0.4 - distance * 0.0175 within 20 units, else 0.05, for scale_ticks(0x19) = 25 ticks, through the SDK's camera_shake
    // (it writes the level camera's own shake words, on PAL and NTSC-U).
    parity_note("camera_shake rocket", mod.camera_shake(0, amp, 25));   // (PARITY.md: a call that can be missing on one disc is counted)
    if (dev_env("GC_DEBUG_CIRCLETRACE")) mod.info("CT shake: dist " + std::to_string(dist) + " amp " + std::to_string(amp));
}

}  // namespace
// CIRCLETRACE end

}  // namespace

// TRIFX begin (findings/45-triangle-engine-effects.md, 62-mod-sdk-features.md): the charge's screen colour change. The game's charged blast takes green and
// blue from the picture with a subtractive blend: sentrybot.c fills a full-screen tint block at 0x15F430 (the executable's screen_tint_quad, the same address in
// every level, findings/39 item 2): +0 on, +4 rgba (alpha in the top byte), +8 the GS register word (0x1F00000042, destination - source * alpha / 128).
// With the SDK's subtract blend (interface 1.33, openrac_overlay.set_blend) the mod draws the same thing itself: a full-screen cyan (0, 255, 255) rectangle
// SUBTRACTED, its alpha following the game's own schedule (hudgfx.cpp), and writes nothing into the game's memory. Without it (an older port, or
// GC_TRI_ENGINE=1 in a developer build to compare the two) the mod writes the same four words each tick of the charge, so the engine draws it; the mod's red
// veil is the last fallback.
namespace {
bool g_tri_native = false;   // the engine's tint is on: the veil is not drawn
bool g_tri_sdk = false;      // the mod's subtract overlay is on (hudgfx.cpp): the veil is not drawn
bool g_tri_wrote = false;    // the mod wrote the block: it clears it when the charge ends or the mod stops
bool g_tri_failed = false;   // the block did not take the words: the veil does the job from now on

bool tri_native_allowed(openrac::Mod& mod) {
    return !g_tri_failed && D.tint_block != 0 && !dev_env("GC_TRI_VEIL");   // a disc without a verified tint block: the veil
}
// The SDK's route: the port draws the subtract blend (and any disc: nothing of the game's is touched). Developers: GC_TRI_ENGINE=1 / GC_TRI_VEIL=1 force the others.
bool tri_sdk_allowed() {
    return hudgfx_blend_ready() && !dev_env("GC_TRI_VEIL");
}

// Writes the four words and reads them back. False when they do not read back (the block is not the game's here).
bool tri_block_write(openrac::Mod& mod, std::uint32_t on, std::uint32_t rgba, std::uint32_t reg_lo, std::uint32_t reg_hi) {
    const auto mem = mod.memory();
    const std::uint32_t want[4] = {on, rgba, reg_lo, reg_hi};
    for (std::uint32_t i = 0; i < 4; ++i) mem.write<std::uint32_t>(D.tint_block + 4 * i, want[i]);
    for (std::uint32_t i = 0; i < 4; ++i)
        if (mem.read<std::uint32_t>(D.tint_block + 4 * i) != want[i]) return false;
    return true;
}
}  // namespace

// Turns the engine's tint off and forgets it: the charge's end, a level change, death, the transformation off.
void combat_tri_clear(openrac::Mod& mod) {
    g_tri_native = false;
    if (g_tri_sdk) hudgfx_set_charge(0);
    g_tri_sdk = false;
    if (g_tri_wrote) {
        tri_block_write(mod, 0, 0, 0, 0);   // all four words back to what the game leaves at boot: nothing is drawn
        g_tri_wrote = false;
    }
}

namespace {
// Quartu increments f10 before tinting (sentrybot.c:2140–2180). Our blast spawns at age 7
// and updates first at age 8, so that first draw has alpha 1.
void tri_charge_tint(openrac::Mod& mod, int age) {
    if (age < 8) return;
    const int f10 = age - 7;
    const int alpha = f10 < 50 ? std::min(0x25, f10) : 0xFF;
    // The game's own words come first on the PAL disc (findings/81 section 4: its frame draw calls draw_fogged_fullscreen_sprite(0x15F430) once a tick
    // inside the world pass, before the mobys and the HUD, which the SDK's later overlay cannot do). The SDK's subtract overlay is the route for the
    // other discs, where the block's address is not known, and when the block refuses the words.
    if (!tri_native_allowed(mod) && tri_sdk_allowed()) {
        hudgfx_set_charge(alpha);
        if (!g_tri_sdk) mod.info("Triangle charge: the colour change is drawn with the SDK's subtract overlay");
        g_tri_sdk = true;
        return;
    }
    if (!tri_native_allowed(mod)) return;
    static bool said = false;
    if (!said) { said = true; mod.info("Triangle charge: the colour change is the game's own overlay words (its frame draw makes it)"); }
    const auto mem = mod.memory();
    if (!g_tri_wrote && mem.read<std::uint32_t>(D.tint_block) > 1) { g_tri_failed = true; return; }   // not the game's block: the on word is not a flag
    if (!tri_block_write(mod, 1, 0x00FFFF00u | (static_cast<std::uint32_t>(alpha) << 24), 0x42u, 0x1Fu)) {
        g_tri_failed = true;
        combat_tri_clear(mod);
        return;
    }
    g_tri_wrote = true;
    g_tri_native = true;
}

// Developers (GC_TRI_PROBE): which game functions the mod can reach by name in this build, logged once (findings/45, experiments 2 and 3).
void tri_probe(openrac::Mod& mod) {
    static bool done = false;
    if (done) return;
    done = true;
    const char* names[] = {"func_L00_0023EF78", "allocate_packed_color_point_light_slot", "func_L00_0023F1D0", "release_point_light_slot",
                           "func_L00_0026AA10", "PartType05Spawn", "func_L00_0026CA10", "func_L00_0026E940", "func_L00_002757E8",
                           "func_L15_0029FF90", "update_charged_blast", "func_00218930", "alloc_part_slot", "func_L15_0029FF90"};
    for (const char* n : names) {
        const void* p = mod.api().function(gcmod::fname(n));
        mod.info(std::string("TRIFX probe function ") + n + " -> " + (p ? "found" : "none"));
    }
    mod.info("TRIFX probe level " + std::to_string(mod.loaded_level()) + " version " + std::string(mod.version()));
    mod.info("TRIFX probe level_point_lights at " + std::to_string(mod.relocate_level(0, 0x1803C0)) + " data " + std::to_string(mod.relocate_level(0, 0x1805C0)));
}
}  // namespace
// TRIFX end

void combat_init(openrac::Mod& mod, const std::string& plugin_dir) {
    (void)mod; (void)plugin_dir;   // everything drawn comes from the game's own data (fx.cpp)
}

void combat_reset(openrac::Mod& mod) {
    (void)mod;  // props go with the level; after a transform off they are only hidden
    combat_tri_clear(mod);
    blast_native_clear(mod);   // the game's blast moby: deleted, its light released (findings/87)
    for (Rocket& r : g_rockets) fx_model_give(mod, r.prop, false);
    for (Ring& r : g_rings) fx_model_give(mod, r.prop, true);
    g_rings.clear();
    fx_hide_all(mod);
    g_rockets.clear();
    g_glows.clear();
    g_act = Act::None;
    g_cannon_cd = 0;
    g_tint[3] = 0.0f;
    g_sq_blend = false;
    g_punch_cur = 0;
    g_punch_hand_valid[0] = g_punch_hand_valid[1] = false;
    g_punch_hand_rec = -1;
}

bool combat_busy() { return g_act != Act::None; }

// The Square's lunge (findings 106, native hero_movement.c case 0x60): the ground speed of this tick, the step he moves forward along
// his yaw. Ramp +0.05 a tick (record 2: +0.04167) toward the target while the anim frame is in the window (records 0/1: 8..15 at 0.35,
// record 2: 11..20 at 0.50), else 0; decay 0.03889 (record 2: 0.03333) a tick. The native per-tick displacement is this speed (census).
// The step is taken by the caller after the game's update, and only when the place is clear (see combat_punch_stop).
namespace {
float g_lunge_gs = 0.0f, g_lunge_z0 = 0.0f;
bool g_lunge_stopped = false;
bool g_lunge_on = false;      // the lunge clip was running on the last combat_punch_frame call
bool g_lunge_fresh = false;   // the first lunge tick of a clip: its speed, start height and stop flag are reset
}
float combat_punch_advance(int rec, float af_in, float z) {
    const float af = af_in - 0.5f;   // the mod's punch clock runs one tick ahead of the native anim frame (census: a 6-tick hold became 7)
    const bool r2 = rec == 2;
    // Reset per clip (findings/106 lunge2): the first tick is not at anim frame 8.0 (the blend's last tick is skipped), so the reset is
    // keyed on the clip starting (combat_punch_frame turns on), not on the anim frame. A stop (wall, drop) then lasts for its clip only.
    if (g_lunge_fresh) { g_lunge_fresh = false; g_lunge_gs = 0.0f; g_lunge_z0 = z; g_lunge_stopped = false; }
    if (g_lunge_stopped || z < g_lunge_z0 - 3.7f) { g_lunge_gs = 0.0f; return 0.0f; }   // no support: the game's stop (stop_hero_motion_without_forward_support 3.7)
    const float up = r2 ? 0.04167f : 0.05f, down = r2 ? 0.03333f : 0.03889f, target = r2 ? 0.5f : 0.35f;
    const float lo = r2 ? 11.0f : 7.0f, hi = r2 ? 20.0f : 15.0f;
    const float tgt = (af >= lo && af < hi) ? target : 0.0f;
    if (g_lunge_gs < tgt) g_lunge_gs = std::min(g_lunge_gs + up, tgt);
    else g_lunge_gs = std::max(g_lunge_gs - down, tgt);
    return g_lunge_gs;
}
void combat_punch_stop() { g_lunge_stopped = true; g_lunge_gs = 0.0f; }   // a wall or a drop: no more lunge in this punch
// The Square's clip is running (not blending in): its combo step and anim frame, as combat_tick's punch block computes them.
bool combat_punch_frame(int& rec, float& af) {
    if (g_act != Act::Punch || g_sq_blend) { g_lunge_on = false; return false; }
    if (!g_lunge_on) { g_lunge_on = true; g_lunge_fresh = true; }
    rec = g_punch_cur;
    af = 8.0f + 0.5f * static_cast<float>(g_act_age - g_sq_gate);
    return true;
}
int combat_blast_age() { return g_act == Act::Blast ? g_act_age : -1; }
bool combat_cooling() { return g_cannon_cd > 0; }
void combat_screen_tint(float out[4]) {
    for (int i = 0; i < 4; ++i) out[i] = g_tint[i];
    // TRIFX begin: the engine (or the port's subtract overlay) draws the charge's tint while the mod has it on, so the veil is not drawn too
    if (g_tri_native || g_tri_sdk) out[3] = 0.0f;
    // TRIFX end
}

// Giant Clank's Cross landing: the landing sphere (the game's class 0x593). Called from mod.cpp on the landing tick (ground-gap heuristic;
// the game uses rail_land_frames == 1, findings/77 open item 1).
bool g_cross_edge = false;   // Cross was pressed this tick (set by the pad hook while he is Giant Clank)

// The game's own sphere hit (findings 89): MobySphereHitDirectional (func_L00_0025A8E8). Its definition (moby_ground_collision.c:741) is
// (moby, position, mask, radius, damage, scale, ...); the census of the native calls shows the same order (findings 89 section 2). The point is a guest address.
void game_sphere_hit(openrac::Mod& mod, const float p[3], float radius, std::uint32_t mask, float damage) {
    crates::detonate_explosive_in_sphere(mod, p, radius, false);
    using HitFn = void (*)(void*, void*, std::uint32_t, float, float, float, int, int, int);
    auto hit = reinterpret_cast<HitFn>(mod.api().function(gcmod::fname("func_L00_0025A8E8")));
    const std::uint32_t hero = mod.memory().read<std::uint32_t>(D.hero + 0x2080);   // the hero's moby (g_hero.moby, hero struct +0x2080)
    if (hit == nullptr || hero == 0) return;
    openrac::StackFrame room(mod, 16);
    const auto mem = mod.memory();
    for (openrac::gaddr k = 0; k < 3; ++k) mem.write<float>(room.address() + 4 * k, p[k]);
    hit(reinterpret_cast<void*>(static_cast<std::uintptr_t>(hero)), reinterpret_cast<void*>(static_cast<std::uintptr_t>(room.address())), mask, radius, damage, 1.0f, 0, 1, 0);
}

// Square's three sweeps of a tick (hero_movement.c case 0x60): 1.8 ahead, 1.4 up, at -45, 0 and +45 degrees from his heading. Radius 2.2, 0x30000, 40.
void punch_sweeps(openrac::Mod& mod, const Frame& f) {
    for (int i = 0; i < 3; ++i) {
        const float ang = f.yaw + (static_cast<float>(i) - 1.0f) * kSweepAngle;
        const float p[3] = {f.pos[0] + std::cos(ang) * kSweepDist, f.pos[1] + std::sin(ang) * kSweepDist, f.pos[2] + 1.4f};
        game_sphere_hit(mod, p, kSweepRadius, kMaskSweep, S.punch_damage);
    }
    // Drek's final-fight robot is far bigger than a fist's reach: the fists' spheres (radius 2.2, 1.4 up) do not touch his hit volumes, while the Cross
    // landing's (radius 3.5 at the feet, the same mask and damage) does. So while he is near, the three sweeps are also made at the feet with that radius.
    bool boss_near = false;
    for (const openrac_moby& m : mod.moby_list()) {
        if (m.oclass != kClassDrekBoss || (m.flags & OPENRAC_MOBY_DEAD)) continue;
        const float dx = m.position[0] - f.pos[0], dy = m.position[1] - f.pos[1];
        if (dx * dx + dy * dy < kBossReach * kBossReach) { boss_near = true; break; }
    }
    if (!boss_near) return;
    for (int i = 0; i < 3; ++i) {
        const float ang = f.yaw + (static_cast<float>(i) - 1.0f) * kSweepAngle;
        const float p[3] = {f.pos[0] + std::cos(ang) * kSweepDist, f.pos[1] + std::sin(ang) * kSweepDist, f.pos[2] - 1.0f};
        // The hand hits carry mask 0xB0000, and Drek's flinch (his sequence 0xE, with its sounds) needs the 0x80000 bit of the hit he is left with. A moby keeps the hit of the highest value (record_moby_hit), so
        // these sweeps (damage 40 against the hands' 4) would replace the hand's hit with one without the bit: they carry it too.
        game_sphere_hit(mod, p, kDescentR, kMaskSweep | 0x80000u, S.punch_damage);
    }
}

// Square's hand spheres (hero_movement.c case 0x60, findings 89): every tick of the clip the game's hit descriptor (func_L00_0025A8C0 with
// mask 0xB0000, scale 4, the heading) is made; then by attack record and anim frame coll_sphere_mobys (func_L00_001F2BE8) of radius 2.0 and
// mask 0x10 at a hand: record 0 hand 3 in anim frame (7, 14), record 1 hand 4 in (7, 14), record 2 hand 3 then hand 4 in (14, 21). The hit's
// moby is his hero moby (as the sweeps'). The native sets f8 = 1 and fC = 5627.925 after the make; the hand points are Frame::arm_points.
void punch_hands(openrac::Mod& mod, const Frame& f, int rec, float af) {
    using MakeFnPal = void (*)(void*, void*, std::uint32_t, void*, float);   // PAL func_L00_0025A8C0(descriptor, id_a, id_b, direction, scale)
    using MakeFnNtsc = void (*)(void*, void*, std::uint32_t, float, void*);  // NTSC FUN_L00_00259888(descriptor, source_moby, hit_mask, hit_priority, direction)
    using CollFn = int (*)(float, void*, int, void*, void*);
    void* make_raw = mod.api().function(gcmod::fname("func_L00_0025A8C0"));
    auto coll = reinterpret_cast<CollFn>(mod.api().function(gcmod::fname("func_L00_001F2BE8")));
    const std::uint32_t hero = mod.memory().read<std::uint32_t>(D.hero + 0x2080);
    if (make_raw == nullptr || coll == nullptr || hero == 0 || !f.have_arm_points) return;
    const auto mem = mod.memory();
    openrac::StackFrame desc(mod, 0x30);   // the hit descriptor (HitDescriptor: direction 0x00, id_b 0x14, unk 0x18/0x19, oclass 0x1A, scale 0x1C)
    openrac::StackFrame dir(mod, 16);
    openrac::StackFrame room(mod, 16);
    const float dv[4] = {std::cos(f.yaw), std::sin(f.yaw), 0.0f, 0.0f};   // (FastCos, FastSin of rot.z, 0)
    for (openrac::gaddr k = 0; k < 4; ++k) mem.write<float>(dir.address() + 4 * k, dv[k]);
    const auto dptr = reinterpret_cast<void*>(static_cast<std::uintptr_t>(desc.address()));
    const auto hptr = reinterpret_cast<void*>(static_cast<std::uintptr_t>(hero));
    const auto dirptr = reinterpret_cast<void*>(static_cast<std::uintptr_t>(dir.address()));
    if (mod.version() == "ntsc") reinterpret_cast<MakeFnNtsc>(make_raw)(dptr, hptr, 0xB0000u, 4.0f, dirptr);
    else reinterpret_cast<MakeFnPal>(make_raw)(dptr, hptr, 0xB0000u, dirptr, 4.0f);
    mem.write<float>(desc.address() + 0x08, 1.0f);            // f8
    mem.write<float>(desc.address() + 0x0C, 5627.925f);       // fC
    mem.write<std::uint8_t>(desc.address() + 0x18, 7);        // f18
    mem.write<std::uint8_t>(desc.address() + 0x19, 1);        // f19
    mem.write<std::uint16_t>(desc.address() + 0x1A, mem.read<std::uint16_t>(hero + 0x20));   // f1A: the hero's class (moby oclass)
    if (g_punch_hand_rec != rec) {
        g_punch_hand_valid[0] = g_punch_hand_valid[1] = false;
        g_punch_hand_rec = rec;
    }
    auto hit_hand = [&](int side) {
        const bool have_previous = g_punch_hand_valid[side];
        float delta[3] = {};
        float length = 0.0f;
        if (have_previous) {
            for (int k = 0; k < 3; ++k) delta[k] = f.arm_points[side][k] - g_punch_hand_prev[side][k];
            length = std::sqrt(delta[0] * delta[0] + delta[1] * delta[1] + delta[2] * delta[2]);
        }
        for (openrac::gaddr k = 0; k < 3; ++k) mem.write<float>(room.address() + 4 * k, f.arm_points[side][k]);
        const auto point = reinterpret_cast<void*>(static_cast<std::uintptr_t>(room.address()));
        const int endpoint_hit = coll(2.0f, point, 0x10, hptr, dptr);
        if (dev_env("GC_DEBUG_HANDS")) {
            std::string line = std::string(endpoint_hit != 0 ? "HAND HIT clock=" : "HAND path clock=") + std::to_string(fx_clock_now()) + " probe_t=" + std::to_string(probe::t) + " rec=" +
                               std::to_string(rec) + " joint=" + std::to_string(3 + side) + " af=" + std::to_string(af) + " from=";
            if (have_previous) line += std::to_string(g_punch_hand_prev[side][0]) + "," + std::to_string(g_punch_hand_prev[side][1]) + "," + std::to_string(g_punch_hand_prev[side][2]);
            else line += "none";
            line += " to=" + std::to_string(f.arm_points[side][0]) + "," + std::to_string(f.arm_points[side][1]) + "," + std::to_string(f.arm_points[side][2]) +
                    " length=" + std::to_string(length) + " endpoint_hit=" + std::to_string(endpoint_hit);
            mod.info(line);
        }
        // The native hand query checks only this tick's joint position. Sweep the animated fist path between
        // adjacent active frames with the same game sphere query and radius, so fast or airborne targets cannot
        // slip between poses. A clip/record transition invalidates the previous point above.
        if (endpoint_hit == 0 && have_previous) {
            if (length <= 6.0f) {
                const int segments = std::max(1, static_cast<int>(std::ceil(length)));
                for (int sample = 1; sample < segments; ++sample) {
                    const float t = static_cast<float>(sample) / static_cast<float>(segments);
                    for (openrac::gaddr k = 0; k < 3; ++k)
                        mem.write<float>(room.address() + 4 * k, g_punch_hand_prev[side][k] + delta[k] * t);
                    if (coll(2.0f, point, 0x10, hptr, dptr) != 0) {
                        if (dev_env("GC_DEBUG_HANDS"))
                            mod.info("HAND sweep hit probe_t=" + std::to_string(probe::t) + " rec=" + std::to_string(rec) + " joint=" +
                                     std::to_string(3 + side) + " sample=" + std::to_string(sample) + " length=" + std::to_string(length));
                        break;
                    }
                }
            }
        }
        std::memcpy(g_punch_hand_prev[side], f.arm_points[side], sizeof g_punch_hand_prev[side]);
        g_punch_hand_valid[side] = true;
    };
    // Operator: every enemy the fist touches is hurt for the whole swing, not just in the native clip's strike frames (records 0/1: anim 7..14, record 2:
    // 14..21): both hands are checked on every tick of the punch, the blend-in and the recovery included (the game's own query, radius 2.0, mask 0x10).
    (void)rec; (void)af;
    hit_hand(0);
    hit_hand(1);
}

// The Cross descent (hero_hud_and_actions.c case 94, findings 77): each tick from the apex to the touchdown, the game's sphere hit at his feet
// (motion.pos with z - 1.0, radius 3.5, damage 40).
void combat_descent(openrac::Mod& mod, const float feet[3]) {
    const float p[3] = {feet[0], feet[1], mod.memory().read<float>(D.hero + 0x88) - 1.0f};
    game_sphere_hit(mod, p, kDescentR, kMaskSweep, S.landing_damage);
}

void combat_landing(openrac::Mod& mod, const float at[3]) {
    if (dev_env("GC_DEBUG_COMBAT")) mod.info("ACT cross (landing) at tick " + std::to_string(fx_clock_now()));
    // The game's own camera shake of this touchdown (hero_hud_and_actions.c:1804-1806: amplitude 0.15, scale_ticks(30)); findings/70 measured the eye.
    // The SDK's countdown runs only in play, so a landing in a cutscene waits for play like the game's.
    bool shook = false;
    if (!dev_env("GC_DEBUG_NOSHAKE")) { shook = mod.camera_shake(0, 0.15f, 30); parity_note("camera_shake landing", shook); }
    Ring r;
    r.prop = fx_ring_take(mod);
    std::memcpy(r.p, at, sizeof r.p);
    if (probe::on()) { probe::land_t = probe::t; mod.info("MLAND t=" + std::to_string(probe::t) + " at " + std::to_string(at[0]) + " " + std::to_string(at[1]) + " " + std::to_string(at[2]) + " shake " + (shook ? "ok" : "refused")); }
    g_rings.push_back(std::move(r));
}

void combat_test_glow(openrac::Mod& mod, const float at[3]) {   // developers: every sprite kind in a row in front of the camera
    static int n = 0;
    ++n;
    if (n == 1) {
        for (int k = 0; k < static_cast<int>(FxKind::Count); ++k) {
            FxSpawn s;
            s.kind = static_cast<FxKind>(k);
            s.p[0] = at[0] - 12.0f + 4.0f * k; s.p[1] = at[1] - 6.0f; s.p[2] = at[2] + 10.0f;
            s.size0 = s.size1 = 3.5f; s.a0 = s.a1 = 1.0f; s.life = 400;
            fx_spawn(s);
        }
    }
    mod.info("test effect " + std::to_string(n));
}

void combat_hud(openrac::Mod& mod, std::vector<openrac_hud_text>& lines, bool icons) {
    auto mk = [&](const char* text, float x, float y) {
        openrac_hud_text t{};
        std::snprintf(t.text, sizeof t.text, "%s", text);
        t.x = x; t.y = y; t.scale = 0.8f;
        t.rgba[0] = t.rgba[1] = t.rgba[2] = 128; t.rgba[3] = 255;
        t.flags = OPENRAC_HUD_SHADOW;
        lines.push_back(t);
    };
    char buf[48];
    // with the icons (picture pixels 8,78 and 8,114, 32 square) the counts sit to their right; without them the lines carry a name
    if (S.infinite_ammo) std::snprintf(buf, sizeof buf, icons ? "inf" : "Rockets  inf");
    else std::snprintf(buf, sizeof buf, icons ? "%d" : "Rockets  %d", ammo_count(mod, 1));
    if (icons) mk(buf, 0.15f, 0.23f); else mk(buf, 0.84f, 0.86f);
    if (S.infinite_ammo) std::snprintf(buf, sizeof buf, icons ? "inf" : "Blast  inf");
    else std::snprintf(buf, sizeof buf, icons ? "%d" : "Blast  %d", ammo_count(mod, 0));
    if (icons) mk(buf, 0.15f, 0.32f); else mk(buf, 0.84f, 0.92f);
}

int combat_tick(openrac::Mod& mod, const Frame& f, int* ticks) {
    int start_clip = -1;
    if (g_act != Act::Punch || g_sq_blend) {
        g_punch_hand_valid[0] = g_punch_hand_valid[1] = false;
        g_punch_hand_rec = -1;
    }
    fx_clock_tick();   // the tick number of the GC_PART_LOG lines
    // TRIFX begin: the engine's tint is only for the charge: any other attack state clears it
    if (g_act != Act::Blast) combat_tri_clear(mod);
    // TRIFX end
    if (g_cannon_cd > 0) --g_cannon_cd;
    const float fwd[3] = {std::cos(f.yaw), std::sin(f.yaw), 0.0f};
    float c_blast[3] = {};   // the blast's place this tick (the game's set-position argument), given to blast_native_step while the attack runs

    // ---- the Square presses for the chain window (the chain itself is decided in the punch's block below)
    ++g_sq_clock;
    if (In.square) g_sq_last = g_sq_clock;

    // ---- starting an attack (one at a time)
    if (g_act == Act::None) {
        if ((In.circle || g_circle_held) && (S.infinite_ammo || ammo_count(mod, 1) > 0)) {
            // open-ended: the state lasts while Circle is up and ends at an animation wrap (see kRocketWrap60); clip 8 starts at +kRocketClip60
            g_act = Act::Rocket; g_act_age = 0; g_act_len = 1 << 20;
            if (dev_env("GC_DEBUG_COMBAT")) mod.info("ACT circle (rocket) starts, tick " + std::to_string(fx_clock_now()));
            lag::event("Circle: rocket attack starts");   // LAGFIX (research/findings/52): the probe
            // CIRCLETRACE begin (findings/46): the press
            if (dev_env("GC_DEBUG_CIRCLETRACE")) mod.info("CT press: rocket action starts (ammo " + std::to_string(ammo_count(mod, 1)) + ", infinite " + std::to_string(S.infinite_ammo ? 1 : 0) + ")");
            // CIRCLETRACE end
        } else if (In.square) {
            // the combo's first clip starts at its gate, kSqGate0 ticks after the press (the clip is blended in first)
            g_act = Act::Punch; g_act_age = 0; g_act_len = 1 << 20;
            g_punch_cur = 0; g_sq_blend = true; g_sq_gate = kSqGate0;
            if (dev_env("GC_DEBUG_COMBAT")) mod.info("ACT square (punch) starts, tick " + std::to_string(fx_clock_now()));
        } else if (In.triangle && g_cannon_cd <= 0 && (S.infinite_ammo || ammo_count(mod, 0) > 0)) {
            if (spend_cannon(mod)) {
                g_act = Act::Blast; g_act_age = 0; g_act_len = ticks60(kBlastActLen60);   // the game's clip 12 plays about 90 ticks: the charge, the launch, the recovery
                if (dev_env("GC_DEBUG_COMBAT")) mod.info("ACT triangle (blast) starts, tick " + std::to_string(fx_clock_now()));
                lag::event("Triangle: blast attack starts");   // LAGFIX (research/findings/52): the probe
                start_clip = kClipBlast;
                state_save(mod);
            
            // TRITRACE begin (findings/39)
            if (dev_env("GC_DEBUG_TRITRACE")) mod.info("TRI combat start: Triangle accepted (cannon cd " + std::to_string(g_cannon_cd) + ")");
            // TRITRACE end
            }
        }
        if (ticks) *ticks = g_act_len;
    }

    // ---- the running attack
    std::vector<openrac_moby> targets;
    bool have_targets = false;
    auto get_targets = [&]() -> const std::vector<openrac_moby>& { if (!have_targets) { targets = creatures(mod); have_targets = true; } return targets; };

    if (g_act == Act::Rocket) {
        // the clip: the native loop starts 8 ticks after the press and is not restarted while Circle is held (it loops by itself)
        if (g_act_age == ticks60(kRocketClip60)) {
            start_clip = kClipRocket;
            if (ticks) *ticks = 1 << 20;   // open-ended: the clip plays until the action ends (the end below hands back the idle clip)
        }
    }
    if (g_act == Act::Rocket && g_act_age >= ticks60(kRocketFire60) && (g_act_age - ticks60(kRocketFire60)) % ticks60(kRocketPeriod60) == 0) {
        // measured natively (findings/46): the volley spawns 16 ticks after the press (the census: spawn 1846, first flight 1847), then every 27 while the state holds (hero_movement.c:2385)
        // CIRCLETRACE begin (findings/46): the volley's tick
        if (dev_env("GC_DEBUG_CIRCLETRACE")) mod.info("CT volley at age " + std::to_string(g_act_age));
        // CIRCLETRACE end
        for (int side = 0; side < S.rockets_per_volley; ++side) {   // side 0 = the game's joint 3 (fired first), side 1 = joint 4 (mod.cpp arm_point_joint)
            if (!f.have_arm_points || !spend_rocket(mod)) break;
            Rocket r;
            r.prop = fx_missile_take(mod);   // the game's own missile model
            // hero_movement.c:2389-2392: the pod's point, 1.4 along the hero's yaw (motion rot z), then
            // spawn_giant_clank_missile (bolts_and_wrench.c:2302) with a = rz = that yaw, b = 0, c = 0.5; the game's auto aim picks the target.
            // The pod is Giant Clank's own joint (fr.arm_points: origin + yaw * joint translation, mod.cpp), not the Ratchet joints 3/4 (findings/86 round 7).
            const float yaw = circle_hero_yaw(mod);
            for (int k = 0; k < 3; ++k) r.p[k] = f.arm_points[side][k];
            // Only push the spawn 1.4 forward when no living creature is right inside Clank's arm reach,
            // so rockets never spawn past an enemy standing right at his feet/chest.
            bool very_close = false;
            for (const openrac_moby& m : get_targets()) {
                const float dx = m.position[0] - f.pos[0], dy = m.position[1] - f.pos[1], dz = m.position[2] - f.pos[2];
                if (dx * dx + dy * dy + dz * dz < 5.0f * 5.0f) { very_close = true; break; }
            }
            if (!very_close) {
                r.p[0] += std::cos(yaw) * kRocketSpawnForward;
                r.p[1] += std::sin(yaw) * kRocketSpawnForward;
            }
            r.dir[0] = std::cos(yaw); r.dir[1] = std::sin(yaw); r.dir[2] = 0.0f;
            circle_missile_spawn(mod, r.m, r.p, f.pos, yaw);
            if (gcmod::dev_env("GC_DEBUG_COMBAT")) {
                const int target_slot = r.m.target ? mod.moby_slot_of(static_cast<openrac::gaddr>(r.m.target)) : -1;
                int target_class = -1;
                float target_pos[3] = {};
                for (const openrac_moby& target : mod.moby_list()) {
                    if (target.slot != target_slot) continue;
                    target_class = target.oclass;
                    std::memcpy(target_pos, target.position, sizeof target_pos);
                    break;
                }
                mod.info("rocket fired, target ptr " + std::to_string(r.m.target) + " slot " + std::to_string(target_slot) + " class " +
                         std::to_string(target_class) + " pos " + std::to_string(target_pos[0]) + "," + std::to_string(target_pos[1]) + "," +
                         std::to_string(target_pos[2]));
            }
            g_rockets.push_back(r);
        }
        state_save(mod);
    }
    // the rocket state ends at an animation wrap while Circle is up (findings/46: the native 0x5F is left at the first wrap after the release)
    if (g_act == Act::Rocket && g_act_age >= ticks60(kRocketWrap60) && (g_act_age - ticks60(kRocketWrap60)) % ticks60(kRocketPeriod60) == 0 && !g_circle_held) {
        g_act = Act::None;
        start_clip = kRocketIdleClip;
        if (ticks) *ticks = 1;
        // CIRCLETRACE begin (findings/46): the end of the action
        if (dev_env("GC_DEBUG_CIRCLETRACE")) mod.info("CT end: wrap at age " + std::to_string(g_act_age) + ", Circle up: no");
        // CIRCLETRACE end
    }
    if (g_act == Act::Punch) {   // the combo of findings 89 (the game's state 0x60; the clip plays from its gate, see the constants)
        const int a = g_act_age;
        if (g_sq_blend && a >= g_sq_gate) {   // the clip's gate: it starts (the game's anim_changing clears), held until the next decision
            g_sq_blend = false;
            start_clip = kClipPunch0 + g_punch_cur;
            if (ticks) *ticks = 1 << 20;
        }
        if (g_sq_blend) {   // the swing is blending in: the fists and the sweeps already hurt what they touch (the whole swing is a collision, not only the native frames)
            punch_hands(mod, f, g_punch_cur, 8.0f + 0.5f * static_cast<float>(a - g_sq_gate));
            punch_sweeps(mod, f);
        }
        if (!g_sq_blend) {
            const float af = 8.0f + 0.5f * static_cast<float>(a - g_sq_gate);   // the game's anim frame in this clip (8 at its gate, 0.5 a tick)
            punch_hands(mod, f, g_punch_cur, af);
            punch_sweeps(mod, f);   // the gate: three sweeps every tick (99 ticks of the census: 28 + 28 + 43)
            const float lim = g_punch_cur == 2 ? 25.5f : 21.0f;                  // case 96: the chain needs anim frame > 21 (25.5 for clip 11)
            if (af > lim && g_sq_clock - g_sq_last <= kSqWindow) {              // a chain press in the last 17 ticks: the next clip, after its blend
                g_punch_cur = (g_punch_cur + 1) % 3;
                g_sq_gate = a + kSqBlend; g_sq_blend = true;
            } else if (af > 28.5f) {                                             // no chain: the state ends (anim frame past 28.5)
                g_act = Act::None;
                start_clip = kRocketIdleClip;
                if (ticks) *ticks = 1;
            }
        }
    }
    g_tint[3] = 0.0f;
    if (g_act == Act::Blast) {
        const int charge = ticks60(kBlastCharge60);
        const float t60 = static_cast<float>(g_act_age) * 60.0f / D.ticks_per_second;   // 60ths of a second since Triangle
        // Quartu pins the charge three units along the hero's heading and five above his
        // feet (hero_movement.c:2363–2367 and the measured positions in finding 39).
        const float c[3] = {f.pos[0] + fwd[0] * kBlastFwd, f.pos[1] + fwd[1] * kBlastFwd, f.pos[2] + kBlastUp};
        // The game's blast (blast_native.cpp, findings/87): the moby is made and pinned by the game's own routine on the spawn tick (census 1837 = age 7),
        // and its charge, release and flight are the game's routines, stepped every tick below. The tint is the game's words (tri_charge_tint).
        if (g_act_age == 7) blast_native_begin();
        std::memcpy(c_blast, c, sizeof c_blast);
        if (g_act_age < charge) {
            // measured against the game's own blast: the picture loses its green and blue as the charge goes on (to 9%, with time constant ~14/60 s:
            // k = 0.09 + 0.91 e^(-t/14)); the red stays. A veil of dark red of the same strength does the same here.
            // The game's overlay (sentrybot.c, the trace in findings/39): on at tick 9 with colour 0x00FFFF00 (the port reads it as R 0, G 255, B 255), blend register
            // 0x1F00000042 = destination - source * alpha / 128: its alpha rises 1 a tick to 0x25 (tick 45), then is 0xFF from tick 58 (f10 = 50). Green and blue are taken away,
            // red stays. The overlay here can only blend, not subtract: a red veil of the same schedule (alpha ~ 0.29 at 0x25 of 128 scaled, full from tick 58).
            const float as = t60 < 9.0f ? 0.0f : (t60 < 58.0f ? std::min(37.0f, 1.0f + (t60 - 9.0f)) : 255.0f);
            g_tint[0] = 0.45f; g_tint[1] = 0.0f; g_tint[2] = 0.0f; g_tint[3] = std::min(0.88f, as / 128.0f * 0.62f);
            if (g_act_age == ticks60(kBlastVoice60)) sounds_play(mod, 221);
            // the game's own tint, written on the game's ticks of the charge (f10 1..77: the update's overlay runs until its release at age 85)
            if (g_act_age <= charge - 2) tri_charge_tint(mod, g_act_age);
            if (g_act_age == charge - 1) combat_tri_clear(mod);   // the release (census 1915): the game switches its overlay off
        } else if (g_act_age == charge) {
            Glow g;   // the launched blast: hurts every tick in a growing sphere (the mod's damage, as before); its place is the game's moby
            if (dev_env("GC_DEBUG_COMBAT")) mod.info("blast launched at " + std::to_string(c[0]) + "," + std::to_string(c[1]) + "," + std::to_string(c[2]) + " age " + std::to_string(g_act_age));
            std::memcpy(g.c, c, sizeof g.c);
            g.life = ticks60(kBlastTicks60); g.r0 = kBlastR0 * S.blast_size; g.r1 = (kBlastR0 + kBlastTicks60 * kBlastGrow60) * S.blast_size;
            g.hurts = true; g.damage = S.blast_damage; g.mask = kMaskBlast; g.bolt = true;
            g_glows.push_back(std::move(g));
        }
    }
    if (g_act != Act::None && ++g_act_age >= g_act_len) {
        if (g_act == Act::Blast) g_cannon_cd = ticks60(S.blast_cooldown_ticks);   // the game's vehicle_triangle_cooldown is set when the hero leaves the attack state
        g_act = Act::None;
    }
    // the game's blast, one tick: after the attack's own state ends too (its flight runs to census 1976)
    blast_native_step(mod, g_act == Act::Blast ? c_blast : nullptr, f.yaw);


    // ---- rockets in flight
    for (std::size_t i = 0; i < g_rockets.size();) {
        Rocket& r = g_rockets[i];
        if (r.fresh) {   // the spawn tick: the missile is placed; its first update is the next tick (native: spawn 1846, first motion 1847)
            r.fresh = false;
            fx_missile_pose(mod, r.prop, r.p, r.dir);
            ++i;
            continue;
        }
        // the game's motion (sentrybot.c:1727-1806): the ramp, the aim at its target, the springs, the velocity
        circle_missile_motion(mod, r.m, r.p);
        const float vl = std::sqrt(r.m.vel[0] * r.m.vel[0] + r.m.vel[1] * r.m.vel[1] + r.m.vel[2] * r.m.vel[2]);
        if (vl > 1e-9f) for (int k = 0; k < 3; ++k) r.dir[k] = r.m.vel[k] / vl;
        // the game's flight block (sentrybot.c:1808-1828) runs before the move, on every tick the missile lives, the tick it hits included
        circle_fx_flight(mod, r.p, r.m.vel, r.dir);
        float from[3];                                 // v60 = m->pos before the move (sentrybot.c:1829)
        std::memcpy(from, r.p, sizeof from);
        for (int k = 0; k < 3; ++k) r.p[k] += r.m.vel[k];
        // the hit (sentrybot.c:1837-1886): the game's coll_line decides it, on the segment from `from` to r.p; the contact is the game's (findings/86)
        float hit[3], nrm[3], tan[3];
        std::uintptr_t contacted_moby = 0;
        CircleHit h = circle_missile_hit(mod, r.m, from, r.p, f.pos, hit, nrm, tan, &contacted_moby);
        // Tight proximity fuse on the locked living target: prevents thin 0-radius coll_line from
        // skimming past small enemies' collision cylinders (1.0u for close-assist, 0.85u for normal).
        if (h == CircleHit::None && r.m.target != 0) {
            const auto mem = mod.memory();
            const openrac::gaddr t = static_cast<openrac::gaddr>(r.m.target);
            if (static_cast<std::int8_t>(mem.read<std::uint8_t>(t + 0x20)) >= 0) {
                const float tp[3] = {
                    mem.read<float>(t + 0x10),
                    mem.read<float>(t + 0x14),
                    mem.read<float>(t + 0x18) + r.m.zoff
                };
                const float seg[3] = {r.p[0] - from[0], r.p[1] - from[1], r.p[2] - from[2]};
                const float seg2 = seg[0] * seg[0] + seg[1] * seg[1] + seg[2] * seg[2];
                float u = 1.0f;
                if (seg2 > 1e-9f) {
                    u = ((tp[0] - from[0]) * seg[0] + (tp[1] - from[1]) * seg[1] + (tp[2] - from[2]) * seg[2]) / seg2;
                    u = std::clamp(u, 0.0f, 1.0f);
                }
                const float cp[3] = {from[0] + seg[0] * u, from[1] + seg[1] * u, from[2] + seg[2] * u};
                const float dx = cp[0] - tp[0], dy = cp[1] - tp[1], dz = cp[2] - tp[2];
                const float fuse = r.m.close_assist ? 1.0f : 0.85f;
                if (dx * dx + dy * dy + dz * dz <= fuse * fuse) {
                    h = CircleHit::Moby;
                    contacted_moby = r.m.target;
                    std::memcpy(hit, cp, sizeof hit);
                    nrm[0] = -r.dir[0]; nrm[1] = -r.dir[1]; nrm[2] = -r.dir[2];
                    tan[0] = 0.0f; tan[1] = 0.0f; tan[2] = 1.0f;
                }
            }
        }
        if (h == CircleHit::Terrain || h == CircleHit::Moby) {
            std::memcpy(r.p, hit, sizeof r.p);   // the missile is at the hit point (sentrybot.c:1856/1866)
            const auto& victims = get_targets();
            int direct_slot = -1;
            if (h == CircleHit::Moby && contacted_moby != 0) {
                const int slot = mod.moby_slot_of(contacted_moby);
                const auto victim = std::find_if(victims.begin(), victims.end(), [&](const openrac_moby& m) { return m.slot == slot; });
                if (victim != victims.end()) {
                    // The collision line has already confirmed overlap with this moby's model. Damage that
                    // contacted creature directly; the radial center approximation below is only for splash.
                    hurt(mod, *victim, S.rocket_damage, kMaskRocket, f.hero_slot, r.p);
                    direct_slot = victim->slot;
                }
            }
            burst(mod, r.p, S.rocket_radius, S.rocket_damage, kMaskRocket, f.hero_slot, victims, nullptr, 0, 0, direct_slot);
            crates::detonate_explosive_in_sphere(mod, r.p, S.rocket_radius, true);
            circle_fx_contact(mod, r.p, r.m.vel, nrm, tan, h == CircleHit::Terrain);   // sentrybot.c:1915-2027
            sounds_play_at(mod, kBankMissileExplosion, r.p);   // the game's Moby_PlaySound(0, 0, m) (bank 210): the sound path is sounds.cpp's
            contact_shake(mod, r.p);                   // the camera words the contact writes (sentrybot.c:2016-2025)
        }
        if (h != CircleHit::None) {   // a contact or the removal (out of range or time): the rocket goes
            fx_model_give(mod, r.prop, false);
            g_rockets.erase(g_rockets.begin() + static_cast<std::ptrdiff_t>(i));
            continue;
        }
        fx_missile_pose(mod, r.prop, r.p, r.dir);
        ++i;
    }

    // ---- the touchdown sphere (findings/89): the game's hurt each tick from the tick after the touchdown, and its prop
    for (std::size_t i = 0; i < g_rings.size();) {
        Ring& r = g_rings[i];
        if (r.age >= kRingLife) { fx_model_give(mod, r.prop, true); g_rings.erase(g_rings.begin() + static_cast<std::ptrdiff_t>(i)); continue; }
        const float half = kRingR0 + kRingGrow * static_cast<float>(r.age);
        game_sphere_hit(mod, r.p, half, kMaskSweep, S.landing_damage);
        fx_ring_pose(mod, r.prop, r.p, 2.0f * half * 0.020178f, static_cast<float>(kRingLife - r.age) * 127.0f / 40.0f / 128.0f);
        ++r.age;
        ++i;
    }

    // ---- glows: explosions and the blast
    for (std::size_t i = 0; i < g_glows.size();) {
        Glow& g = g_glows[i];
        const float t = static_cast<float>(g.age) / static_cast<float>(g.life);
        const float radius = g.r0 + (g.r1 - g.r0) * t;
        if (g.bolt && blast_native_on()) blast_native_pos(mod, g.c);   // the blast in flight hurts where the game's moby is (blast_native.cpp)
        // the blast's hit is the game's own message from the flight (blast_native.cpp, sentrybot.c:2243-2245) once its routines resolved; the mod's burst
        // stays for the other glows and for the blast only when the game's routines are missing
        if (g.hurts && !(g.bolt && blast_native_damage())) burst(mod, g.c, radius, g.damage, g.mask, f.hero_slot, get_targets(), &g.hit, g.age, ticks60(kBlastRehit60));
        if (g.hurts) crates::detonate_explosive_in_sphere(mod, g.c, radius, false);
        if (g.age >= g.life) {
            g_glows.erase(g_glows.begin() + static_cast<std::ptrdiff_t>(i));
            continue;
        }
        ++g.age;
        ++i;
    }
    // TRITRACE begin (findings/39: developers, GC_DEBUG_TRITRACE): the mod's attack state after this tick
    if (dev_env("GC_DEBUG_TRITRACE")) {
        char b[360];
        std::snprintf(b, sizeof b, "TRI combat act=%d age=%d len=%d start_clip=%d cannon_cd=%d punch_cur=%d queued=%d tint=%.3f,%.3f,%.3f,%.3f glows=%d rockets=%d rings=%d infinite=%d cannon=%d rockets_left=%d",
                      static_cast<int>(g_act), g_act_age, g_act_len, start_clip, g_cannon_cd, g_punch_cur, g_sq_blend ? 1 : 0, g_tint[0], g_tint[1], g_tint[2], g_tint[3],
                      static_cast<int>(g_glows.size()), static_cast<int>(g_rockets.size()), static_cast<int>(g_rings.size()), S.infinite_ammo ? 1 : 0, ammo_count(mod, 0), ammo_count(mod, 1));
        mod.info(b);
    }
    // TRITRACE end
    return start_clip;
}

// LANDPROBE begin (findings/77): developers, GC_PROBE_LAND=1 (GC_PROBE_SPAWN=N: the tick of the placement, default 1000).
// Each game tick: the landing sphere (class 0x593) with its scale and position, and the hero. Once, at the placement tick, creatures of the
// class of the creature nearest to the hero, at requested distances along +x; GC_PROBE_Z optionally offsets their Z from the hero. The game's own hits come from the SDK's
// on_moby_hit (PHIT lines); the mod's own hits are the MHIT lines in hurt(). Hits are logged with the victim's distance to the sphere centre.
namespace probe_native {
openrac::Mod* g_mod = nullptr;
std::vector<openrac_moby> g_snap;                        // every moby at the start of this tick
std::vector<std::pair<int, float>> g_plan;               // (slot, planned distance) of the placed creatures
int g_sphere_t0 = -1;                                    // the first tick the game's sphere is seen (-1: none yet)
bool g_sphere_gone = false;
bool g_spawned = false;

const openrac_moby* find_snap(int slot) {
    for (const openrac_moby& m : g_snap) if (m.slot == slot) return &m;
    return nullptr;
}
float planned(int slot) {
    for (const auto& p : g_plan) if (p.first == slot) return p.second;
    return -1.0f;
}

int on_hit(void*, const openrac_hit* h) {
    const openrac_moby* v = find_snap(h->victim);
    const float* vp = v ? v->position : h->position;
    const float* sp = nullptr;
    float sphere[3] = {};
    for (const openrac_moby& m : g_snap) if (m.oclass == 0x593 && !(m.flags & OPENRAC_MOBY_DEAD)) { std::memcpy(sphere, m.position, sizeof sphere); sp = sphere; }
    const int rel = g_sphere_t0 >= 0 ? probe::t - g_sphere_t0 : -999;
    char b[400];
    std::snprintf(b, sizeof b, "PHIT t=%d rel=%d victim=%d class=%d planned=%.1f dmg=%.4f mask=%08x attacker=%d victim_pos=%.3f,%.3f,%.3f dist_sphere=%.3f",
                  probe::t, rel, h->victim, v ? v->oclass : -1, planned(h->victim), h->damage, h->mask, h->attacker, vp[0], vp[1], vp[2],
                  sp ? dist(vp, sphere) : -1.0f);
    if (g_mod) g_mod->info(b);
    return 0;   // leave the hit to the victim
}

void register_hits(openrac::Mod& mod) {
    g_mod = &mod;
    const int r = mod.api().on_moby_hit(mod.handle(), &on_hit, nullptr);
    mod.info("probe: on_moby_hit registered, result " + std::to_string(r));
}

void frame(openrac::Mod& mod) {
    if (!probe::on()) return;
    ++probe::t;
    // the level camera from the touchdown on (findings 70: the shake moves the eye along the up row): one line a tick, 40 ticks
    if (probe::land_t >= 0 && probe::t - probe::land_t <= 40) {
        openrac_camera cv{};
        cv.size = sizeof cv;
        const bool cam_ok = mod.camera_view(cv);
        parity_note("camera_view", cam_ok);
        if (cam_ok) {
            mod.info("CAM t=" + std::to_string(probe::t) + " rel=" + std::to_string(probe::t - probe::land_t) + " eye=" + std::to_string(cv.eye[0]) + "," +
                     std::to_string(cv.eye[1]) + "," + std::to_string(cv.eye[2]) + " up=" + std::to_string(cv.up[0]) + "," + std::to_string(cv.up[1]) + "," + std::to_string(cv.up[2]));
        }
    }
    g_snap = mod.moby_list();
    const openrac_moby* hero = nullptr;
    for (const openrac_moby& m : g_snap) if (m.slot == 0) hero = &m;
    // the landing sphere
    bool seen = false;
    for (const openrac_moby& m : g_snap) {
        if (m.oclass != 0x593 || (m.flags & OPENRAC_MOBY_DEAD)) continue;
        seen = true;
        if (g_sphere_t0 < 0) { g_sphere_t0 = probe::t; mod.info("PSPH first t=" + std::to_string(probe::t) + " slot " + std::to_string(m.slot)); }
        mod.info("PSPH t=" + std::to_string(probe::t) + " rel=" + std::to_string(probe::t - g_sphere_t0) + " scale=" + std::to_string(m.scale) +
                 " pos=" + std::to_string(m.position[0]) + "," + std::to_string(m.position[1]) + "," + std::to_string(m.position[2]));
    }
    if (!seen && g_sphere_t0 >= 0 && !g_sphere_gone) { g_sphere_gone = true; mod.info("PSPH gone t=" + std::to_string(probe::t) + " rel=" + std::to_string(probe::t - g_sphere_t0)); }
    if (hero) mod.info("PHERO t=" + std::to_string(probe::t) + " pos=" + std::to_string(hero->position[0]) + "," + std::to_string(hero->position[1]) + "," + std::to_string(hero->position[2]));
    // the placement, once
    const char* at = dev_env("GC_PROBE_SPAWN");
    const int spawn_at = at ? std::atoi(at) : 1000;
    if (!g_spawned && hero && probe::t >= spawn_at) {
        g_spawned = true;
        int cls = -1;
        float best = 1e9f;
        for (const openrac_moby& m : g_snap) {
            if (m.slot == 0 || !(m.flags & OPENRAC_MOBY_CREATURE) || (m.flags & (OPENRAC_MOBY_DEAD | OPENRAC_MOBY_HIDDEN)) || m.state >= 0x80 || m.oclass == 0) continue;
            const float d = dist(m.position, hero->position);
            if (d < best) { best = d; cls = m.oclass; }
        }
        mod.info("PSPAWN class " + std::to_string(cls) + " nearest creature at " + std::to_string(best));
        if (cls >= 0) {
            std::vector<float> dists;   // GC_PROBE_DIST=d1,d2,... (units along +x); default 5, 15, 30, 36
            if (const char* dl = dev_env("GC_PROBE_DIST")) {
                for (const char* q = dl; *q;) { char* e = nullptr; dists.push_back(std::strtof(q, &e)); if (e == q) break; q = (*e == ',') ? e + 1 : e; }
            } else {
                dists = {5.0f, 15.0f, 30.0f, 36.0f};
            }
            const char* zoff_text = dev_env("GC_PROBE_Z");
            const float zoff = zoff_text ? std::strtof(zoff_text, nullptr) : 0.0f;
            int i = 0;
            for (float d : dists) {   // one creature per 30 degrees around him, so they do not stand on each other
                const float a = static_cast<float>(i++) * 0.5235988f;
                openrac_moby pose{};
                pose.size = sizeof pose;
                pose.position[0] = hero->position[0] + d * std::cos(a);
                pose.position[1] = hero->position[1] + d * std::sin(a);
                pose.position[2] = hero->position[2] + zoff;
                pose.scale = 1.0f;
                const int slot = mod.api().moby_spawn(mod.handle(), cls, &pose);
                g_plan.push_back({slot, d});
                mod.info("PSPAWN slot " + std::to_string(slot) + " class " + std::to_string(cls) + " planned " + std::to_string(d) + " at " +
                         std::to_string(pose.position[0]) + "," + std::to_string(pose.position[1]) + "," + std::to_string(pose.position[2]));
            }
        }
    }
}

}  // namespace probe_native
// LANDPROBE end

}  // namespace gcmod
