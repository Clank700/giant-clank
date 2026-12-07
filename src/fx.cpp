// Giant Clank's attack effects. MIT licensed. See fx.hpp.
#include "fx.hpp"
// TRITRACE begin (findings/39: the developers' env switch for the spawn log)
#include "gcmod.hpp"
// TRITRACE end

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <vector>

#include "assets/disc.hpp"
#include "assets/particles.hpp"
#include "hudgfx.hpp"

namespace gcmod {
namespace fs = std::filesystem;

namespace {

const char* kNames[static_cast<int>(FxKind::Count)] = {"fx_glow", "fx_core", "fx_spark", "fx_fire", "fx_burst", "fx_puff", "fx_smoke"};
// the sprite size in pixels of each kind (the mesh is in pixels): the hero glow is 64, the particle textures 32
constexpr int kSpritePx[static_cast<int>(FxKind::Count)] = {64, 32, 32, 32, 32, 32, 32};
constexpr float kMissileScale = 0.054444f;   // measured in the game's own Giant Clank: the class-256 moby's scale field (+0x2C) as spawned (GC_DEBUG_REF log 'ref attack')
constexpr int kMaxLive = 120;   // the mod's props are shared (256 in all with the model parts): the effects stay inside what is left

struct Live {
    FxSpawn s;
    int age = 0;
    int prop = -1;
};

struct State {
    bool sprites = false, models = false;
    std::string rel = "gc/fx/";
    std::vector<Live> live;
    std::vector<int> free_props[static_cast<int>(FxKind::Count)];
    std::vector<int> free_missile, free_ring;
    unsigned rng = 12345u;
} g;

float rnd() {   // 0..1
    g.rng = g.rng * 1664525u + 1013904223u;
    return static_cast<float>((g.rng >> 8) & 0xFFFF) / 65535.0f;
}
float rnd_signed() { return rnd() * 2.0f - 1.0f; }

bool copy_model(const fs::path& level, const std::string& file, const fs::path& out_dir, const std::string& out_name, const fs::path& tex_dir) {
    std::error_code ec;
    const fs::path src = level / "mobys" / file;
    if (!fs::exists(src, ec)) return false;
    fs::copy_file(src, out_dir / out_name, fs::copy_options::overwrite_existing, ec);
    if (ec) return false;
    std::ifstream in(src, std::ios::binary);
    const std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    const std::string key = "../textures/";
    fs::create_directories(tex_dir, ec);
    for (std::size_t pos = bytes.find(key); pos != std::string::npos; pos = bytes.find(key, pos + 1)) {
        const std::size_t end = bytes.find('"', pos);
        if (end == std::string::npos || end - pos > 80) continue;
        const std::string name = bytes.substr(pos + key.size(), end - pos - key.size());
        fs::copy_file(level / "textures" / name, tex_dir / name, fs::copy_options::overwrite_existing, ec);
    }
    return true;
}

int make_prop(openrac::Mod& mod, const std::string& file) {
    const std::string path = g.rel + file;   // LAGFIX (research/findings/52): the probe notes the first prop of each mesh path
    const int id = lag::created(path, mod.prop_create(path));
    return id;
}

}  // namespace

void fx_init(openrac::Mod& mod, const std::string& plugin_dir, const std::string& data_dir) {
    const fs::path dir = fs::path(plugin_dir) / "gc" / "fx";
    std::error_code ec;
    fs::create_directories(dir, ec);
    bool ok = false;
    std::string why;
    {   // the game's own particle textures, from the player's disc
        gcassets::Disc disc;
        gcassets::ParticleAssets pa;
        if (!disc.Open((fs::path(data_dir) / "iso_data" / "rac1" / "disc.iso").string(), why) || !gcassets::LoadParticleAssets(disc, 15, pa, why)) {
            mod.warn("fx: the game's particle textures could not be read (" + why + "): no effects");
        } else {
            ok = true;
            auto put = [&](FxKind k, bool fx_bank, std::uint32_t index) {
                gcassets::ParticleImage img;
                const bool got = fx_bank ? gcassets::FxTextureRgba(pa, index, img, why) : gcassets::ParticleTextureRgba(pa, index, img, why);
                if (!got || !hudgfx_write_sprite(dir.string(), kNames[static_cast<int>(k)], static_cast<int>(img.width), static_cast<int>(img.height), img.rgba)) ok = false;
            };
            put(FxKind::Glow, true, gcassets::gc_particles::kHeroGlowFx);
            put(FxKind::Core, false, 2);
            put(FxKind::Spark, false, 57);
            put(FxKind::Fire, false, 36);
            put(FxKind::Burst, false, 8);
            put(FxKind::Puff, false, 30);
            put(FxKind::Smoke, false, 1);
            if (!ok) mod.warn("fx: a particle texture could not be decoded (" + why + ")");
        }
    }
    g.sprites = ok;
    const fs::path level = fs::path(data_dir) / "port" / std::string(mod.version()) / "level_15";
    const bool m1 = copy_model(level, "moby_256.glb", dir, "missile.glb", fs::path(plugin_dir) / "gc" / "textures");
    const bool m2 = copy_model(level, "moby_1427.glb", dir, "ring.glb", fs::path(plugin_dir) / "gc" / "textures");
    g.models = m1 && m2;
    mod.info(std::string("fx: sprites ") + (g.sprites ? "ok" : "missing") + ", game models " + (g.models ? "ok" : "missing"));
}

void fx_reset() {
    g.live.clear();
    for (auto& v : g.free_props) v.clear();
    g.free_missile.clear();
    g.free_ring.clear();
}

bool fx_models_ready() { return g.models; }

// LAGFIX begin (research/findings/52-first-use-lag.md): the mesh paths of every effect prop (see fx.hpp)
std::vector<std::string> fx_mesh_paths() {
    std::vector<std::string> out;
    if (g.sprites) for (const char* n : kNames) out.push_back(g.rel + n + ".glb");
    if (g.models) { out.push_back(g.rel + "missile.glb"); out.push_back(g.rel + "ring.glb"); }
    return out;
}
// LAGFIX end

void fx_spawn(const FxSpawn& s) {
    // TRITRACE begin (findings/39: developers, GC_DEBUG_TRITRACE): every spawn call with its arguments; "accepted" 0 when the mod drops it
    if (gcmod::dev_env("GC_DEBUG_TRITRACE"))
        std::fprintf(stderr, "TRI fx spawn kind=%d p=%.3f,%.3f,%.3f v=%.4f,%.4f,%.4f g=%.5f size=%.4f->%.4f a=%.3f->%.3f rgb=%.3f,%.3f,%.3f life=%d roll=%.3f droll=%.3f live=%d sprites=%d\n",
                     static_cast<int>(s.kind), s.p[0], s.p[1], s.p[2], s.v[0], s.v[1], s.v[2], s.gravity, s.size0, s.size1, s.a0, s.a1, s.rgb[0], s.rgb[1], s.rgb[2],
                     s.life, s.roll, s.droll, static_cast<int>(g.live.size()), g.sprites ? 1 : 0);
    // TRITRACE end
    if (!g.sprites || g.live.size() >= static_cast<std::size_t>(kMaxLive)) return;
    if (const char* m = dev_env("GC_FXMASK")) if ((std::atoi(m) >> static_cast<int>(s.kind)) & 1) return;   // developers: leave kinds out
    Live l;
    l.s = s;
    g.live.push_back(l);
}

void fx_release_props(openrac::Mod& mod) {
    for (Live& l : g.live) if (l.prop >= 0) mod.prop_remove(l.prop);
    g.live.clear();
    for (auto& v : g.free_props) { for (int id : v) mod.prop_remove(id); v.clear(); }
    for (int id : g.free_missile) mod.prop_remove(id);
    for (int id : g.free_ring) mod.prop_remove(id);
    g.free_missile.clear();
    g.free_ring.clear();
}

void fx_hide_all(openrac::Mod& mod) {
    for (Live& l : g.live) {
        if (l.prop >= 0) { mod.prop_hide(l.prop, true); g.free_props[static_cast<int>(l.s.kind)].push_back(l.prop); }
    }
    g.live.clear();
}

void fx_tick(openrac::Mod& mod, const openrac_camera& cam) {
    if (!g.sprites) return;
    const float right[3] = {-cam.left[0], -cam.left[1], -cam.left[2]};
    for (std::size_t i = 0; i < g.live.size();) {
        Live& l = g.live[i];
        FxSpawn& s = l.s;
        if (l.age >= s.life) {
            if (l.prop >= 0) { mod.prop_hide(l.prop, true); g.free_props[static_cast<int>(s.kind)].push_back(l.prop); }
            g.live.erase(g.live.begin() + static_cast<std::ptrdiff_t>(i));
            continue;
        }
        const int k = static_cast<int>(s.kind);
        if (l.prop < 0) {
            if (!g.free_props[k].empty()) { l.prop = g.free_props[k].back(); g.free_props[k].pop_back(); }
            else {
                l.prop = make_prop(mod, std::string(kNames[k]) + ".glb");
                if (l.prop < 0) {   // the port shares 256 props among everything: hand back the idle sprites of every kind (the pools only grow otherwise) and try once more
                    for (auto& v : g.free_props) { for (int id : v) mod.prop_remove(id); v.clear(); }
                    for (int id : g.free_missile) mod.prop_remove(id);
                    for (int id : g.free_ring) mod.prop_remove(id);
                    g.free_missile.clear();
                    g.free_ring.clear();
                    l.prop = make_prop(mod, std::string(kNames[k]) + ".glb");
                }
            }
            if (l.prop < 0) {
                static int failed = 0;
                if (failed++ < 3) mod.warn("fx: no prop left for an effect sprite (the shared budget of the port is used up)");
                g.live.erase(g.live.begin() + static_cast<std::ptrdiff_t>(i));
                continue;
            }
        }
        const float t = static_cast<float>(l.age) / static_cast<float>(std::max(1, s.life));
        const float size = s.size0 + (s.size1 - s.size0) * t;
        const float alpha = s.a0 + (s.a1 - s.a0) * t;
        const float roll = s.roll + s.droll * static_cast<float>(l.age);
        const float cr = std::cos(roll), sr = std::sin(roll);
        float rx[3], uy[3];
        for (int a = 0; a < 3; ++a) {
            rx[a] = right[a] * cr + cam.up[a] * sr;
            uy[a] = -right[a] * sr + cam.up[a] * cr;
        }
        const float w = static_cast<float>(kSpritePx[k]);
        const float kk = size / w;
        float m[16];
        for (int a = 0; a < 3; ++a) {
            m[0 + a] = rx[a] * kk;
            m[4 + a] = -uy[a] * kk;
            m[8 + a] = cam.forward[a] * kk;
            m[12 + a] = s.p[a] - rx[a] * (w / 2) * kk + uy[a] * (w / 2) * kk;
        }
        m[3] = m[7] = m[11] = 0.0f;
        m[15] = 1.0f;
        const float tint[4] = {s.rgb[0], s.rgb[1], s.rgb[2], std::max(0.0f, std::min(1.0f, alpha))};
        mod.prop_hide(l.prop, false);
        // the game draws these textures additively (their black is nothing): the same here; smoke and puffs keep their own alpha
        const bool additive = s.kind != FxKind::Smoke && s.kind != FxKind::Glow;   // (the blast's debris, particle 0x0F, and the others are additive too)
        const float tint2[4] = {tint[0] * tint[3], tint[1] * tint[3], tint[2] * tint[3], 1.0f};
        if (!mod.prop_pose(l.prop, m, additive ? tint2 : tint, additive ? OPENRAC_PROP_ADD : OPENRAC_PROP_ALPHA)) { l.prop = -1; l.age = s.life; }
        for (int a = 0; a < 3; ++a) s.p[a] += s.v[a];
        s.v[2] += s.gravity;
        ++l.age;
        ++i;
    }
}

// ---- the game's own models ---------------------------------------------------------------------------------------------------------
int fx_missile_take(openrac::Mod& mod) {
    if (!g.models) return -1;
    if (!g.free_missile.empty()) { const int id = g.free_missile.back(); g.free_missile.pop_back(); return id; }
    return make_prop(mod, "missile.glb");
}
int fx_ring_take(openrac::Mod& mod) {
    if (!g.models) return -1;
    if (!g.free_ring.empty()) { const int id = g.free_ring.back(); g.free_ring.pop_back(); return id; }
    return make_prop(mod, "ring.glb");
}
void fx_model_give(openrac::Mod& mod, int prop, bool ring) {
    if (prop < 0) return;
    mod.prop_hide(prop, true);
    (ring ? g.free_ring : g.free_missile).push_back(prop);
}

void fx_missile_pose(openrac::Mod& mod, int prop, const float p[3], const float dir[3]) {
    if (prop < 0) return;
    float f[3] = {dir[0], dir[1], dir[2]};
    const float fl = std::sqrt(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]);
    if (fl < 1e-4f) return;
    for (float& x : f) x /= fl;
    float r[3] = {f[1], -f[0], 0.0f};   // f x up
    float rl = std::sqrt(r[0] * r[0] + r[1] * r[1]);
    if (rl < 1e-3f) { r[0] = 0; r[1] = 1; r[2] = 0; rl = 1; }
    r[0] /= rl; r[1] /= rl;
    const float u[3] = {r[1] * f[2] - r[2] * f[1], r[2] * f[0] - r[0] * f[2], r[0] * f[1] - r[1] * f[0]};
    const float k = kMissileScale;
    const float m[16] = {f[0] * k, f[1] * k, f[2] * k, 0, r[0] * k, r[1] * k, r[2] * k, 0, u[0] * k, u[1] * k, u[2] * k, 0, p[0], p[1], p[2], 1};
    mod.prop_hide(prop, false);
    mod.prop_pose(prop, m);
}

void fx_ring_pose(openrac::Mod& mod, int prop, const float p[3], float scale, float alpha) {
    if (prop < 0) return;
    const float m[16] = {scale, 0, 0, 0, 0, scale, 0, 0, 0, 0, scale, 0, p[0], p[1], p[2], 1};
    const float tint[4] = {1.0f, 1.0f, 0.875f, std::max(0.0f, std::min(1.0f, alpha))};
    mod.prop_hide(prop, false);
    mod.prop_pose(prop, m, tint, OPENRAC_PROP_ALPHA);
}

// ---- ready-made effects ----------------------------------------------------------------------------------------------------------------
namespace {
void spawn(FxKind kind, const float p[3], const float v[3], float g_, float s0, float s1, float a0, float a1, float r, float gg, float b, int life, float roll = 0, float droll = 0) {
    FxSpawn s;
    s.kind = kind;
    for (int i = 0; i < 3; ++i) { s.p[i] = p[i]; s.v[i] = v ? v[i] : 0.0f; }
    s.gravity = g_; s.size0 = s0; s.size1 = s1; s.a0 = a0; s.a1 = a1; s.rgb[0] = r; s.rgb[1] = gg; s.rgb[2] = b; s.life = life; s.roll = roll; s.droll = droll;
    fx_spawn(s);
}
}  // namespace

void fx_missile_smoke(const float p[3]) {
    // the game's trail puff: particle 36 in grey (colour 0x606060, alpha 0x7F), growing and fading
    const float v[3] = {rnd_signed() * 0.02f, rnd_signed() * 0.02f, 0.02f};
    spawn(FxKind::Fire, p, v, 0.0f, 0.5f, 1.8f, 0.5f, 0.0f, 0.38f, 0.38f, 0.38f, 36, rnd() * 6.28f);
}

void fx_explosion(const float p[3]) {
    // the game's burst: fire burst texture, glow, puffs; sparks fall
    spawn(FxKind::Burst, p, nullptr, 0.0f, 2.0f, 6.5f, 1.0f, 0.0f, 1.0f, 0.9f, 0.6f, 22, rnd() * 6.28f);
    spawn(FxKind::Core, p, nullptr, 0.0f, 2.2f, 5.0f, 1.0f, 0.0f, 1.0f, 1.0f, 0.8f, 10);
    spawn(FxKind::Glow, p, nullptr, 0.0f, 3.5f, 8.0f, 0.55f, 0.0f, 0.9f, 1.0f, 0.4f, 16);
    spawn(FxKind::Smoke, p, nullptr, 0.0f, 2.0f, 6.0f, 0.5f, 0.0f, 0.5f, 0.5f, 0.5f, 30, rnd() * 6.28f);
    for (int i = 0; i < 10; ++i) {
        const float a = rnd() * 6.28f, e = rnd_signed() * 0.9f, sp = 0.12f + rnd() * 0.28f;
        const float v[3] = {std::cos(a) * sp, std::sin(a) * sp, 0.12f + e * 0.1f};
        spawn(FxKind::Burst, p, v, -0.012f, 0.9f, 0.3f, 1.0f, 0.0f, 1.0f, 0.7f, 0.2f, 22 + static_cast<int>(rnd() * 14), rnd() * 6.28f);
    }
}

// A particle's size field is the sprite's HALF-DIAGONAL in world units x 210000 (PARTICLES.md: halfDiagonalPixels = 406.35 * (size / 210000) / (depth + 0.5)), so the
// quad's width is sqrt(2) times the size in world units.
constexpr float kPartW = 1.4142f;

// The game's own particle effects (SDK 1.33, mod.particle_spawn_ex): the game's routine makes the record and the game moves, fades, ends and draws it.
// Covered here: the Triangle flight sparks (T8). The Circle effects are the game's own calls (circle_fx.cpp). The other effects stay sprites.
// The game's time unit is g_frame_time (D_0015EE6C) = 1/60 s per game tick. GC_PART_LOG=1 (developers) logs every call (tick, kind, arguments, answer):
// the parity check against the game's own call arguments (findings/80, section 11).
namespace {
constexpr float kGameFrame = 1.0f / 60.0f;
int part_tick = 0;   // play ticks since the mod's combat ran (fx_clock_tick)
int rnd_int(int lo, int hi) { return std::min(hi, lo + static_cast<int>(rnd() * static_cast<float>(hi - lo + 1))); }
// The game's own options for one call (openrac_particle_spawn): texture and blend -1 keep the game's default, the flags are the
// secondary spawns, rot the smoke's spin rate. Each call site passes what its game call passes (sentrybot.c, findings/80 section 11).
struct GameOptions {
    uint32_t flags = 0;
    int texture = -1;
    int blend = -1;
    float rot = -0.0002f;
};
int game_particle(openrac::Mod& mod, const char* what, uint32_t kind, const float p[3], const float v[3], float size, uint32_t life, uint32_t color,
                  uint32_t color_end, const GameOptions& o) {
    // developers' A/B switches (findings/80 section 11): GC_PART_OFF skips the call (the 'off' run); GC_PART_CONTROL makes the same call with both colours'
    // alpha 0, so the particle draws nothing but the spawn's side effects (the game's random draws, its pool) are the same (findings/75, control run).
    if (dev_env("GC_PART_OFF")) return -2;
    if (dev_env("GC_PART_CONTROL")) {
        color &= 0x00FFFFFFu;
        color_end &= 0x00FFFFFFu;
    }
    openrac_particle_spawn spawn{};
    spawn.kind = kind;
    for (int k = 0; k < 3; ++k) {
        spawn.position[k] = p[k];
        spawn.velocity[k] = v[k];
    }
    spawn.particle_size = size;
    spawn.life_ticks = life;
    spawn.color = color;
    spawn.color_end = color_end;
    spawn.flags = o.flags;
    spawn.texture = o.texture;
    spawn.blend = o.blend;
    spawn.rot = o.rot;
    const int answer = mod.particle_spawn_ex(spawn);
    parity_note("particle_spawn_ex", answer == OPENRAC_HOOK_OK);
    if (dev_env("GC_PART_LOG"))
        std::fprintf(stderr, "PART tick=%d what=%s kind=%u pos=%.6f,%.6f,%.6f vel=%.6f,%.6f,%.6f size=%.1f life=%u color=0x%08X end=0x%08X flags=%u texture=%d blend=%d rot=%.7f answer=%d play_phase=%d\n",
                     part_tick, what, static_cast<unsigned>(kind), p[0], p[1], p[2], v[0], v[1], v[2], static_cast<double>(size), life,
                     static_cast<unsigned>(color), static_cast<unsigned>(color_end), static_cast<unsigned>(o.flags), o.texture, o.blend,
                     static_cast<double>(o.rot), answer, static_cast<int>(mod.play_status().phase));
    return answer;
}
}  // namespace

void fx_clock_tick() { ++part_tick; }
int fx_clock_now() { return part_tick; }


}  // namespace gcmod
