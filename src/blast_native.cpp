// Giant Clank's charged cannon blast, run by the game's own routines (findings/87). MIT licensed. See blast_native.hpp.
//
// The sequence is sentrybot.c's giant_clank_charged_blast_update (2128-2260) and the hero's set-position call (hero_movement.c:2367), tick by tick.
// Census numbers (research/out/census/native-triangle-*, tick = census tick; n = frame index from the spawn tick, census 1837 = n 0):
//   n 0..76   the hero pins the blast (set_giant_clank_charged_blast_position, 77 calls, 1837..1913), the first pin spawns the moby
//   n 1..77   the charge update (1838..1914): PartType05Spawn once a tick; spawn_owner_target_particle floor(10 t^2) a tick (562 in all)
//   n 78      the release (1915): no effect call; the flight velocity is set
//   n 79..138 the flight (1916..1975): spawn_source_attached (1 a tick), spawn_shrinking (1), 8 + 12 spawn_mode_controlled (20 a tick)
//   n 139     DeleteMoby (1976)
// The game's routines are called by their PAL names (names.tsv). Vectors and moby pointers are guest addresses: they are written into a stack frame of
// the game (openrac::StackFrame) or are the moby's own fields (its position at +0x10), as the native code passes them.
#include "blast_native.hpp"

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <string>
#include <vector>

#include "assets/disc.hpp"
#include "gcmod.hpp"
#include "assets/particles.hpp"

namespace gcmod {
namespace {

using openrac::gaddr;

std::string hex32(std::uint32_t v) { char b[12]; std::snprintf(b, sizeof b, "%08X", v); return b; }

// ---- the game's routines, found by name (findings/87 section 2) -------------------------------------------------------------------------
struct Calls {
    void (*set_pos)(int, void*);                                                    // func_L00_002AAE20 set_giant_clank_charged_blast_position
    void* (*create_moby)(int);                                                      // func_0020D348 CreateMoby
    void (*delete_moby)(void*);                                                     // func_0020D678 DeleteMoby
    void (*release_light)(int);                                                     // func_L00_0023F1D0 release_point_light_slot
    int (*alloc_light)(void*, float, float, int);                                   // func_L00_0023EF78 allocate_packed_color_point_light_slot
    void (*part05)(void*, int, int, int, int, float, float);                        // func_L00_0026AA10 PartType05Spawn (pos, c0, c1, c2, tgt, a, b): effect_particle_updates.c:246, census order
    void* (*attached)(void*, int, int, int, float);                                 // func_L00_0026E940 spawn_source_attached_fading_effect_particle (census order: moby, colour, count, joint, size)
    void* (*shrinking)(void*, void*, int, int, int, int, int, int, float);          // func_L00_0026CA10 ..._with_gravity_and_secondary_spawns (pos, vel, a2, a3, cnt, s, c, col, f): effect_particle_updates.c:1029
    void* (*mode)(void*, void*, int, void*);                                        // func_L00_002757E8 spawn_mode_controlled_rotating_alpha_fade_particle
    float (*rand_float)(float, float);                                              // func_002140F8 random_float_between
    int (*rand_int)(int, int);                                                      // func_L00_00258BC8 random_int_between
    int (*rand_below)(int);                                                         // func_002140B0 random_integer_below
    void (*rand_sphere)(void*, float, float);                                       // func_002141A8 random_spherical_offset
    void (*scale_len)(void*, void*, float);                                         // func_L00_001FF4B0 vec_scale_to_length
    void (*add_vec)(void*, void*, void*);                                           // func_L00_001FF240 add_vectors(unused, in_out, addend)
    float (*fast_cos)(float);                                                       // func_001F9F90 FastCos
    float (*fast_sin)(float);                                                       // func_001F9FA8 FastSin
    int (*scale_ticks)(int);                                                        // func_001F9850 scale_ticks
    float (*global_factor)(float);                                                  // func_001F9878 multiply_global_factor
    void* (*create_part)(int);                                                      // func_00218928 create_part(type): the particle pool's record, guest address
    void (*fast_sub)(void*, void*, void*);                                          // func_001F9BF0 FastVecSub(out, a, b)
    void (*fast_add)(void*, void*, void*);                                          // func_001F9BD8 FastVecAdd(out, a, b)
    void (*fast_scale)(void*, void*, float);                                        // func_001F9C30 FastVecScale(out, a, s)
    int (*trunc)(float);                                                            // func_001FA898 truncate_float_to_s32
    int (*coll)(float, void*, int, void*, void*);                                   // func_L00_001F2BE8 coll_sphere_mobys_r(pos, r, mask, self, skip): the hit count, the hits in the list
    void (*send_radial)(void*, void*, void*, int, void*, int, int, int, float, float, float);  // func_L00_0025BA50 SendRadialMessageToMobys
};

// The game's own globals this code reads (executable data, the same in every level): frame_scale (D_0015EE60) and g_frame_time (D_0015EE6C), and the
// zero vector quartu_zero_vec (D_0015F660, the native's zero vector argument).
// The blast's tracked-moby pointer of the level (tracked_class_5f3_moby, D_L00_00161490, relocated per level).
// The shared hit list coll_sphere_mobys fills and SendRadialMessageToMobys reads (D_L00_00178000, names.tsv). The native L15 flight passes its own copy
// (quartu_coll_sphere_moby_hits, 0x178580); see findings/87 section 7 for the open difference.
// The packed point-light table (level_point_lights, D_L00_001803C0, relocated per level; quartu_lights is the same array: findings/45 section 2).
// The moby's fields (struct Moby, include/structs/moby.h; findings/87): position +0x10, state +0x20, pvars +0x78. The blast's pvars (Data29FF90): the
// velocity +0x00, f10 +0x10, f14 +0x14, light +0x2C (short), active +0x2E (short). A light entry (Light29FF90) is 0x20 bytes: f0 +0, f4 +4, pos +0x10, radius +0x1C.
// A particle the spawn-mode routine returns (Part29FF90): fA +0x0A (short), fC +0x0C (float); its sub-record at +0x20: f10 +0x30 (float), f16 +0x36 (short), f18 +0x38.
constexpr gaddr kMobyPos = 0x10, kMobyState = 0x20, kMobyGroup = 0x21, kMobySlot = 0x22, kMobyPclass = 0x24, kMobyFlags = 0x34, kMobyScale = 0x2C, kMobyUpdate = 0x74, kMobyPvars = 0x78;
constexpr gaddr kMobyOClass = 0xA6, kMobyUpdateDist = 0x30, kMobyVisible = 0x31, kMobyDrawDist = 0x32;
constexpr std::uint16_t kBlastClass = 0x5F3, kBoltPickupClass = 0x3EF;
constexpr int kResidentClassSlots = 224;
// The native record's class slot of the blast (GC_DEBUG_MOBYDUMP, native Quartu: slot 0xAD, group 0xFF, findings/97).
constexpr std::uint8_t kBlastClassSlot = 0xAD;
constexpr gaddr kDVel = 0x00, kDF10 = 0x10, kDF14 = 0x14, kDLight = 0x2C, kDActive = 0x2E;
constexpr gaddr kLightPos = 0x10, kLightRadius = 0x1C;
constexpr gaddr kPartFA = 0x0A, kPartFC = 0x0C, kPartSubF10 = 0x30, kPartSubF16 = 0x36, kPartSubF18 = 0x38;
// the hero global (mod.cpp kHero); its moby is at +0x2080 and is the native's (int)moby argument of set_giant_clank_charged_blast_position
// The level-15 data this file reads from the player's disc at start (blast_native_init, the Circle loader's pattern, circle_fx.cpp at native-circle 83eb95b):
// the owner particles' life (quartu_owner_target_particle_life, D_L15_0016027C) and the flight's texture byte, *quartu_charged_blast_texture_ptr
// (D_L15_001B29AC). The overlay image's file offset is the game address minus D.l15_image_base. The texture pointer is set by the level's own code at run time,
// so when its word on the disc is 0 the byte stays 1, the value of every flight spark in the native census (findings/87 section 6).
// quartu_owner_target_particle_life at the owner charge in the native level-15 REF run (findings/87 section 11): the value the game holds, not on the disc.
constexpr int kOwnerLifeNative = 90;
int g_owner_life = 0;
bool g_owner_life_ok = false;
std::uint8_t g_texture = 1;
// The two level-15 particle textures the blast's game routines draw (findings/94): the flight spark's (g_texture, the level's charged-blast byte) and
// the fades' (the level's 0x45 texture). Their raw data is read at start from the disc; the port registers them on the first blast tick it takes them
// (openrac_api.particle_texture_register, interface 1.33). Until then, and on a port without it, the bytes stay the level's own (findings/94 section 4).
std::vector<std::uint8_t> g_flight_indices, g_flight_clut, g_fade_indices, g_fade_clut;
int g_flight_arg = 1;          // the texture argument of the flight spark (its id once registered)
int g_fade_id = 0;             // the texture byte of each fade's record (its id once registered)
bool g_textures_ready = false;  // both registered
constexpr gaddr kPartTexture = 0x02;  // the particle record's texture byte (PartBase, the port's PARTICLE_RECORD_TEXTURE)

struct Blast {
    bool on = false;
    int n = 0;                 // frames since the spawn tick
    gaddr m = 0;               // the moby (guest address)
    gaddr d = 0;               // its pvars
    float c[3] = {};          // the place the hero gives this tick (the set-position argument)
};
Blast g;
Calls calls_store{};
bool calls_ready = false;
bool calls_failed = false;

bool resolve(openrac::Mod& mod) {
    if (calls_ready) return true;
    if (calls_failed) return false;
    const auto& api = mod.api();
    Calls& k = calls_store;
    auto f = [&](const char* name) { return api.function(gcmod::fname(name)); };
    k.set_pos = reinterpret_cast<decltype(k.set_pos)>(f("func_L00_002AAE20"));
    k.create_moby = reinterpret_cast<decltype(k.create_moby)>(f("func_0020D348"));
    k.delete_moby = reinterpret_cast<decltype(k.delete_moby)>(f("func_0020D678"));
    k.release_light = reinterpret_cast<decltype(k.release_light)>(f("func_L00_0023F1D0"));
    k.alloc_light = reinterpret_cast<decltype(k.alloc_light)>(f("func_L00_0023EF78"));
    k.part05 = reinterpret_cast<decltype(k.part05)>(f("func_L00_0026AA10"));
    k.attached = reinterpret_cast<decltype(k.attached)>(f("func_L00_0026E940"));
    k.shrinking = reinterpret_cast<decltype(k.shrinking)>(f("func_L00_0026CA10"));
    k.mode = reinterpret_cast<decltype(k.mode)>(f("func_L00_002757E8"));
    k.rand_float = reinterpret_cast<decltype(k.rand_float)>(f("func_002140F8"));
    k.rand_int = reinterpret_cast<decltype(k.rand_int)>(f("func_L00_00258BC8"));
    k.rand_below = reinterpret_cast<decltype(k.rand_below)>(f("func_002140B0"));
    k.rand_sphere = reinterpret_cast<decltype(k.rand_sphere)>(f("func_002141A8"));
    k.scale_len = reinterpret_cast<decltype(k.scale_len)>(f("func_L00_001FF4B0"));
    k.add_vec = reinterpret_cast<decltype(k.add_vec)>(f("func_L00_001FF240"));
    k.fast_cos = reinterpret_cast<decltype(k.fast_cos)>(f("func_001F9F90"));
    k.fast_sin = reinterpret_cast<decltype(k.fast_sin)>(f("func_001F9FA8"));
    k.scale_ticks = reinterpret_cast<decltype(k.scale_ticks)>(f("func_001F9850"));
    k.global_factor = reinterpret_cast<decltype(k.global_factor)>(f("func_001F9878"));
    k.create_part = reinterpret_cast<decltype(k.create_part)>(f("func_00218928"));
    k.fast_sub = reinterpret_cast<decltype(k.fast_sub)>(f("func_001F9BF0"));
    k.fast_add = reinterpret_cast<decltype(k.fast_add)>(f("func_001F9BD8"));
    k.fast_scale = reinterpret_cast<decltype(k.fast_scale)>(f("func_001F9C30"));
    k.trunc = reinterpret_cast<decltype(k.trunc)>(f("func_001FA898"));
    k.coll = reinterpret_cast<decltype(k.coll)>(f("func_L00_001F2BE8"));
    k.send_radial = reinterpret_cast<decltype(k.send_radial)>(f("func_L00_0025BA50"));
    const void* const all[] = {reinterpret_cast<void*>(k.set_pos), reinterpret_cast<void*>(k.create_moby),
                               reinterpret_cast<void*>(k.delete_moby), reinterpret_cast<void*>(k.release_light),
                               reinterpret_cast<void*>(k.alloc_light), reinterpret_cast<void*>(k.part05), reinterpret_cast<void*>(k.attached),
                               reinterpret_cast<void*>(k.shrinking), reinterpret_cast<void*>(k.mode), reinterpret_cast<void*>(k.rand_float),
                               reinterpret_cast<void*>(k.rand_int), reinterpret_cast<void*>(k.rand_below), reinterpret_cast<void*>(k.rand_sphere),
                               reinterpret_cast<void*>(k.scale_len), reinterpret_cast<void*>(k.add_vec), reinterpret_cast<void*>(k.fast_cos),
                               reinterpret_cast<void*>(k.fast_sin), reinterpret_cast<void*>(k.scale_ticks), reinterpret_cast<void*>(k.global_factor),
                               reinterpret_cast<void*>(k.create_part), reinterpret_cast<void*>(k.fast_sub), reinterpret_cast<void*>(k.fast_add),
                               reinterpret_cast<void*>(k.fast_scale), reinterpret_cast<void*>(k.trunc), reinterpret_cast<void*>(k.coll),
                               reinterpret_cast<void*>(k.send_radial)};
    for (const void* p : all)
        if (!p) { calls_failed = true; mod.warn("blast: a game routine of the Triangle blast is not found: the blast stays the mod's own"); return false; }
    calls_ready = true;
    return true;
}

inline void* guest(gaddr a) { return reinterpret_cast<void*>(static_cast<std::uintptr_t>(a)); }
inline gaddr lights_at(openrac::Mod& mod, int slot) { return mod.relocate_level(0, D.lights) + 0x20u * static_cast<gaddr>(slot); }

// Forget the moby and the light (the tracked pointer goes to 0: the native's remove does the same when the hero leaves the state).
void forget(openrac::Mod& mod, const Calls& k, bool delete_it) {
    const auto mem = mod.memory();
    if (g.m != 0) {
        const short light = mem.read<std::int16_t>(g.d + kDLight);
        if (light != -1) { k.release_light(light); mem.write<std::int16_t>(g.d + kDLight, -1); }
        if (delete_it) k.delete_moby(guest(g.m));
    }
    mem.write<std::uint32_t>(mod.relocate_level(0, D.tracked), 0);
    g = Blast{};
}

// spawn_owner_target_particle(colour, w, owner) (owner_target_particles.c:38-68). The game's routine is level 15's, so the mod makes the same calls in the
// same order: create_part(0x1F), FastVecSub(d, w, owner->pos), FastVecScale(s, d, 0.25), FastVecAdd(d, owner->pos, s), then the fields: pos d, velocity w,
// colour, rgb, alpha truncate(4.0) + 0x70, type 0x44, flags 2, life scale_ticks(quartu life) and the owner.
void spawn_owner_target(openrac::Mod& mod, const Calls& k, int colour, gaddr w, gaddr owner) {
    if (!g_owner_life_ok) return;
    const auto mem = mod.memory();
    const gaddr p = static_cast<gaddr>(reinterpret_cast<std::uintptr_t>(k.create_part(0x1F)));
    if (p == 0) return;
    openrac::StackFrame room(mod, 48);   // the native's scratch: pos at +0 (a copy of w), s at +16, d at +32
    const gaddr pos = room.address(), s = room.address() + 16, d = room.address() + 32;
    for (int a = 0; a < 4; ++a) mem.write<float>(pos + 4u * static_cast<gaddr>(a), mem.read<float>(w + 4u * static_cast<gaddr>(a)));
    const gaddr q = owner + kMobyPos;   // owner->pos
    k.fast_sub(guest(d), guest(pos), guest(q));
    for (int a = 0; a < 4; ++a) mem.write<float>(s + 4u * static_cast<gaddr>(a), mem.read<float>(d + 4u * static_cast<gaddr>(a)));
    k.fast_scale(guest(s), guest(s), 0.25f);
    k.fast_add(guest(d), guest(q), guest(s));
    for (int a = 0; a < 4; ++a) mem.write<float>(p + 0x10 + 4u * static_cast<gaddr>(a), mem.read<float>(d + 4u * static_cast<gaddr>(a)));    // p->pos
    for (int a = 0; a < 4; ++a) mem.write<float>(p + 0x20 + 4u * static_cast<gaddr>(a), mem.read<float>(pos + 4u * static_cast<gaddr>(a)));  // p->velocity
    mem.write<std::int32_t>(p + 0x04, colour);                                                        // p->color
    mem.write<std::int32_t>(p + 0x0C, colour & 0xFFFFFF);                                             // p->rgb
    mem.write<std::uint8_t>(p + 0x09, static_cast<std::uint8_t>(k.trunc(4.0f) + 0x70));               // p->alpha
    mem.write<std::uint8_t>(p + 0x03, 0x44);                                                           // p->type
    mem.write<std::uint8_t>(p + 0x01, 2);                                                              // p->flags
    mem.write<std::int16_t>(p + 0x0A, static_cast<std::int16_t>(k.scale_ticks(g_owner_life)));        // p->life
    mem.write<std::uint32_t>(p + 0x30, owner);                                                         // p->owner
}

// The charge update (sentrybot.c:2132-2224): the f10 count, the owner particles (the loop below, with spawn_owner_target above), the light's place,
// radius and colour, and PartType05Spawn.
void charge_update(openrac::Mod& mod, const Calls& k) {
    const auto mem = mod.memory();
    const gaddr m = g.m, d = g.d;
    const int f10 = mem.read<std::int32_t>(d + kDF10) + 1;
    mem.write<std::int32_t>(d + kDF10, f10);
    const float mg = k.global_factor(30.0f);
    float t = static_cast<float>(f10) / mg;
    if (t > 1.0f) t = 1.0f;
    t = t * t;
    openrac::StackFrame room(mod, 48);   // v at +0, w at +16 (the native's v and w)
    const gaddr v = room.address(), w = room.address() + 16;
    const int owners = static_cast<int>(t * 10.0f);
    for (int i = 0; i < owners; ++i) {
        // *(u128*)v = 0; v[0..2] = random_float_between(-1, 1); w = v; g = random_int_between(0x4F, 0xAF); r = random_int_between(0x4F, 0xFF) (sentrybot.c:2160-2175)
        mem.write<float>(v, k.rand_float(-1.0f, 1.0f));
        mem.write<float>(v + 4, k.rand_float(-1.0f, 1.0f));
        mem.write<float>(v + 8, k.rand_float(-1.0f, 1.0f));
        mem.write<float>(v + 12, 0.0f);
        for (int a = 0; a < 4; ++a) mem.write<float>(w + 4u * static_cast<gaddr>(a), mem.read<float>(v + 4u * static_cast<gaddr>(a)));
        const int gg = k.rand_int(0x4F, 0xAF);
        const int rr = k.rand_int(0x4F, 0xFF);
        const int rc = rr > 0xFF ? 0xFF : rr, gc = gg > 0xFF ? 0xFF : gg;
        k.scale_len(guest(w), guest(w), k.rand_float(20.0f, 40.0f));
        k.add_vec(guest(v), guest(w), guest(m + kMobyPos));   // Adds the moby's position to w in place.
        const int colour = static_cast<int>((0x7Fu << 24) | (static_cast<unsigned>(rc) << 16) | (static_cast<unsigned>(gc) << 8) | 0x4Fu);
        spawn_owner_target(mod, k, colour, w, m);
    }
    // The light (sentrybot.c:2183-2210): the place, the radius min(f10, 50) * 7 / 50, PartType05Spawn at the place, then the colour's two draws.
    const short light = mem.read<std::int16_t>(d + kDLight);
    if (light != -1) {
        const gaddr e = lights_at(mod, light);
        for (int a = 0; a < 3; ++a) mem.write<float>(e + kLightPos + 4u * static_cast<gaddr>(a), mem.read<float>(m + kMobyPos + 4u * static_cast<gaddr>(a)));
        int nn = f10;
        if (nn > 0x32) nn = 0x32;
        if (nn < 0) nn = 0;
        const float radius = static_cast<float>(nn) * 7.0f / 50.0f;
        mem.write<float>(e + kLightRadius, radius);
        float s = static_cast<float>(f10) / mg;
        if (s > 1.0f) s = 1.0f;
        const int r1 = k.rand_int(0xF, 0x2F), g1 = k.rand_int(0x2F, 0x3F), b1 = k.rand_int(0x3F, 0x7F);
        k.part05(guest(e + kLightPos), r1, g1, b1, k.scale_ticks(0x14), s * 4.0f * 210000.0f, 0.0f);
        const float f0 = k.rand_float(mem.read<float>(e) * 0.8f, radius * 2.0f / 7.0f);
        mem.write<float>(e, f0);
        const float f4old = mem.read<float>(e + 4);
        const float lo = f0 < f4old * 0.8f ? f0 : f4old * 0.8f;
        mem.write<float>(e + 4, k.rand_float(lo, f0));
    } else if ((g.n & 3) == 0) {
        // (sentrybot.c:2208: allocate every 4th frame when there is no slot; the native frame counter is quartu_frame_count, here the blast's own count)
        mem.write<std::int16_t>(d + kDLight, static_cast<std::int16_t>(k.alloc_light(guest(m + kMobyPos), 0.0f, 0.0f, 0)));
    }
    mem.write<std::int16_t>(d + kDActive, 0);
}

// The moby's record as the native blast has it (findings/97 section 2: the native Quartu run, GC_DEBUG_MOBYDUMP, same ticks). The walker of the
// level's moby list (mobyutil.c:69-102) and build_resident_visibility_list read: state (>= 0 to be listed; the attached fades live while it is >= 0),
// group (negative: the class slot is used) and the class slot (a run-list index of 224; the level-1 spawn leaves 0xFF, which points past the table),
// and the update hook at +0x74 (the native hook is level 15's overlay code at 0x29FF90; in level 1 that address is not this code, so it is 0).
// The mod runs the blast itself (set_pos, the flight), so the hook is not needed.
void native_record(openrac::Mod& mod, gaddr m, int state) {
    const auto mem = mod.memory();
    mem.write<std::uint8_t>(m + kMobyState, static_cast<std::uint8_t>(state));
    mem.write<std::uint8_t>(m + kMobyGroup, 0xFF);
    mem.write<std::uint8_t>(m + kMobySlot, kBlastClassSlot);
    mem.write<std::uint32_t>(m + kMobyUpdate, 0);
    // The class header and the draw scale: the native record has no class header (pclass 0) and scale 0. The level-1 spawn leaves a class header
    // whose sound and animation paths read the level's own tables (the crash at frame 1810, findings/97 section 4).
    mem.write<std::uint32_t>(m + kMobyPclass, 0);
    mem.write<float>(m + kMobyScale, 0.0f);
    // Flag 0x20 (pvars carry a flagged first word): the level-1 spawn sets it (flags 0x203D, the native Quartu blast has 0x0005, findings/97), and the
    // blast keeps its velocity X in the pvars' first word. With state >= 0 the moby is listed, and the Blaster's auto-aim scan (blaster_update ->
    // select_blaster_auto_aim_target, visibomb_and_pyrocitor.c:1232) reads GetFlaggedPvarWord(candidate) = *(float*)(pvars+0) as a pointer to its aim
    // data and reads +0x10 of it: the Novalis crash at 0x3F1EF86C (the float 0.62 as an address). The native blast does not have the bit.
    if (!gcmod::dev_env("GC_DEBUG_KEEPFLAG20"))   // (developers: the knob keeps the spawn's flags, to see the crash path of playtest 3)
        mem.write<std::uint16_t>(m + kMobyFlags, static_cast<std::uint16_t>(mem.read<std::uint16_t>(m + kMobyFlags) & ~0x20u));
}

// The release (sentrybot.c:2246-2256): the f10 counter is cleared, the velocity is the heading at 40 units a second, the state goes to flight and f14 to 0.
void release(openrac::Mod& mod, const Calls& k, float yaw) {
    const auto mem = mod.memory();
    const float ft = mem.read<float>(D.frame_time);
    mem.write<std::int32_t>(g.d + kDF10, 0);
    const float vx = k.fast_cos(yaw) * (ft * 40.0f), vy = k.fast_sin(yaw) * (ft * 40.0f);
    mem.write<float>(g.d + kDVel, vx);
    mem.write<float>(g.d + kDVel + 4, vy);
    mem.write<float>(g.d + kDVel + 8, 0.0f);
    mem.write<std::int32_t>(g.d + kDF14, 0);
    mem.write<std::int16_t>(g.d + kDActive, 0);
    native_record(mod, g.m, 1);   // the release: state 1 (sentrybot.c:2256), the value the native flight has
}

// One flight tick (sentrybot.c:2265-2330; f14 before the frame is the native value k). Returns false when the blast is deleted (the native's end test).
bool flight(openrac::Mod& mod, const Calls& k, int kk) {
    const auto mem = mod.memory();
    const float ft = mem.read<float>(D.frame_time);
    const float fs = mem.read<float>(D.frame_scale);
    const float r = static_cast<float>(kk) * ft * 40.0f * 0.5f + 3.0f;   // IntToFloat(d->f14) before the increment
    const int f14 = kk + 1;
    mem.write<std::int32_t>(g.d + kDF14, f14);
    const short light = mem.read<std::int16_t>(g.d + kDLight);
    if (light != -1) {   // the radius fades: f1C *= (frame_scale * -0.6 + 1); released under 0.0001
        const gaddr e = lights_at(mod, light);
        const float f1c = mem.read<float>(e + kLightRadius) * (fs * -0.6f + 1.0f);
        mem.write<float>(e + kLightRadius, f1c);
        if (f1c < 0.0001f) {
            k.release_light(light);
            mem.write<std::int16_t>(g.d + kDLight, -1);
        }
    }
    if (k.scale_ticks(60) < f14) return false;
    openrac::StackFrame room(mod, 48);   // w at +0, v at +16, v2 at +32
    const gaddr w = room.address(), v = room.address() + 16, v2 = room.address() + 32;
    // Quartu integrates velocity into moby->pos before the bounds and hit tests.
    // The first argument is unused by add_vectors.
    k.add_vec(guest(v2), guest(g.m + kMobyPos), guest(g.d));
    const float px = mem.read<float>(g.m + kMobyPos), py = mem.read<float>(g.m + kMobyPos + 4), pz = mem.read<float>(g.m + kMobyPos + 8);
    if (px < 2.0f || px > 1021.0f || py < 2.0f || py > 1021.0f || pz < 2.0f || pz > 1021.0f) return false;
    // coll_sphere_mobys_r(moby->pos, r, 0x10, moby, 0) (sentrybot.c:2243): the game's sphere test fills the hit list and returns the count
    const int n = k.coll(r, guest(g.m + kMobyPos), 0x10, guest(g.m), nullptr);
    // Preserve Quartu's damage record. The ordinary Ratchet moby is still the mod's
    // hero and appears in this collision list, unlike the native Giant Clank hero.
    for (int a = 0; a < 4; ++a) mem.write<float>(v2 + 4u * static_cast<gaddr>(a), mem.read<float>(g.m + kMobyPos + 4u * static_cast<gaddr>(a)));
    const gaddr hero = mem.read<gaddr>(D.hero + 0x2080);
    k.send_radial(guest(g.m), guest(v2), guest(mod.relocate_level(0, D.hit_list)), n, guest(hero), 0x8B0000, 2, 1, 20.0f, 1.0f, 1.0f);
    const int cleft = k.scale_ticks(60) - f14;
    const int cnt = cleft < k.scale_ticks(5) ? cleft : k.scale_ticks(5);
    // spawn_source_attached_fading_effect_particle(moby, colour 0x4F|R|G|B, cnt, -1, r * 0.5 * 210000) (argument order from the native census, findings/87 section 2)
    {
        const int R = k.rand_int(0x3F, 0x7F), G = k.rand_int(0x2F, 0x3F), B = k.rand_int(0xF, 0x2F);
        const int colour = static_cast<int>((0x4Fu << 24) | (static_cast<unsigned>(R) << 16) | (static_cast<unsigned>(G) << 8) | static_cast<unsigned>(B));
        k.attached(guest(g.m), colour, cnt, -1, r * 0.5f * 210000.0f);
    }
    k.rand_sphere(guest(w), r * ft, r * 2.0f * ft);
    // spawn_shrinking_effect_particle_with_gravity_and_secondary_spawns(moby->pos, w, colour 0x7F|R|G|B, 0x4F7F4F2F, scale_ticks(45), 1, texture 1, blend -1, 210000)
    //   (order from the census and effect_particle_updates.c:1029; the decomp's sentrybot.c:2255 call text puts the size fifth, see findings/87 [O])
    {
        const int R = k.rand_int(0x3F, 0x7F), G = k.rand_int(0x2F, 0x3F), B = k.rand_int(0xF, 0x2F);
        const int colour = static_cast<int>((0x7Fu << 24) | (static_cast<unsigned>(R) << 16) | (static_cast<unsigned>(G) << 8) | static_cast<unsigned>(B));
        k.shrinking(guest(g.m + kMobyPos), guest(w), colour, static_cast<int>(0x4F7F4F2Fu), k.scale_ticks(45), 1, g_flight_arg, -1, 210000.0f);
    }
    // eight spawn_mode_controlled_rotating_alpha_fade_particle(v, w, 0x7F, moby), each with its size fC = U(6000, 32000) * r * 0.4
    for (int i = 0; i < 8; ++i) {
        k.rand_sphere(guest(w), r * ft, r * 2.0f * ft);
        k.rand_sphere(guest(v), 0.0f, r * 0.5f);
        k.add_vec(guest(v2), guest(v), guest(g.m + kMobyPos));
        const gaddr p = static_cast<gaddr>(reinterpret_cast<std::uintptr_t>(k.mode(guest(v), guest(w), 0x7F, guest(g.m))));
        if (p != 0) mem.write<float>(p + kPartFC, k.rand_float(6000.0f, 32000.0f) * r * 0.4f);
        if (p != 0 && g_textures_ready) mem.write<std::uint8_t>(p + kPartTexture, static_cast<std::uint8_t>(g_fade_id));
    }
    // twelve spawn_mode_controlled_rotating_alpha_fade_particle(moby->pos, quartu_zero_vec, 0x7F, moby); fC = U(80000, 120000) * r (the 3rd is 180000 with
    // a 1 in 8 draw), fA = scale_ticks(2), sub f10 = 1 / fA, f18 = 0x7F7F7F, f16 = 3
    for (int i = 0; i < 12; ++i) {
        const gaddr p = static_cast<gaddr>(reinterpret_cast<std::uintptr_t>(k.mode(guest(g.m + kMobyPos), guest(D.zero_vec), 0x7F, guest(g.m))));
        if (p == 0) continue;
        if (g_textures_ready) mem.write<std::uint8_t>(p + kPartTexture, static_cast<std::uint8_t>(g_fade_id));
        float fc;
        if (i == 2 && k.rand_below(8) == 0) fc = 180000.0f;
        else fc = k.rand_float(80000.0f, 120000.0f);
        fc = fc * r;
        mem.write<float>(p + kPartFC, fc);
        const std::int16_t fa = static_cast<std::int16_t>(k.scale_ticks(2));
        mem.write<std::int16_t>(p + kPartFA, fa);
        mem.write<float>(p + kPartSubF10, 1.0f / static_cast<float>(fa));
        mem.write<std::int16_t>(p + kPartSubF16, 3);
        mem.write<std::int32_t>(p + kPartSubF18, 0x7F7F7F);
    }
    return true;
}

}  // namespace

namespace {
// The level-15 overlay image from the player's disc (the Circle loader's pattern: disc.ReadLevel(15), then the overlay blob). False when it cannot be read.
bool read_level15(const std::string& data_dir, std::vector<std::uint8_t>& ov, std::string& why) {
    gcassets::Disc disc;
    const std::string path = (std::filesystem::path(data_dir) / "iso_data" / "rac1" / "disc.iso").string();
    if (!disc.Open(path, why)) return false;
    gcassets::Level lv;
    if (!disc.ReadLevel(15, lv, why)) return false;
    return disc.ReadBlob(lv, lv.overlay, ov, why);
}
}  // namespace

namespace {
// The two level-15 particle textures of the blast from the disc's part bank (findings/94): the flight spark's (texture `flight`) and the 0x45
// fades' (the type's first frame, 57 in the census). Raw indices and palettes, as the game stores them.
bool read_blast_textures(const std::string& data_dir, std::uint8_t flight, std::string& why) {
    gcassets::Disc disc;
    const std::string path = (std::filesystem::path(data_dir) / "iso_data" / "rac1" / "disc.iso").string();
    gcassets::ParticleAssets pa;
    if (!disc.Open(path, why) || !gcassets::LoadParticleAssets(disc, 15, pa, why)) return false;
    std::uint8_t fade = 0;
    if (!gcassets::ParticleTypeTexture(pa, gcassets::gc_particles::kBlastFade, fade, why)) return false;
    if (!gcassets::ParticleTextureRaw(pa, flight, g_flight_indices, g_flight_clut, why)) return false;
    if (!gcassets::ParticleTextureRaw(pa, fade, g_fade_indices, g_fade_clut, why)) return false;
    g_fade_id = 0;
    g_flight_arg = flight;
    return true;
}

// Registers the two textures with the port (interface 1.33) on a blast tick, once they are both given an id of 128 or more. An older port, or no
// data from the disc, leaves the level's own bytes (the flight spark's default and the fades' level byte) as they were.
void register_blast_textures([[maybe_unused]] openrac::Mod& mod) {
    if (g_textures_ready || g_flight_indices.size() != 1024 || g_fade_indices.size() != 1024 || !mod.has_particle_texture_register()) return;
    const int flight = mod.particle_texture_register(g_flight_indices, g_flight_clut);
    const int fade = mod.particle_texture_register(g_fade_indices, g_fade_clut);
    parity_note("particle_texture_register blast", flight >= 128 && fade >= 128);
    if (flight < 128 || fade < 128) return;   // not yet (the port answers when a level is played): asked again on the next blast tick
    g_flight_arg = flight;
    g_fade_id = fade;
    g_textures_ready = true;
    mod.info("blast: particle textures registered: flight spark " + std::to_string(flight) + ", fades " + std::to_string(fade));
}
}  // namespace

void blast_native_init(openrac::Mod& mod, const std::string& data_dir) {
    // The owner particles' life is the level-15 value of quartu_owner_target_particle_life at the charge: 90 in the native REF run (findings/87 section
    // 11, read by the dev probe from the level-load frame on). The disc's word is 0 and nothing in the decomp stores to it, so the game's writer is not
    // identified; the mod uses the value the game holds.
    g_owner_life = kOwnerLifeNative;
    g_owner_life_ok = true;
    std::vector<std::uint8_t> ov;
    std::string why;
    if (!read_level15(data_dir, ov, why)) {
        mod.info("blast: the level-15 data is not on the disc (" + why + "); the owner life is " + std::to_string(g_owner_life) + ", the texture stays 1");
        return;
    }
    const auto word = [&](gaddr a) -> std::uint32_t {
        const gaddr at = a - D.l15_image_base;
        if (at + 4 > ov.size()) return 0;
        return static_cast<std::uint32_t>(ov[at]) | (static_cast<std::uint32_t>(ov[at + 1]) << 8) | (static_cast<std::uint32_t>(ov[at + 2]) << 16) |
               (static_cast<std::uint32_t>(ov[at + 3]) << 24);
    };
    // the texture pointer's word on the disc: 0 when the level sets it at run time (then the byte stays 1)
    const std::uint32_t life_disc = word(D.l15_owner_life);
    const std::uint32_t tp = word(D.l15_texture_word);
    if (tp >= D.l15_image_base && tp - D.l15_image_base < ov.size()) g_texture = ov[tp - D.l15_image_base];
    std::string why_tex;
    if (read_blast_textures(data_dir, g_texture, why_tex)) {
        mod.info("blast: level-15 particle textures read: flight spark " + std::to_string(static_cast<int>(g_texture)) + ", fades by the 0x45 frame list");
    } else {
        mod.warn("blast: the level-15 particle textures could not be read (" + why_tex + "); the blast keeps the level's own bytes");
    }
    mod.info("blast: level-15 data from the disc: owner life word " + std::to_string(life_disc) + " (the mod uses " + std::to_string(g_owner_life) +
             "), texture pointer word " + std::to_string(tp) + ", texture byte " + std::to_string(static_cast<int>(g_texture)));
}

bool blast_native_damage() { return calls_ready; }

void blast_native_begin() {
    g = Blast{};
    g.on = true;
}

bool blast_native_on() { return g.on; }

void blast_native_pos(openrac::Mod& mod, float out[3]) {
    const auto mem = mod.memory();
    for (int a = 0; a < 3; ++a) out[a] = mem.read<float>(g.m + kMobyPos + 4u * static_cast<gaddr>(a));
}

void blast_native_clear(openrac::Mod& mod) {
    if (!g.on) return;
    if (resolve(mod)) forget(mod, calls_store, true);
    g = Blast{};
}

void blast_native_step(openrac::Mod& mod, const float* c, float yaw) {
    if (!g.on) return;
    if (!resolve(mod)) { g = Blast{}; return; }
    register_blast_textures(mod);
    const Calls& k = calls_store;
    if (c) for (int a = 0; a < 3; ++a) g.c[a] = c[a];
    const int n = g.n++;
    const auto mem = mod.memory();
    if (n >= 1 && n <= 77) charge_update(mod, k);                                  // native 1838..1914 (the moby's update runs before the hero's pin)
    else if (n == 78) release(mod, k, yaw);                                        // native 1915
    else if (n >= 79) {
        if (!flight(mod, k, n - 79)) {                                             // native 1916..1975; 1976 deletes
            mod.info("blast: the flight ends (" + std::to_string(n - 79) + " ticks after the release)");
            forget(mod, k, true);
            return;
        }
    }
    if (g.m != 0 && gcmod::dev_env("GC_DEBUG_AIMPVAR")) {   // developers (the Novalis crash): what the Blaster's auto-aim scan gets for this moby from the game's own GetFlaggedPvarWord
        static auto flagged = reinterpret_cast<std::uint32_t (*)(void*)>(mod.api().function(gcmod::fname("func_L00_0025D390")));
        const std::uint32_t r = flagged ? flagged(guest(g.m)) : 0xDEAD;
        if (n == 1 || n == 40 || n == 78 || n == 79 || n == 85 || n == 100 || n == 130)
            mod.info("AIMPVAR n=" + std::to_string(n) + " moby=0x" + hex32(g.m) + " state=" + std::to_string(mem.read<std::uint8_t>(g.m + kMobyState)) + " flags=0x" + hex32(mem.read<std::uint16_t>(g.m + kMobyFlags)) + " pvars=0x" + hex32(mem.read<std::uint32_t>(g.m + kMobyPvars)) + " pvars[0]=0x" + hex32(mem.read<std::uint32_t>(mem.read<std::uint32_t>(g.m + kMobyPvars))) + " GetFlaggedPvarWord=0x" + hex32(r));
    }
    if (n <= 76) {                                                                 // native 1837..1913: the hero's set-position (the first spawns the moby)
        openrac::StackFrame at(mod, 16);   // the place is a vector of the game's stack (the native passes the hero's own)
        for (int a = 0; a < 3; ++a) mem.write<float>(at.address() + 4u * static_cast<gaddr>(a), g.c[a]);
        mem.write<float>(at.address() + 12, 0.0f);
        const gaddr tracked = mod.relocate_level(0, D.tracked);
        bool init_light = false;
        if (n == 0 && mem.read<gaddr>(tracked) == 0) {
            const gaddr slot_by_class = mod.relocate(D.class_slot_by_id);
            const gaddr class_by_slot = mod.relocate(D.class_id_by_slot);
            const auto resident = [&](std::uint16_t cls) {
                const auto slot = mem.read<std::uint8_t>(slot_by_class + cls);
                return slot < kResidentClassSlots && mem.read<std::uint16_t>(class_by_slot + 2u * slot) == cls;
            };
            if (!resident(kBlastClass)) {
                // InitMobyInstance indexes class resources even when the class is absent.
                // Borrow the allocator path for the resident bolt pickup, then publish the
                // invisible Quartu-style object before set_pos can try to spawn its own.
                const gaddr m = resident(kBoltPickupClass)
                    ? static_cast<gaddr>(reinterpret_cast<std::uintptr_t>(k.create_moby(kBoltPickupClass))) : 0;
                if (m == 0) {
                    mod.warn("blast: cannot allocate a moby for the nonresident blast class");
                    g = Blast{};
                    return;
                }
                mem.write<std::uint16_t>(m + kMobyOClass, kBlastClass);
                mem.write<std::uint16_t>(m + kMobyFlags, 0x0005);
                mem.write<std::uint8_t>(m + kMobyUpdateDist, 0xFF);
                mem.write<std::uint16_t>(m + kMobyDrawDist, 0xFF);
                mem.write<std::uint8_t>(m + kMobyVisible, 1);
                native_record(mod, m, 0);
                mem.write<gaddr>(tracked, m);
                init_light = true;
            }
        }
        k.set_pos(static_cast<int>(mem.read<std::uint32_t>(D.hero + 0x2080)), guest(at.address()));
        if (g.m == 0) {
            const gaddr m = mem.read<gaddr>(tracked);
            if (m == 0) { mod.warn("blast: the game did not create the blast moby (class 0x5F3)"); g = Blast{}; return; }
            g.m = m;
            g.d = mem.read<std::uint32_t>(m + kMobyPvars);
            if (init_light) {
                mem.write<std::int16_t>(g.d + kDLight, static_cast<std::int16_t>(k.alloc_light(guest(at.address()), 0.0f, 0.0f, 0)));
            }
        }
        native_record(mod, g.m, 0);   // the charge: state 0 as the native spawn leaves it (findings/97)
    }
}

}  // namespace gcmod
