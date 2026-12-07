// The Circle missiles' motion, hit and effects, made by the game's own routines (sentrybot.c giant_clank_missile_update, 1700-2033, and
// spawn_giant_clank_missile, bolts_and_wrench.c:2302). MIT licensed.
// See circle_fx.hpp and findings/86-circle-native.md. The routines are the shared (level 0) ones, present on every level; the calls keep
// the game's argument types and order, and the game's random draws in the game's order.
#include "circle_fx.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>

#include "assets/disc.hpp"
#include "assets/particles.hpp"
#include "gcmod.hpp"

namespace gcmod {
namespace {
namespace fs = std::filesystem;
using openrac::gaddr;

// The game's routines of this disc (PAL names, findings/81 census). Each is typed as the game's own call site passes it.
constexpr const char* kPartType44 = "func_L00_00272158";   // PartType44Spawn(pos, vec, life, alpha, colour, n, size, size_rate, rot_scale, spin, pw) -> Part*
constexpr const char* kBurst = "func_L00_0026DA50";         // spawn_burst(pos, dir, colour, colour_end, life, k, size)
constexpr const char* kShrink = "func_L00_0026CA10";        // spawn_shrinking_effect_particle_with_gravity_and_secondary_spawns(pos, vel, c, ce, life, flag, texture, blend, size); the float is 9th (findings/86 O7)
constexpr const char* kAlt = "func_L00_0026B368";           // spawn_particle_alt_9768(pos, dir, colour, colour_end, life, size)
constexpr const char* kPuff = "func_L00_0026B890";          // PartType11Spawn_v(pos, vel, colour, colour_end, a, b, 0, 400000.0f, 0, size2) (findings/86 O7)
constexpr const char* kGlow = "func_L00_002ADBB0";          // spawn_glow_particle(owner, pos, vel, scale, life, r, g, b, a)
constexpr const char* kSpark = "func_L00_002B0738";         // SpawnFallingSpark(pos, vel, life, 0, 0)
constexpr const char* kBlast = "func_L00_002D4CE8";         // mine_camera_blast(template, pos, 0, 0)
constexpr const char* kRandF = "func_002140F8";             // random_float_between(a, b)
constexpr const char* kRandA = "func_00214158";             // random_angle_radians()
constexpr const char* kRandI = "func_L00_00258BC8";         // random_int_between(a, b)
constexpr const char* kRandB = "func_002140B0";             // random_integer_below(n)
constexpr const char* kLookAt = "func_002156E0";            // build_look_at_matrix(dst, vec, axis, angle)
constexpr const char* kSpherical = "func_00215C00";         // BuildSphericalOffset(out, r, y, z)
// The homing motion (sentrybot.c:1727-1833) and the spawn's target (bolts_and_wrench.c:2316)
constexpr const char* kSpringTurn = "func_L00_00259148";    // SpringTurn(vel, cur, target, k, d, max) -> float
constexpr const char* kSelectTarget = "func_L00_00264140";  // select_auto_aim_target_moby(owner, pos, aim, &a, &b, &c, cone) -> moby
constexpr const char* kMobyPoint = "func_L00_00250800";      // moby_point_position(moby, joint, out) (hero_movement.c:2389)
constexpr const char* kFlagged = "func_L00_0025D390";        // GetFlaggedPvarWord(moby) -> the moby's pvar block or 0 (bolts_and_wrench.c:2332)
constexpr const char* kCollLine = "func_L00_001EFFF0";      // coll_line(out, pos, flags, hero moby, coll) -> hit
constexpr const char* kAtan2 = "func_L00_001FF860";         // fast_atan2(y, x) -> angle
constexpr const char* kVecLenXY = "func_001F9CE8";          // vector_length_xy(v) -> float
constexpr const char* kSqrt = "func_001F9B50";              // square_root(x) -> float
constexpr const char* kLensq = "func_L00_001FF3E0";         // lensq_cc2e8(v) -> float
constexpr const char* kFastDecTimer = "func_001F9908";      // fast_dec_timer(int*) -> expired

using PartType44Fn = std::uintptr_t (*)(void*, void*, int, int, int, int, float, float, float, float, float);
using BurstFn = void (*)(void*, void*, int, int, int, int, float);
using ShrinkFn = void (*)(void*, void*, int, int, int, int, int, int, float);
using AltFn = void (*)(void*, void*, int, int, int, float);
using PuffFn = void (*)(void*, void*, int, int, int, int, int, float, int, float);
using GlowFn = void (*)(void*, void*, void*, float, int, int, int, int, int);
using SparkFn = void (*)(void*, void*, int, int, int);
using BlastFn = void (*)(void*, void*, int, void*);
using RandFFn = float (*)(float, float);
using RandAFn = float (*)(void);
using RandIFn = int (*)(int, int);
using RandBFn = int (*)(int);
using LookAtFn = void (*)(void*, void*, void*, float);
using SphericalFn = void (*)(void*, float, float, float);
using SpringFn = float (*)(void*, float, float, float, float, float);
using SelectFn = std::uintptr_t (*)(void*, void*, void*, void*, void*, void*, float);
using CollFn = int (*)(void*, void*, int, void*, void*);
using PointFn = void (*)(void*, int, void*);
using FlaggedFn = void* (*)(void*);
using Atan2Fn = float (*)(float, float);
using VecLenXYFn = float (*)(void*);
using SqrtFn = float (*)(float);
using LensqFn = float (*)(void*);
using FastDecFn = int (*)(void*);

// The level-15 overlay image on the player's disc (research/tools/rac1disc.py: the overlay is the level's first part). Its file offset is the
// game address minus D.l15_image_base (the image's load address plus its 0x40-byte header: 0x15F040 PAL, 0x15EF40 NTSC-U). Checked against the
// game's own memory: the 4096 bytes around the camera blast template (0x1E2910 PAL) are the same as the image's at file offset 0x838D0.
// The template is the 0x50 bytes before the palettes.
constexpr std::uint32_t kBlastTemplateSize = 0x50u;   // mine_camera_blast reads a[0..0x48]; the bytes up to the palette are the template
// Level-15 data the flight and contact read at run time (set by the level's own code, not on the disc; see findings/86 O5/O6)

// The Giant Clank missile's numbers from the game (sentrybot.c, bolts_and_wrench.c)
constexpr int kMissileLife = 150;             // scale_ticks(0x96): the life and the timer (d->timer)
constexpr float kMissileHeroRange = 260.0f;   // vec_distance_xy from the hero: removed beyond it
constexpr float kMissileAimCone = 0.34906584f;// the auto aim's native cone (20 degrees), bolts_and_wrench.c:2319
// the close auto-aim limit is S.aim_cone (the setting aim_cone, 60 degrees by default: the native limit)
constexpr float kMissileAimTime = 20.0f;      // BuildSphericalOffset(&t, g_frame_time * 20, rz, ry): the aim direction of the auto aim

// Room on the game's stack (openrac::StackFrame) for one call group: the vectors the routines take by address, the blast template and the
// motion's scratch (the spring velocities, the coll record, the target's place).
constexpr gaddr kPos = 0x000, kVel = 0x010, kV90 = 0x020, kDelta = 0x030, kDv = 0x040, kV100 = 0x050, kV70 = 0x060, kAxis = 0x070;
constexpr gaddr kTemplate = 0x1E0;                 // 0x50 bytes: the camera blast template copy
constexpr gaddr kMVel = 0x240, kMTp = 0x250, kMDelta = 0x260, kMDv = 0x270;
constexpr gaddr kMYawVel = 0x280, kMPitchVel = 0x284, kMTimer = 0x288;
constexpr gaddr kMColl = 0x290;                    // 0x24 bytes: the coll record (v[4], moby, flags, kind, one, id, radius, count)
constexpr gaddr kMOut = 0x2C0, kMAim = 0x2D0, kMPos = 0x2E0, kMHit = 0x2F0, kMNrm = 0x300, kMTan = 0x310, kMSc = 0x320;
constexpr gaddr kMFrom = 0x340, kMPt = 0x350, kMOwn = 0x360, kMSp = 0x370;   // the coll segment's start, a point out, the owner's place, the muzzle
constexpr std::uint32_t kRoom = 0x3A0;

// Three of the game's effect routines are the same machine code on both discs, but the NTSC-U decomp declares their parameters in another order
// (floats in other places; the port's host calls follow the declaration): spawn_shrinking_effect_particle_with_gravity_and_secondary_spawns
// (FUN_L00_0026bb70: update_three_phase_effect_particle.c:1154), PartType11Spawn (FUN_L00_0026a9f0: :641) and spawn_glow_particle (FUN_L00_002ac910:
// glow_particle.c). The mod makes one logical call; these put each value where the disc's own declaration has it.
using ShrinkFnN = void (*)(void*, void*, int, int, float, int, int, int, int);
using PuffFnN = void (*)(void*, void*, int, int, int, int, int, int, float, float);
using GlowFnN = void (*)(void*, void*, void*, int, int, int, int, int, float);
struct ShrinkCall {
    void* raw = nullptr;
    bool ntsc = false;
    explicit operator bool() const { return raw != nullptr; }
    void operator()(void* pos, void* vel, int c, int ce, int life, int flag, int texture, int blend, float size) const {
        parity_note("game shrink effect", raw != nullptr);
        if (ntsc) reinterpret_cast<ShrinkFnN>(raw)(pos, vel, c, ce, size, life, flag, texture, blend);
        else reinterpret_cast<ShrinkFn>(raw)(pos, vel, c, ce, life, flag, texture, blend, size);
    }
};
struct PuffCall {
    void* raw = nullptr;
    bool ntsc = false;
    explicit operator bool() const { return raw != nullptr; }
    // (pos, dir, colour, colour_end, life_a, life_b, mode, x, flags, size): the PAL order
    void operator()(void* pos, void* dir, int c, int ce, int a, int b, int mode, float x, int flags, float size) const {
        parity_note("game puff effect", raw != nullptr);
        if (ntsc) reinterpret_cast<PuffFnN>(raw)(pos, dir, c, ce, a, b, mode, flags, x, size);
        else reinterpret_cast<PuffFn>(raw)(pos, dir, c, ce, a, b, mode, x, flags, size);
    }
};
struct GlowCall {
    void* raw = nullptr;
    bool ntsc = false;
    explicit operator bool() const { return raw != nullptr; }
    void operator()(void* owner, void* pos, void* vel, float scale, int life, int r, int g, int b, int a) const {
        parity_note("game glow effect", raw != nullptr);
        if (ntsc) reinterpret_cast<GlowFnN>(raw)(owner, pos, vel, life, r, g, b, a, scale);
        else reinterpret_cast<GlowFn>(raw)(owner, pos, vel, scale, life, r, g, b, a);
    }
};

struct Routines {
    PartType44Fn part44 = nullptr;
    BurstFn burst = nullptr;
    ShrinkCall shrink;
    AltFn alt = nullptr;
    PuffCall puff;
    GlowCall glow;
    SparkFn spark = nullptr;
    BlastFn blast = nullptr;
    RandFFn randf = nullptr;
    RandAFn randa = nullptr;
    RandIFn randi = nullptr;
    RandBFn randb = nullptr;
    LookAtFn lookat = nullptr;
    SphericalFn spherical = nullptr;
    SpringFn spring = nullptr;
    SelectFn select = nullptr;
    CollFn coll = nullptr;
    PointFn point = nullptr;
    FlaggedFn flagged = nullptr;
    Atan2Fn atan2 = nullptr;
    VecLenXYFn veclenxy = nullptr;
    SqrtFn sqrt = nullptr;
    LensqFn lensq = nullptr;
    FastDecFn fastdec = nullptr;
};

struct State {
    Routines r;
    bool ready = false;          // every effect routine resolved
    bool missile = false;        // every motion and hit routine resolved
    bool palettes = false;       // both palettes read from the disc
    bool blast_template = false; // the camera blast template read from the disc
    float frame = 1.0f / 60.0f;  // g_frame_time (read from the game at load)
    float frame_sq = 1.0f / 3600.0f;    // g_frame_time_sq
    float frame_scale_sq = 1.0f;        // g_frame_scale_sq
    std::uint32_t primary[6] = {}, secondary[6] = {};
    std::uint8_t blast_bytes[kBlastTemplateSize] = {};
    std::vector<std::uint8_t> dev_ov;   // GC_DEBUG_L15CHECK only: the level-15 overlay image, to compare with the game's memory
    std::uint8_t smoke_texture = 1;   // the fallback when the level's pointer is not set (findings/86 O5)
    // The contact sparks' texture: the level-15 default of type 0x0F (the game's -1 argument, part_type15_textures). Its raw data is read at
    // start; the port registers it on the first contact (interface 1.33, findings/94). Until then the game's own default byte stays.
    bool spark_ok = false;
    std::vector<std::uint8_t> spark_indices, spark_clut;
    int spark_id = -1;
    float glow_gate = 0.0f;           // the fallback when the level's gate is not set (findings/86 O6)
};
State CS;

template <typename Fn>
Fn resolve(openrac::Mod& mod, const char* name) {
    return reinterpret_cast<Fn>(mod.api().function(gcmod::fname(name)));
}

// Copies a vector into game memory (a guest address the routines read).
void put(const openrac::Memory& mem, gaddr at, const float v[3]) {
    mem.write<float>(at, v[0]);
    mem.write<float>(at + 4, v[1]);
    mem.write<float>(at + 8, v[2]);
}
void get(const openrac::Memory& mem, gaddr at, float v[3]) {
    v[0] = mem.read<float>(at);
    v[1] = mem.read<float>(at + 4);
    v[2] = mem.read<float>(at + 8);
}
// a guest address as the pointer the routines take
void* ptr(gaddr a) { return reinterpret_cast<void*>(static_cast<std::uintptr_t>(a)); }
// A pointer a routine returns: a guest address, or (if the port hands back host pointers) the host address of one; either way the guest address.
gaddr guest_of(const openrac::Mod& mod, std::uintptr_t v) {
    const auto base = reinterpret_cast<std::uintptr_t>(mod.api().memory);
    return static_cast<gaddr>(v >= base && v - base < 0x10000000u ? v - base : v);
}

float length(const float v[3]) { return std::sqrt(v[0] * v[0] + v[1] * v[1] + v[2] * v[2]); }
// vec_scale_to_length: out = v scaled to `len` (the game's routine; zero stays zero)
void scale_to(const float v[3], float len, float out[3]) {
    const float l = length(v);
    for (int k = 0; k < 3; ++k) out[k] = l > 1e-12f ? v[k] / l * len : 0.0f;
}

// Reads the game's data the update reads from the player's disc (never shipped). Returns false when the disc cannot be read.
bool read_disc(const std::string& data_dir, std::string& why) {
    gcassets::Disc disc;
    const std::string path = (fs::path(data_dir) / "iso_data" / "rac1" / "disc.iso").string();
    if (!disc.Open(path, why)) return false;
    gcassets::Level lv;
    if (!disc.ReadLevel(15, lv, why)) return false;
    std::vector<std::uint8_t> ov;
    if (!disc.ReadBlob(lv, lv.overlay, ov, why)) return false;
    if (gcmod::dev_env("GC_DEBUG_L15CHECK")) CS.dev_ov = ov;
    const auto word = [&](std::uint32_t game_address) -> std::uint32_t {
        const std::uint32_t at = game_address - D.l15_image_base;
        if (at + 4 > ov.size()) return 0;
        return static_cast<std::uint32_t>(ov[at]) | (static_cast<std::uint32_t>(ov[at + 1]) << 8) | (static_cast<std::uint32_t>(ov[at + 2]) << 16) |
               (static_cast<std::uint32_t>(ov[at + 3]) << 24);
    };
    if (D.l15_primary - D.l15_image_base + 0x18 <= ov.size() && D.l15_secondary - D.l15_image_base + 0x18 <= ov.size()) {
        for (int k = 0; k < 6; ++k) {
            CS.primary[k] = word(D.l15_primary + 4u * static_cast<std::uint32_t>(k));
            CS.secondary[k] = word(D.l15_secondary + 4u * static_cast<std::uint32_t>(k));
        }
        CS.palettes = true;
    }
    const std::uint32_t at = D.l15_template - D.l15_image_base;
    if (at + kBlastTemplateSize <= ov.size()) {
        std::memcpy(CS.blast_bytes, ov.data() + at, kBlastTemplateSize);
        CS.blast_template = true;
    }
    // The level-15 default particle texture of type 0x0F, from the part bank (its raw indices and palette).
    gcassets::ParticleAssets pa;
    std::uint8_t spark = 0;
    std::string why_spark;
    CS.spark_ok = gcassets::LoadParticleAssets(disc, 15, pa, why_spark)
                  && gcassets::ParticleTypeTexture(pa, 0x0F, spark, why_spark)
                  && gcassets::ParticleTextureRaw(pa, spark, CS.spark_indices, CS.spark_clut, why_spark);
    return CS.palettes || CS.blast_template;
}

// The hero's moby, read from the game each time (0 outside a level).
std::uintptr_t hero_moby(openrac::Mod& mod) {
    return static_cast<std::uintptr_t>(mod.memory().read<std::uint32_t>(mod.relocate(D.hero_moby)));
}

// The unit direction perpendicular to the heading, in the plane of the heading and world up (world y where the heading is near vertical).
void heading_up(const float dir[3], float up[3]) {
    const float w[3] = {0.0f, 0.0f, 1.0f};
    const float wy[3] = {0.0f, 1.0f, 0.0f};
    const float* ref = std::fabs(dir[2]) > 0.99f ? wy : w;
    const float d = ref[0] * dir[0] + ref[1] * dir[1] + ref[2] * dir[2];
    for (int k = 0; k < 3; ++k) up[k] = ref[k] - d * dir[k];
    const float l = length(up);
    for (int k = 0; k < 3; ++k) up[k] = l > 1e-9f ? up[k] / l : 0.0f;
}

}  // namespace

float circle_fx_shake_amplitude(float dist) {
    // sentrybot.c:2016-2020: the camera's shake at the contact, 0.4 - 0.0175 * distance within 20 units, else 0.05
    return dist < 20.0f ? 0.4f - dist * 0.0175f : 0.050000012f;
}

void circle_fx_init(openrac::Mod& mod, const std::string& data_dir) {
    const bool ntsc = mod.version() == "ntsc";   // the three routines with another parameter order there (ShrinkCall, PuffCall, GlowCall)
    CS.r.part44 = resolve<PartType44Fn>(mod, kPartType44);
    CS.r.burst = resolve<BurstFn>(mod, kBurst);
    CS.r.shrink = {reinterpret_cast<void*>(resolve<ShrinkFn>(mod, kShrink)), ntsc};
    CS.r.alt = resolve<AltFn>(mod, kAlt);
    CS.r.puff = {reinterpret_cast<void*>(resolve<PuffFn>(mod, kPuff)), ntsc};
    CS.r.glow = {reinterpret_cast<void*>(resolve<GlowFn>(mod, kGlow)), ntsc};
    CS.r.spark = resolve<SparkFn>(mod, kSpark);
    CS.r.blast = resolve<BlastFn>(mod, kBlast);
    CS.r.randf = resolve<RandFFn>(mod, kRandF);
    CS.r.randa = resolve<RandAFn>(mod, kRandA);
    CS.r.randi = resolve<RandIFn>(mod, kRandI);
    CS.r.randb = resolve<RandBFn>(mod, kRandB);
    CS.r.lookat = resolve<LookAtFn>(mod, kLookAt);
    CS.r.spherical = resolve<SphericalFn>(mod, kSpherical);
    CS.r.spring = resolve<SpringFn>(mod, kSpringTurn);
    CS.r.select = resolve<SelectFn>(mod, kSelectTarget);
    CS.r.coll = resolve<CollFn>(mod, kCollLine);
    CS.r.point = resolve<PointFn>(mod, kMobyPoint);
    CS.r.flagged = resolve<FlaggedFn>(mod, kFlagged);
    CS.r.atan2 = resolve<Atan2Fn>(mod, kAtan2);
    CS.r.veclenxy = resolve<VecLenXYFn>(mod, kVecLenXY);
    CS.r.sqrt = resolve<SqrtFn>(mod, kSqrt);
    CS.r.lensq = resolve<LensqFn>(mod, kLensq);
    CS.r.fastdec = resolve<FastDecFn>(mod, kFastDecTimer);
    const Routines& r = CS.r;
    CS.ready = r.part44 && r.burst && r.shrink && r.alt && r.puff && r.glow && r.spark && r.blast && r.randf && r.randa && r.randi && r.randb &&
              r.lookat && r.spherical;
    CS.missile = CS.ready && r.spring && r.select && r.coll && r.atan2 && r.veclenxy && r.sqrt && r.lensq && r.fastdec;
    // the game's frame time and its squares (sentrybot.c's g_frame_time, g_frame_time_sq, g_frame_scale_sq), read from the game at load
    const float f = mod.memory().read<float>(mod.relocate(D.frame_time));
    if (f > 0.0f && f < 1.0f) CS.frame = f;
    const float fsq = mod.memory().read<float>(mod.relocate(D.frame_time_sq));
    if (fsq > 0.0f && fsq < 1.0f) CS.frame_sq = fsq;
    const float fss = mod.memory().read<float>(mod.relocate(D.frame_scale_sq));
    if (fss > 0.0f && fss < 10.0f) CS.frame_scale_sq = fss;
    std::string why;
    if (!read_disc(data_dir, why)) mod.info("circle: the level-15 data is not on the disc (" + why + "); the palette and blast effects stay off");
    mod.info(std::string("circle: game routines ") + (CS.ready ? "resolved" : "MISSING") + ", motion " + (CS.missile ? "resolved" : "MISSING") +
             ", palettes " + (CS.palettes ? "read" : "missing") + ", blast template " + (CS.blast_template ? "read" : "missing") + ", frame " +
             std::to_string(CS.frame));
}

namespace {

float wrap_angle(float a) {
    constexpr float kPi = 3.14159265f, kTwoPi = 6.2831853f;
    while (a > kPi) a -= kTwoPi;
    while (a < -kPi) a += kTwoPi;
    return a;
}

// Maximum auto-aim lock distance (units). Native select_auto_aim_target_moby has no cap (10000u,
// designed for Quartu's skybox ships); capping at 45u keeps auto-lock practical on normal planets
// without clearing enemies across the entire map. Rockets still fly straight past 45u unguided.
constexpr float kMaxLockRange = 45.0f;

// Floor-level & close-foot assist ONLY for targets that native select_auto_aim_target_moby rejects
// because Giant Clank's arm pods sit high (z ≈ +5.5):
//   - Ankle zone (xy <= 4.0u): front hemisphere (dot >= 0, +/-90 deg, never behind).
//   - Front floor blind spot (4.0u < xy <= 16.0u, below pod): strictly inside horizontal `cone`
//     (e.g. +/-20 deg), catching floor enemies dead ahead whose downward pitch exceeds 20 deg.
gaddr pick_floor_assist_target(openrac::Mod& mod, gaddr owner, const float origin[3], const float feet[3],
                               float yaw, float cone, float& out_a, float& out_b, float& out_c,
                               float& out_xy) {
    if (!owner || !CS.r.coll || !CS.r.atan2) return 0;
    const openrac::Memory mem = mod.memory();
    openrac::StackFrame room(mod, kRoom);
    const gaddr A = room.address();
    const float fx = std::cos(yaw), fy = std::sin(yaw);

    constexpr float kAnkleXY = 4.0f;
    constexpr float kFloorMaxXY = 16.0f;
    constexpr float kMaxDZ = 6.0f;
    const float cone_dot = std::cos(cone);

    gaddr best = 0;
    float best_xy2 = kFloorMaxXY * kFloorMaxXY;
    float ba = yaw, bb = 0.0f, bc = 0.5f, bxy = 0.0f;

    put(mem, A + kMPos, origin);
    mem.write<float>(A + kMPos + 12, 0.0f);

    for (const openrac_moby& moby : mod.moby_list()) {
        if (moby.slot <= 0 || moby.state >= 0x80 || !(moby.flags & OPENRAC_MOBY_CREATURE) ||
            (moby.flags & (OPENRAC_MOBY_DEAD | OPENRAC_MOBY_HIDDEN))) continue;

        const gaddr candidate = owner + static_cast<gaddr>(moby.slot) * 0x100u;
        if (!(mem.read<std::uint16_t>(candidate + 0x34) & 0x1000u)) continue;

        const gaddr bound = CS.r.flagged ? static_cast<gaddr>(
            reinterpret_cast<std::uintptr_t>(CS.r.flagged(ptr(candidate)))) : 0;
        float height = bound ? mem.read<float>(bound + 0x10) : 0.75f;
        if (!(height >= 0.25f && height <= 6.0f)) height = 0.75f;
        const float point[3] = {moby.position[0], moby.position[1], moby.position[2] + height};

        const float dx = point[0] - feet[0], dy = point[1] - feet[1], dz = point[2] - feet[2];
        if (std::fabs(dz) > kMaxDZ) continue;
        const float xy2 = dx * dx + dy * dy;
        if (xy2 >= best_xy2) continue;

        const float xy = std::sqrt(xy2);
        const float dot = xy > 1e-4f ? (dx * fx + dy * fy) / xy : 1.0f;
        if (xy <= kAnkleXY) {
            if (dot < 0.0f) continue;  // strictly front hemisphere (+/-90 deg), never behind
        } else {
            // Beyond ankle reach: only catch enemies in the horizontal cone that are below the pods
            // (the exact vertical blind spot where native's 3D cone shoots over floor enemies).
            if (dot < cone_dot) continue;
            if (point[2] >= origin[2] - 1.0f) continue;
        }

        // Line-of-sight check (terrain only, flags=6); for ankle-range targets allow chest-height LOS fallback.
        put(mem, A + kMTp, point);
        mem.write<float>(A + kMTp + 12, 0.0f);
        if (CS.r.coll(ptr(A + kMPos), ptr(A + kMTp), 6, ptr(owner), nullptr)) {
            if (xy > 4.5f) continue;
            const float chest[3] = {feet[0], feet[1], feet[2] + 2.5f};
            put(mem, A + kMOwn, chest);
            mem.write<float>(A + kMOwn + 12, 0.0f);
            if (CS.r.coll(ptr(A + kMOwn), ptr(A + kMTp), 6, ptr(owner), nullptr)) continue;
        }

        const float aim_x = point[0] - origin[0], aim_y = point[1] - origin[1], aim_z = point[2] - origin[2];
        best = candidate;
        best_xy2 = xy2;
        ba = CS.r.atan2(aim_x, aim_y);
        bb = -CS.r.atan2(std::hypot(aim_x, aim_y), aim_z);
        bc = height;
        bxy = xy;
    }
    if (best) { out_a = ba; out_b = bb; out_c = bc; out_xy = bxy; return best; }
    return 0;
}

}  // namespace

void circle_missile_spawn(openrac::Mod& mod, CircleMissile& m, float pos[3], const float feet[3], float yaw) {
    m = CircleMissile{};
    const auto owner = static_cast<gaddr>(hero_moby(mod));
    circle_spawn_check(mod, owner, pos);
    m.owner = owner;
    m.yaw = yaw;
    m.pitch = 0.0f;                              // ry = 0 (spawn_giant_clank_missile's pitch argument)
    m.speed = 0.0f;                              // d->unk_20: the ramp starts from 0
    m.speed1 = CS.frame * 100.0f;                // the speed the ramp reaches (d->speed at 0x34 in the spawn): g_frame_time * 100
    m.timer = kMissileLife;
    m.zoff = 0.5f;                               // c (aim height) of the spawn's call, sentrybot-side 0.5f
    if (!CS.missile) return;
    const openrac::Memory mem = mod.memory();
    openrac::StackFrame room(mod, kRoom);
    const gaddr A = room.address();
    // bolts_and_wrench.c:2316-2319: no target given, so the game's auto aim picks one along the heading (BuildSphericalOffset of g_frame_time * 20)
    float aim[3];
    CS.r.spherical(ptr(A + kMDv), CS.frame * kMissileAimTime, yaw, 0.0f);
    get(mem, A + kMDv, aim);
    put(mem, A + kMAim, aim);
    put(mem, A + kMPos, pos);
    mem.write<float>(A + kMPos + 12, 0.0f); // the game's Vec4: the fourth word is zero (the w of spawn's position)
    mem.write<float>(A + kMAim + 12, 0.0f); // and of the aim vector
    mem.write<float>(A + kMSc, yaw);        // a: the heading (the spawn's first float)
    mem.write<float>(A + kMSc + 4, 0.0f);   // b
    mem.write<float>(A + kMSc + 8, 0.5f);   // c: the aim height
    const char* aim_cone = dev_env("GC_DEBUG_AIMCONE");
    const float cone = aim_cone ? static_cast<float>(std::atof(aim_cone)) : S.aim_cone;
    float a = yaw, b = 0.0f, c = 0.5f, assist_xy = 0.0f;
    gaddr close_target = 0;
    if (owner && mod.moby_slot_of(owner) == 0) {
        close_target = pick_floor_assist_target(mod, owner, pos, feet, yaw, cone, a, b, c, assist_xy);
    }

    std::uintptr_t tgt = close_target;
    if (tgt) {
        if (assist_xy <= 6.5f) {
            // Very close under the high arm pods: aim down directly so the rocket doesn't overshoot.
            m.close_assist = true;
            m.yaw = a;
            m.pitch = b;
        } else {
            // Front floor blind spot (6.5..16u): launch straight horizontally (native yaw), angled
            // downward at the floor target (pitch = b) so the slow native spring doesn't sail over its head.
            m.pitch = b;
        }
    } else {
        // Normal/mid targets: native select_auto_aim_target_moby capped at kMaxLockRange (45u)
        // with native launch pose (m.yaw = yaw, m.pitch = 0).
        tgt = CS.r.select(ptr(owner), ptr(A + kMPos), ptr(A + kMAim),
                          ptr(A + kMSc), ptr(A + kMSc + 4), ptr(A + kMSc + 8), cone);
        if (tgt) {
            const float tx = mem.read<float>(static_cast<gaddr>(tgt) + 0x10) - feet[0];
            const float ty = mem.read<float>(static_cast<gaddr>(tgt) + 0x14) - feet[1];
            const float tz = mem.read<float>(static_cast<gaddr>(tgt) + 0x18) - feet[2];
            if (tx * tx + ty * ty + tz * tz > kMaxLockRange * kMaxLockRange) {
                tgt = 0;
            }
        }
        if (tgt) {
            a = mem.read<float>(A + kMSc);
            b = mem.read<float>(A + kMSc + 4);
            c = mem.read<float>(A + kMSc + 8);
            const float tx = mem.read<float>(static_cast<gaddr>(tgt) + 0x10) - pos[0];
            const float ty = mem.read<float>(static_cast<gaddr>(tgt) + 0x14) - pos[1];
            if (tx * tx + ty * ty < 7.0f * 7.0f && std::fabs(b) > 0.50f) {
                m.close_assist = true;
                m.pitch = b * 0.5f;
            }
        }
    }
    if (gcmod::dev_env("GC_DEBUG_CIRCLETRACE")) {
        char buf[320];
        std::snprintf(buf, sizeof buf, "CT select: owner %08x pos %.2f %.2f %.2f aim %.4f %.4f %.4f yaw %.4f -> %08x close %d",
                      static_cast<unsigned>(owner), pos[0], pos[1], pos[2], aim[0], aim[1], aim[2], yaw, static_cast<unsigned>(tgt), close_target != 0);
        mod.info(buf);
    }
    m.target = tgt;
    if (tgt != 0 && CS.r.flagged) {
        // bolts_and_wrench.c:2327-2334: the target's pvar block gets flag 0x80; its byte 0xB stops the retarget, its byte 0xC is the speed
        const gaddr e = static_cast<gaddr>(reinterpret_cast<std::uintptr_t>(CS.r.flagged(ptr(static_cast<gaddr>(tgt)))));
        if (e != 0) {
            mem.write<std::uint16_t>(e + 0x1E, static_cast<std::uint16_t>(mem.read<std::uint16_t>(e + 0x1E) | 0x80));
            if (mem.read<std::uint8_t>(e + 0xB) != 0) m.can_retarget = false;
            const std::uint8_t sp = mem.read<std::uint8_t>(e + 0xC);
            if (sp != 0) m.speed1 = static_cast<float>(sp) * CS.frame;
        }
    }
    m.yaw0 = a;                              // d->unk_2C (yaw0)
    m.pitch0 = b;                            // d->unk_30 (pitch0)
    m.zoff = c;                              // d->aim_height (zoff)
    if (tgt) {
        // the target's place at the spawn (d->aim_pos = tgt + 0x10, z raised by c): the intercept's previous place
        for (int k = 0; k < 3; ++k) m.prev_aim[k] = mem.read<float>(static_cast<gaddr>(tgt) + 0x10 + 4 * k);
        m.prev_aim[2] += c;
    }
}

float circle_hero_yaw(openrac::Mod& mod) {
    return mod.memory().read<float>(D.hero + 0x98);   // g_hero.motion.rot.f[2], the yaw the game's own spawn call passes (hero_movement.c:2392)
}

void circle_spawn_check(openrac::Mod& mod, std::uintptr_t owner, float pos[3]) {
    if (!CS.r.coll || owner == 0) return;
    const openrac::Memory mem = mod.memory();
    openrac::StackFrame room(mod, kRoom);
    const gaddr A = room.address();
    // bolts_and_wrench.c:2350-2355: coll_line(&t, pos, 0, hero, 0) from the owner's place (at the muzzle's height) to the muzzle; a hit moves
    // the missile to collision_hit_point
    const gaddr own = static_cast<gaddr>(owner);
    const float t[3] = {mem.read<float>(own + 0x10), mem.read<float>(own + 0x14), pos[2]};
    put(mem, A + kMOwn, t);
    mem.write<float>(A + kMOwn + 12, 0.0f);
    put(mem, A + kMSp, pos);
    mem.write<float>(A + kMSp + 12, 0.0f);
    if (CS.r.coll(ptr(A + kMOwn), ptr(A + kMSp), 0, ptr(static_cast<gaddr>(hero_moby(mod))), nullptr) == 0) return;
    const gaddr hp = mod.relocate_level(0, D.coll_hit) + 0x20;
    for (int k = 0; k < 3; ++k) pos[k] = mem.read<float>(hp + 4 * k);
}

void circle_missile_motion(openrac::Mod& mod, CircleMissile& m, const float pos[3]) {
    if (!CS.missile) return;
    const openrac::Memory mem = mod.memory();
    openrac::StackFrame room(mod, kRoom);
    const gaddr A = room.address();
    const Routines& r = CS.r;
    const float ft = CS.frame, fsq = CS.frame_sq;

    // sentrybot.c:1727: the speed ramps toward speed1 by a tenth of the gap a frame
    m.speed = m.speed + (m.speed1 - m.speed) / 10.0f * CS.frame_scale_sq;
    // sentrybot.c:1729-1732: FastDecTimer on f3C and the platform carry scaled into `up` feed only the intercept's vec3_sub, which the
    // branch below overwrites before use; they are not reproduced (findings/86 O2).

    float yaw, pitch;
    std::uintptr_t t = m.target;
    const std::uint8_t tstate = t ? mem.read<std::uint8_t>(static_cast<gaddr>(t) + 0x20) : 0;
    float dist_to_target = 1e9f;
    float tp[3] = {}, delta[3] = {};
    if (t != 0 && static_cast<std::int8_t>(tstate) >= 0) {
        // sentrybot.c:1737-1790: the target's place (its moby position, z raised by zoff), the vector from the missile to it
        for (int k = 0; k < 3; ++k) tp[k] = mem.read<float>(static_cast<gaddr>(t) + 0x10 + 4 * k);
        tp[2] += m.zoff;
        for (int k = 0; k < 3; ++k) delta[k] = tp[k] - pos[k];
        dist_to_target = length(delta);
        // If a non-close-assist rocket has clearly flown past its target, drop lock so it doesn't do a 180-deg boomerang.
        if (!m.close_assist && m.timer < kMissileLife - 4 && dist_to_target > 2.0f) {
            const float cp = std::cos(-m.pitch);
            const float fx = std::cos(m.yaw) * cp, fy = std::sin(m.yaw) * cp, fz = std::sin(-m.pitch);
            if (delta[0] * fx + delta[1] * fy + delta[2] * fz < 0.0f) {
                m.target = 0;
                t = 0;
            }
        }
    }
    if (t != 0 && static_cast<std::int8_t>(tstate) >= 0) {
        float s = 0.0f;
        if (m.can_retarget) {
            // the intercept: the target's motion since the last tick (dv), the time s at which the missile meets it at its speed
            float dv[3];
            for (int k = 0; k < 3; ++k) dv[k] = tp[k] - m.prev_aim[k];
            for (int k = 0; k < 3; ++k) m.prev_aim[k] = tp[k];
            put(mem, A + kMDelta, delta);
            put(mem, A + kMDv, dv);
            float c = r.lensq(ptr(A + kMDv));
            float b = (dv[0] * delta[0] + dv[1] * delta[1] + dv[2] * delta[2]) * -2.0f;
            float a = m.speed * m.speed - c;
            c = -r.lensq(ptr(A + kMDelta));
            const float q = r.sqrt(b * b - a * 4.0f * c);
            const float r1 = (-b + q) / (a + a), r2 = (-b - q) / (a + a);
            if (r1 > 0.0f && r2 > 0.0f) {
                s = (r2 < r1) ? r1 : r2;
            } else if (r1 > 0.0f) {
                s = r1;
            } else if (r2 > 0.0f) {
                s = r2;
            } else {
                s = -1.0f;
            }
            // sentrybot.c:1784-1786 (yaw = fast_atan2(x, y), pitch = -fast_atan2(vector_length_xy(v), z)): the intercept's aim when the
            // hit time is in range, else the target's place itself. Only apply lead once the missile has ramped up speed
            // (prevents wild false-lead on ticks 1-4 when m.speed is still near 0).
            float aimv[3];
            if (m.speed >= m.speed1 * 0.5f && s > 0.0f && s < 35.0f) {
                for (int k = 0; k < 3; ++k) aimv[k] = dv[k] * s + delta[k];   // FastVecScale(ip, dv, s); FastVecAdd(ip, ip, delta)
            } else {
                for (int k = 0; k < 3; ++k) aimv[k] = delta[k];
            }
            put(mem, A + kMOut, aimv);
            yaw = r.atan2(aimv[0], aimv[1]);
            pitch = -r.atan2(r.veclenxy(ptr(A + kMOut)), aimv[2]);
        } else {
            put(mem, A + kMOut, delta);
            yaw = r.atan2(delta[0], delta[1]);
            pitch = -r.atan2(r.veclenxy(ptr(A + kMOut)), delta[2]);
        }
    } else if (m.timer < kMissileLife) {
        yaw = m.yaw0;      // sentrybot.c:1792: the spawn's heading while it has no target
        pitch = m.pitch0;
    } else {
        yaw = m.yaw;       // the missile's own rotation
        pitch = m.pitch;
    }

    // Native spring steering (sentrybot.c:1794-1802) for all normal targets.
    // Only close-foot assist targets within 7.5 units get a modest direct turn cap so rockets
    // can pitch down from Giant Clank's high arm pods without overshooting floor-level ankle-biters.
    if (m.close_assist && t != 0 && dist_to_target < 7.0f) {
        const float max_step = ft * 24.0f;
        const float dy = wrap_angle(yaw - m.yaw);
        const float dp = wrap_angle(pitch - m.pitch);
        m.yaw = wrap_angle(m.yaw + std::clamp(dy, -max_step, max_step));
        m.pitch = wrap_angle(m.pitch + std::clamp(dp, -max_step, max_step));
        m.yawvel *= 0.5f;
        m.pitchvel *= 0.5f;
    } else {
        // Smooth damped spring when locked (k1 = 90*fsq, d1 = 12*ft, maxturn = 10*ft ≈ 9.5 deg/tick):
        // gentle enough to visibly curve out of the pods, responsive and damped enough that BOTH
        // wide-set arm pods finish turning onto small on-planet enemies at 8-25u without flying past.
        const float k1 = t != 0 ? fsq * 90.0f : fsq * 6.2831855f;
        const float d1 = t != 0 ? ft * 12.0f : fsq * 3.1415927f;
        const float maxturn = t != 0 ? ft * 10.0f : ft * 4.712389f;
        mem.write<float>(A + kMYawVel, m.yawvel);
        mem.write<float>(A + kMPitchVel, m.pitchvel);
        m.yaw = r.spring(ptr(A + kMYawVel), m.yaw, yaw, k1, d1, maxturn);
        m.pitch = r.spring(ptr(A + kMPitchVel), m.pitch, pitch, k1, d1, maxturn);
        m.yawvel = mem.read<float>(A + kMYawVel);
        m.pitchvel = mem.read<float>(A + kMPitchVel);
    }

    // sentrybot.c:1806: the missile's velocity this tick, from its speed and its rotation (BuildSphericalOffset(vel, speed, rot[2], -rot[1]))
    r.spherical(ptr(A + kMVel), m.speed, m.yaw, -m.pitch);
    get(mem, A + kMVel, m.vel);
}

void circle_fx_flight(openrac::Mod& mod, const float pos[3], const float vel[3], const float dir[3]) {
    if (!CS.ready) return;
    const Routines& r = CS.r;
    const openrac::Memory mem = mod.memory();
    openrac::StackFrame room(mod, kRoom);
    const gaddr A = room.address();
    const float g = CS.frame;

    // sentrybot.c:1808-1815: the random direction (three draws), its length, the backward share of the flight and the random share along it
    float d[3];
    for (int k = 0; k < 3; ++k) d[k] = r.randf(-1.0f, 1.0f);
    float dn[3], back[3], delta[3], v90[3];
    scale_to(d, r.randf(0.1f, 0.2f) * g, dn);                  // vec_scale_to_length(delta, delta, random(0.1, 0.2) * g)
    scale_to(vel, -r.randf(g * 0.1f, g), back);                // vec_scale_to_length(v90, vel, -random(g * 0.1, g))
    for (int k = 0; k < 3; ++k) delta[k] = dn[k] + back[k];    // FastVecAdd(delta, delta, v90)
    const float share = r.randf(0.0f, 1.0f);
    for (int k = 0; k < 3; ++k) v90[k] = vel[k] * share + pos[k];   // vec_scale_to_length(v90, vel, random(0, 1) * speed); FastVecAdd(v90, v90, pos)
    put(mem, A + kPos, pos);
    put(mem, A + kVel, vel);
    put(mem, A + kV90, v90);
    put(mem, A + kDelta, delta);

    // sentrybot.c:1817-1822: the trail's smoke, texture and blend set on the particle the routine returns. The texture is the level's
    // pointer's byte at run time (quartu_missile_smoke_texture_ptr); when the pointer is not set (no level 15), the fallback is used.
    std::uint8_t smoke = CS.smoke_texture;
    const std::uint32_t sp = mod.memory().read<std::uint32_t>(mod.relocate_level(15, D.l15_smoke_ptr));
    if (sp > 0x00100000u && sp < 0x10000000u) smoke = mem.read<std::uint8_t>(sp);
    const std::uintptr_t smoke_rec = r.part44(ptr(A + kV90), ptr(A + kDelta), 60, 0x7F, 0x606060, 3, 40000.0f, 1000.0f, 1.0f, -0.0002f, 0.0f);
    if (smoke_rec) {
        const gaddr rec = guest_of(mod, smoke_rec);
        mem.write<std::uint8_t>(rec + 2, smoke);
        mem.write<std::uint8_t>(rec + 3, 0x44);
    }
    // sentrybot.c:1823: the trail's grey smoke at the missile
    r.part44(ptr(A + kPos), ptr(A + kDelta), 6, 0x7F, 0xB0B0B0, 3, 40000.0f, 1000.0f, 1.0f, -0.0004f, 0.0f);

    // sentrybot.c:1824-1828: the burst's direction is 0.02 along the missile's basis (its up axis), turned by a random angle about its axis.
    // The mod has no moby for the missile, so the basis is built from the heading here: up = world up made perpendicular to the heading,
    // axis = the heading. [I] (findings/86 O1): the game's basis is its moby matrix, which is not reproduced.
    float up[3];
    heading_up(dir, up);
    const float dv0[3] = {up[0] * 0.02f, up[1] * 0.02f, up[2] * 0.02f};
    put(mem, A + kDv, dv0);
    put(mem, A + kAxis, dir);
    r.lookat(ptr(A + kDv), ptr(A + kDv), ptr(A + kAxis), r.randa());
    // sentrybot.c:1828: the burst at the trail's place
    r.burst(ptr(A + kV90), ptr(A + kDv), 0x4F007FFF, 0x1FFFFFFF, 5, 1, 20000.0f);
}

CircleHit circle_missile_hit(openrac::Mod& mod, CircleMissile& m, const float from[3], float pos[3], const float hero_pos[3], float hit[3],
                             float normal[3], float tangent[3], std::uintptr_t* contacted_moby) {
    if (contacted_moby) *contacted_moby = 0;
    // sentrybot.c:1837-1839: a missile that has gone below zero is removed without a hit
    const bool trace = gcmod::dev_env("GC_DEBUG_CIRCLETRACE");
    if (trace) {
        char b[256];
        std::snprintf(b, sizeof b, "CT hit test: pos %.2f %.2f %.2f vel %.4f %.4f %.4f timer %d target %d", pos[0], pos[1], pos[2], m.vel[0], m.vel[1], m.vel[2], m.timer, m.target != 0 ? 1 : 0);
        mod.info(b);
    }
    if (pos[0] < 0.0f || pos[1] < 0.0f || pos[2] < 0.0f) {
        if (trace) mod.info("CT despawn: below zero");
        return CircleHit::Despawn;
    }
    if (!CS.missile) return CircleHit::None;
    const openrac::Memory mem = mod.memory();
    openrac::StackFrame room(mod, kRoom);
    const gaddr A = room.address();
    const std::uintptr_t hero = hero_moby(mod);

    // sentrybot.c:1840-1848: the coll record: the move's direction in the plane (length 1), height 1, the game's constants
    float cv[4];
    const float xy = std::sqrt(m.vel[0] * m.vel[0] + m.vel[1] * m.vel[1]);
    cv[0] = xy > 1e-12f ? m.vel[0] / xy : 0.0f;
    cv[1] = xy > 1e-12f ? m.vel[1] / xy : 0.0f;
    cv[2] = 1.0f;
    cv[3] = 5627.9248f;
    for (int k = 0; k < 4; ++k) mem.write<float>(A + kMColl + 4 * k, cv[k]);
    mem.write<std::uint32_t>(A + kMColl + 0x10, 0);                    // moby: the missile is not a moby here (findings/86 O2)
    mem.write<std::int32_t>(A + kMColl + 0x14, 0x830000);              // flags
    mem.write<std::uint8_t>(A + kMColl + 0x18, 3);                     // kind
    mem.write<std::uint8_t>(A + kMColl + 0x19, 1);                     // one
    mem.write<std::uint16_t>(A + kMColl + 0x1A, 0);                    // id
    mem.write<float>(A + kMColl + 0x1C, 3.0f);                         // radius
    mem.write<std::int32_t>(A + kMColl + 0x20, 1);                     // count
    put(mem, A + kMPos, pos);
    // coll_line(v60, m->pos, 0, hero, &coll) (sentrybot.c:1853): the nearest hit on the segment from the place before this tick's move (v60,
    // `from`) to the place after it (`pos`); read the current overlay's hit record
    put(mem, A + kMFrom, from);
    const int hitflag = CS.r.coll(ptr(A + kMFrom), ptr(A + kMPos), 0, ptr(static_cast<gaddr>(hero)), ptr(A + kMColl));
    if (trace) {
        const gaddr rr = mod.relocate_level(0, D.coll_hit);
        char b[256];
        std::snprintf(b, sizeof b, "CT coll: flag %d hit moby %08x +1C %d point %.2f %.2f %.2f normal %.3f %.3f %.3f hero %08x",
                      hitflag, mem.read<std::uint32_t>(rr + 0x18), mem.read<std::int32_t>(rr + 0x1C), mem.read<float>(rr + 0x20),
                      mem.read<float>(rr + 0x24), mem.read<float>(rr + 0x28), mem.read<float>(rr + 0x40), mem.read<float>(rr + 0x44),
                      mem.read<float>(rr + 0x48), static_cast<unsigned>(hero));
        mod.info(b);
    }
    if (hitflag != 0) {
        // sentrybot.c:1850-1880: what it hit is the record's moby (+0x18); a moby other than the hero and its owner is a moby hit, a
        // moby-less hit with +0x1C positive is terrain. The point, the normal and the surface come from the record.
        const gaddr rec = mod.relocate_level(0, D.coll_hit);
        const std::uintptr_t hm = mem.read<std::uint32_t>(rec + 0x18);
        CircleHit kind = CircleHit::None;
        if (hm != 0) {
            if (hm != hero && hm != m.owner) kind = CircleHit::Moby;
        } else if (mem.read<std::int32_t>(rec + 0x1C) > 0) {
            kind = CircleHit::Terrain;
        }
        if (kind != CircleHit::None) {
            if (kind == CircleHit::Moby) {
                if (contacted_moby) *contacted_moby = hm;
                if (trace) {
                    const int slot = mod.moby_slot_of(static_cast<gaddr>(hm));
                    int oclass = -1;
                    for (const openrac_moby& moby : mod.moby_list()) if (moby.slot == slot) { oclass = moby.oclass; break; }
                    mod.info("CT moby contact ptr " + std::to_string(hm) + " slot " + std::to_string(slot) + " class " + std::to_string(oclass));
                }
            }
            for (int k = 0; k < 3; ++k) {
                hit[k] = mem.read<float>(rec + 0x20 + 4 * k);
                normal[k] = mem.read<float>(rec + 0x40 + 4 * k);
                tangent[k] = mem.read<float>(rec + 0x50 + 4 * k) - mem.read<float>(rec + 0x60 + 4 * k);
            }
            const float nl = length(normal);
            for (int k = 0; k < 3; ++k) normal[k] = nl > 1e-9f ? normal[k] / nl : 0.0f;
            const float tl = length(tangent);
            for (int k = 0; k < 3; ++k) tangent[k] = tl > 1e-9f ? tangent[k] / tl : 0.0f;
        }
        return kind;
    }
    // sentrybot.c:1882-1886: no hit: the timer runs down, and the missile is removed when it is out or too far from the hero (xy)
    mem.write<std::int32_t>(A + kMTimer, m.timer);
    const bool out_of_time = CS.r.fastdec(ptr(A + kMTimer)) != 0;
    m.timer = mem.read<std::int32_t>(A + kMTimer);
    const float dxy = std::sqrt((pos[0] - hero_pos[0]) * (pos[0] - hero_pos[0]) + (pos[1] - hero_pos[1]) * (pos[1] - hero_pos[1]));
    if (out_of_time || dxy > kMissileHeroRange) return CircleHit::Despawn;
    return CircleHit::None;
}

void circle_fx_contact(openrac::Mod& mod, const float pos[3], const float vel[3], const float normal[3], const float tangent[3], bool terrain) {
    if (!CS.ready) return;
    const Routines& r = CS.r;
    const openrac::Memory mem = mod.memory();
    openrac::StackFrame room(mod, kRoom);
    const gaddr A = room.address();
    const float g = CS.frame;

    // v70: the reflected velocity at the hit (sentrybot.c:1863/1872, scaled to 2 g); the normal is the hit record's (+0x40)
    float n[3] = {normal[0], normal[1], normal[2]};
    float nl = length(n);
    if (nl < 1e-9f) { n[0] = -vel[0]; n[1] = -vel[1]; n[2] = -vel[2]; nl = length(n); }
    float v70[3];
    const float vn = vel[0] * n[0] + vel[1] * n[1] + vel[2] * n[2];
    float refl[3];
    for (int k = 0; k < 3; ++k) refl[k] = vel[k] - 2.0f * vn * (n[k] / nl);
    scale_to(refl, 2.0f * g, v70);

    // sentrybot.c:1915-1935 (ten sparks). The terrain branch (bc == 1) turns the surface tangent about the normal by a random angle, the
    // moby branch (bc == 2) takes a spherical offset; both then take the same length, lift and reflected push.
    put(mem, A + kPos, pos);
    put(mem, A + kV70, v70);
    float v100[3];
    for (int k = 0; k < 10; ++k) {
        if (terrain) {
            const float ang = r.randa();
            float tg[3] = {tangent[0], tangent[1], tangent[2]};
            // Rodrigues: the tangent rotated about the normal by ang (the game's K, K2 and M3 matrices give the same rotation)
            const float ca = std::cos(ang), sa = std::sin(ang);
            const float cr[3] = {n[1] * tg[2] - n[2] * tg[1], n[2] * tg[0] - n[0] * tg[2], n[0] * tg[1] - n[1] * tg[0]};
            const float nd = (n[0] * tg[0] + n[1] * tg[1] + n[2] * tg[2]) * (1.0f - ca);
            float rot[3];
            for (int q = 0; q < 3; ++q) rot[q] = tg[q] * ca + cr[q] * sa + n[q] / nl * nd;
            scale_to(rot, r.randf(8.5f, 16.5f) * g, v100);
        } else {
            const float sp = r.randf(8.5f, 16.5f) * g;
            const float a1 = r.randa();
            r.spherical(ptr(A + kV100), sp, a1, r.randa());
            get(mem, A + kV100, v100);
        }
        v100[2] += g * 5.0f;
        for (int q = 0; q < 3; ++q) v100[q] += v70[q];
        put(mem, A + kV100, v100);
        // The spark's texture: the level-15 default (findings/94), registered with the port once (interface 1.33); -1 (the game's own) until then.
        if (CS.spark_ok && CS.spark_id < 128 && mod.has_particle_texture_register()) {
            const int id = mod.particle_texture_register(CS.spark_indices, CS.spark_clut);
            parity_note("particle_texture_register spark", id >= 128);
            if (id >= 128) {
                CS.spark_id = id;
                mod.info("circle: contact spark texture registered: " + std::to_string(id));
            }
        }
        r.shrink(ptr(A + kPos), ptr(A + kV100), 0x4F007FFF, 0x1F00007F, r.randi(60, 120), 1, CS.spark_id >= 128 ? CS.spark_id : -1, -1, 40000.0f);
    }

    // sentrybot.c:1936-1954: the falling spark, its velocity from the camera (the distance to the camera sets its length)
    openrac_camera cv{};
    cv.size = sizeof cv;
    float eye[3] = {pos[0], pos[1], pos[2] + 1.0f};
    if (mod.api().camera_view(&cv) == OPENRAC_HOOK_OK) for (int k = 0; k < 3; ++k) eye[k] = cv.eye[k];
    float rnd[3];
    for (int k = 0; k < 3; ++k) rnd[k] = r.randf(-1.0f, 1.0f);
    float to_cam[3] = {eye[0] - pos[0], eye[1] - pos[1], eye[2] - pos[2]};
    const float dist = length(to_cam);
    to_cam[2] += dist * 0.5f;
    float a[3], b[3];
    scale_to(rnd, dist / 5.0f * g, a);
    scale_to(to_cam, (dist + dist) * g, b);
    for (int k = 0; k < 3; ++k) a[k] += b[k];
    const float cap = g * 10.0f;
    const float al = length(a);
    if (al > cap) for (int k = 0; k < 3; ++k) a[k] = a[k] / al * cap;
    put(mem, A + kV100, a);
    r.spark(ptr(A + kPos), ptr(A + kV100), r.randi(60, 90), 0, 0);

    // sentrybot.c:1955-1981: the puffs, a pair per step, three steps when the camera is 6 or more away (fewer and smaller when nearer)
    int n_pairs = dist < 6.0f ? static_cast<int>(dist) / 2 : 3;
    const float under = dist < 7.0f ? 7.0f - dist : 0.0f;
    if (CS.palettes) {
        for (int i = 0; i < n_pairs; ++i) {
            const float sz = r.randf(8.0f, 10.0f) * g - under * g;
            const int p1 = CS.primary[r.randb(6)];
            const int p2 = CS.secondary[r.randb(6)];
            const int l1 = r.randi(15, 20), l2 = r.randi(25, 30);
            r.puff(ptr(A + kPos), ptr(A + kV70), p1, p2, l1, l2, 0, 400000.0f, 0, sz);
            const int l3 = r.randi(5, 10), l4 = r.randi(15, 20);
            r.puff(ptr(A + kPos), ptr(A + kV70), 0x7FFFFFFF, 0xFFFFFF, l3, l4, 0, 400000.0f, 0, sz * 0.5f);
        }
    }
    // sentrybot.c:1983-2002: ten burst puffs, each in a random direction, its length a random 0..3 frames
    if (CS.palettes) {
        for (int j = 0; j < 10; ++j) {
            float dir[3];
            for (int k = 0; k < 3; ++k) dir[k] = r.randf(-1.0f, 1.0f);
            float dv[3];
            scale_to(dir, r.randf(0.0f, 3.0f) * g, dv);
            put(mem, A + kDv, dv);
            const int p1 = CS.primary[r.randb(6)];
            const int p2 = CS.secondary[r.randb(6)];
            r.alt(ptr(A + kPos), ptr(A + kDv), p1, p2, r.randi(20, 35), 200000.0f);
        }
    }
    // sentrybot.c:2003-2012: the glows (the far grey pair only when the gate is open and the camera is more than 9 away), the yellow and the white.
    // The gate is the level's word at run time; the fallback when it is not a sane value is 0 (findings/86 O6).
    float gate = CS.glow_gate;
    const float gv = mod.memory().read<float>(mod.relocate_level(15, D.l15_glow_gate));
    if (gv >= 0.0f && gv <= 1.0f) gate = gv;
    if (gate < 0.95f && 9.0f < dist) {
        r.glow(nullptr, ptr(A + kPos), ptr(A + kV70), 4.0f, 15, 0x7F, 0x7F, 0x7F, 0x20);
        r.glow(nullptr, ptr(A + kPos), ptr(A + kV70), 4.0f, 24, 0x7F, 0x7F, 0x7F, 0x20);
    }
    r.glow(nullptr, ptr(A + kPos), ptr(A + kV70), 4.0f, 20, 0x7F, 0x7F, 0, 0x30);
    r.glow(nullptr, ptr(A + kPos), ptr(A + kV70), 2.0f, 19, 0xFF, 0xFF, 0xFF, 0x20);

    // sentrybot.c:2026-2027: the contact's sound is the caller's (sounds.cpp); the camera blast makes the blast moby and with it the contact light
    if (CS.blast_template) {
        for (gaddr k = 0; k < kBlastTemplateSize; ++k) mem.write<std::uint8_t>(A + kTemplate + k, CS.blast_bytes[k]);
        r.blast(ptr(A + kTemplate), ptr(A + kPos), 0, nullptr);
    }
}

// Developers (GC_DEBUG_L15CHECK=1, a level-15 run): the game's own memory at the template and the two palettes against what the disc gave, and where
// in the overlay image the game's bytes are. Reads only.
void circle_fx_dev_check(openrac::Mod& mod, int tick) {
    static bool tables_done = false;
    if (!tables_done && gcmod::dev_env("GC_DEBUG_L15CHECK") && mod.loaded_level() >= 1 && tick > 300) {   // the vendor's three placement tables: a hash of each, to compare the discs
        tables_done = true;
        const auto mem = mod.memory();
        const struct { const char* name; gaddr a; int n; } t[3] = {{"pose", D.vendor_pose_l0, 0x6F0}, {"part", D.vendor_part_l0, 0x940}, {"slot30", D.vendor_slot30_l0, 0x6F0}};
        for (const auto& x : t) {
            const gaddr at = mod.api().relocate_level_data(0, x.a);
            std::uint64_t h = 1469598103934665603ull;
            int nonzero = 0;
            for (int i = 0; i < x.n; ++i) { const std::uint8_t b = mem.read<std::uint8_t>(at + static_cast<gaddr>(i)); h = (h ^ b) * 1099511628211ull; nonzero += b != 0; }
            char b[160];
            std::snprintf(b, sizeof b, "L15CHECK vendor table %s level %d: hash %016llx, %d non-zero bytes of %d", x.name, mod.loaded_level(), static_cast<unsigned long long>(h), nonzero, x.n);
            mod.info(b);
        }
    }
    static bool flagged_done = false;
    if (!flagged_done && gcmod::dev_env("GC_DEBUG_L15CHECK") && mod.loaded_level() >= 1 && tick > 300) {   // GetFlaggedPvarWord on live mobys: the same answers on both discs
        flagged_done = true;
        const auto mem = mod.memory();
        int shown = 0;
        mod.info(std::string("L15CHECK flagged function resolved: ") + (CS.r.flagged ? "yes" : "NO"));
        for (const openrac_moby& moby : mod.moby_list()) {
            if (!CS.r.flagged || shown >= 6 || moby.slot <= 0) continue;
            const gaddr m = static_cast<gaddr>(hero_moby(mod)) + static_cast<gaddr>(moby.slot) * 0x100u;
            const gaddr r = static_cast<gaddr>(reinterpret_cast<std::uintptr_t>(CS.r.flagged(ptr(m))));
            char b[160];
            std::snprintf(b, sizeof b, "L15CHECK flagged slot %d flags34 %04x -> %s", moby.slot, static_cast<unsigned>(mem.read<std::uint16_t>(m + 0x34)), r ? "pvar word" : "0");
            mod.info(b); ++shown;
        }
    }
    static bool done = false;
    if (done || !gcmod::dev_env("GC_DEBUG_L15CHECK") || mod.loaded_level() != 15 || tick < 200 || CS.dev_ov.empty()) return;
    done = true;
    const auto mem = mod.memory();
    const auto live = [&](gaddr a, int n) {
        std::vector<std::uint8_t> v(static_cast<std::size_t>(n));
        for (int i = 0; i < n; ++i) v[static_cast<std::size_t>(i)] = mem.read<std::uint8_t>(mod.relocate_level(15, a) + static_cast<gaddr>(i));
        return v;
    };
    const auto hex = [](const std::vector<std::uint8_t>& v) {
        std::string h;
        char b[4];
        for (std::uint8_t c : v) { std::snprintf(b, sizeof b, "%02x", c); h += b; }
        return h;
    };
    const auto where = [&](const std::vector<std::uint8_t>& v) {
        std::string r;
        const auto& o = CS.dev_ov;
        for (std::size_t i = 0; i + v.size() <= o.size() && r.size() < 120; ++i)
            if (std::memcmp(o.data() + i, v.data(), v.size()) == 0) { char b[24]; std::snprintf(b, sizeof b, " 0x%zX", i); r += b; }
        return r.empty() ? std::string(" none") : r;
    };
    const auto lt = live(D.l15_template, 0x50), lp = live(D.l15_primary, 0x18), ls = live(D.l15_secondary, 0x18);
    const bool tmatch = CS.blast_template && std::memcmp(lt.data(), CS.blast_bytes, 0x50) == 0;
    const bool pmatch = CS.palettes && std::memcmp(lp.data(), CS.primary, 0x18) == 0;
    const bool smatch = CS.palettes && std::memcmp(ls.data(), CS.secondary, 0x18) == 0;
    mod.info(std::string("L15CHECK template live==disc ") + (tmatch ? "YES" : "NO") + " primary " + (pmatch ? "YES" : "NO") + " secondary " + (smatch ? "YES" : "NO"));
    mod.info("L15CHECK live template " + hex(lt));
    mod.info("L15CHECK disc template " + hex(std::vector<std::uint8_t>(CS.blast_bytes, CS.blast_bytes + 0x50)));
    mod.info("L15CHECK live template in the image at" + where(lt) + "; image base used " + std::to_string(D.l15_image_base));
    {   // which copy in the image is the loaded one: how many bytes of the live 0x1000 window around the template agree with the image around each candidate
        const auto win = live(D.l15_template - 0x800, 0x1000);
        const auto& o = CS.dev_ov;
        for (std::size_t i = 0x800; i + 0x800 <= o.size(); ++i) {
            if (std::memcmp(o.data() + i, lt.data(), 0x50) != 0) continue;
            int same = 0;
            for (int k = 0; k < 0x1000; ++k) same += o[i - 0x800 + static_cast<std::size_t>(k)] == win[static_cast<std::size_t>(k)];
            char b[96];
            std::snprintf(b, sizeof b, "L15CHECK candidate 0x%zX: %d of 4096 bytes agree", i, same);
            mod.info(b);
        }
    }
    {   // the words blast_native reads from the disc, against the game's memory
        const auto w = [&](gaddr a) { return mem.read<std::uint32_t>(mod.relocate_level(15, a)); };
        const auto d = [&](gaddr a) {
            const std::uint32_t at = a - D.l15_image_base;
            const auto& o = CS.dev_ov;
            return at + 4 <= o.size() ? static_cast<std::uint32_t>(o[at]) | (static_cast<std::uint32_t>(o[at + 1]) << 8) | (static_cast<std::uint32_t>(o[at + 2]) << 16) | (static_cast<std::uint32_t>(o[at + 3]) << 24) : 0xFFFFFFFFu;
        };
        char b[200];
        std::snprintf(b, sizeof b, "L15CHECK words live/disc: owner_life %u/%u texture_word 0x%x/0x%x smoke_ptr 0x%x/0x%x glow_gate 0x%x/0x%x", w(D.l15_owner_life), d(D.l15_owner_life), w(D.l15_texture_word), d(D.l15_texture_word), w(D.l15_smoke_ptr), d(D.l15_smoke_ptr), w(D.l15_glow_gate), d(D.l15_glow_gate));
        mod.info(b);
        const std::uint32_t tp = w(D.l15_texture_word);
        mod.info("L15CHECK live texture byte at the pointer: " + std::to_string(static_cast<int>(mem.read<std::uint8_t>(mod.relocate_level(15, tp)))) + " (pointer 0x" + [&] { char h[16]; std::snprintf(h, sizeof h, "%x", tp); return std::string(h); }() + "); the mod uses " + std::to_string(static_cast<int>(1)));
    }
    mod.info("L15CHECK live primary in the image at" + where(lp) + "; secondary at" + where(ls));
}

}  // namespace gcmod
