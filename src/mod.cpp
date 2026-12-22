// Giant Clank for Ratchet & Clank: a native mod for OpenRAC. MIT licensed; see README.md.
//
// Milestone 0: the mod loads on both discs, reads its settings and recognises the turn-back hold
// (R3 held for `hold_seconds`), showing the countdown in the HUD and logging the
// change. Later milestones add the body, combat, ammo and vendor (README.md, "Roadmap").
#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include <filesystem>
#include <fstream>
#include <iterator>
#include <mutex>
#include <thread>

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#else
#include <dlfcn.h>
#endif

#include "gc_model.hpp"
#include <unordered_map>

#include "gcmod.hpp"
#include "blast_native.hpp"
#include "circle_fx.hpp"
#include "fx.hpp"
#include "hudgfx.hpp"
#include "assets/hud.hpp"
#include "gamedata.hpp"
#include "hud_icons.hpp"
#include "ammo_view.hpp"
#include "ammo_models.hpp"
#include "rider_model.hpp"
#include "transform_scene.hpp"
#include "sounds.hpp"
#include "openrac/mod.hpp"
// SKIN: the SDK this is built against has prop_set_skin (interface 1.33); with an older SDK (the pinned 1.14) the skinned paths are compiled out and the mod is as before
#if defined(OPENRAC_PROP_JOINTS_MAX)
#define GC_HAVE_PROP_SKIN 1
#endif

// TRITRACE begin (findings/39): the mod-run frame counter of GC_DEBUG_TRITRACE (the native run counts in ref::tick_once)
int g_tt_mod = 0;
// TRITRACE end

#include "openrac/games/rac1.hpp"

// TRIFX begin (findings/45): the engine's charge tint is switched off by the mod (combat.cpp)
namespace gcmod { void combat_tri_clear(openrac::Mod& mod); void blast_native_clear(openrac::Mod& mod); }
// TRIFX end

namespace {

static_assert(OPENRAC_MOD_API_MINOR >= 33, "Giant Clank needs SDK interface 1.33 (weapon registration, models, overlay blend, camera calls)");

struct State {
    float ticks_per_second = 60.0f;  // the port runs the game at 60 ticks a second in both regions (measured: the blast flies 0.667 a tick = 40 units a second)
    int hold_ticks_needed = 150;
    int hold_ticks = 0;              // how long the combo has been held
    bool combo_latched = false;      // true after a change until every button is let go
    bool giant = false;              // Giant Clank is on
    bool infinite_ammo = false;
    std::int64_t price = 180000;
    int giant_limit_ticks = 2700;    // setting giant_seconds: how long he lasts (0 = no limit)
    int giant_ticks = 0;             // how long he has been on, counted while the game plays
};

State g;
int g_order_log = 0;
// Giant Clank's own health (the original's vehicle_hp starts at 200) and his death
constexpr float kGiantHp = 200.0f;
constexpr float kHpPerDamage = 5.0f;   // the game's own rule in his mode is vehicle_hp -= the hit's raw damage (hero_animation_slots.c:2376), but there a bite never lands (bit 1 is refused). Here bites do land (a design choice), and 1 of 200 HP is invisible on the gauge: five times it, a bite is 2.5% (findings/37: bites do land, nobody saw the loss)
float g_gc_hp = kGiantHp;
bool g_dying = false, g_death_fired = false;
bool g_killing_hero = false;   // findings/110: the mod's own hits that end Ratchet pass the damage hook to the game
constexpr int kClipHurt = 6;            // the game's hurt animation of Giant Clank (hero state 0x5D, sequence 6; hero_idle_animation.c:1590-1604)
constexpr int kClipDeath = 7;           // the game's death animation of Giant Clank (hero state 0x62, sequence 7)
char g_msg[48] = {};
int g_msg_ticks = 0;
float g_ratchet_scale = 0.1458f;   // Ratchet's moby scale (read from the game before it is raised for the enemies' sake)
bool g_mechanics_off = false;   // Ratchet's heli-pack, ledge grab and jump chains are switched off
std::uint32_t g_vendor_near = 0;   // playtest 8: the vendor moby Giant Clank stands at (his body is wider than the vendor's 4 units: the game's own prompt never shows), 0: none
bool g_vendor_open_req = false;    // Triangle was pressed there: the menu opens in the tick's update
bool g_vendor_resume = false;
std::uint32_t g_vendor_loads = 0;
bool g_hero_hidden_by_mod = false;
int g_squeeze = 0;       // consecutive checks that found Giant Clank squeezed
int g_fit_clock = 0;
void say(const char* text, float seconds = 2.5f) { std::snprintf(g_msg, sizeof g_msg, "%s", text); g_msg_ticks = static_cast<int>(seconds * g.ticks_per_second); }
std::uint32_t g_overlay_buttons = 0;   // the buttons the vendor overlay takes (set by the last tick)
std::uint32_t g_dbg_report_down = 0;   // CPADLOG (dev only)
std::uint8_t g_dbg_stick[6] = {};       // CAMLOG (dev only): raw pad report bytes 2..7 (the sticks): the last pad report's buttons as the mod received them (Circle is taken out before the game reads it)

// The pad report is the PlayStation 2's: 18 bytes, a button is down when its bit is clear. Bytes 0
// and 1 are the buttons; the result has the OPENRAC_PAD_* bits of the ones that are down.
std::uint32_t buttons_down(const std::uint8_t* report, std::size_t size) {
    if (size < 2) return 0;
    return (static_cast<std::uint32_t>(~report[0]) & 0xFFu) |
           ((static_cast<std::uint32_t>(~report[1]) & 0xFFu) << 8);
}

// M1a test: the whole model as one static prop, to learn how the renderer treats props, textures, scale and
// facing before the model is split into animated parts.
// ---- The model: derived at run time from the player's own game data ------------------------------------------------
// Nothing of the game is shipped. At start the mod reads Giant Clank's model from the player's extracted data
// (<data>/port/<disc>/level_15/mobys/moby_419.glb and its textures), splits it into one rigid part per joint and writes
// the parts and the textures into its own folder (<data>/plugins/giant-clank/gc), where props can read them.
namespace fs = std::filesystem;

fs::path module_path() {
#ifdef _WIN32
    HMODULE hm = nullptr;
    GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                       reinterpret_cast<LPCWSTR>(&module_path), &hm);
    wchar_t buf[2048] = {};
    const DWORD n = GetModuleFileNameW(hm, buf, static_cast<DWORD>(std::size(buf)));
    return n > 0 && n < std::size(buf) ? fs::path(buf) : fs::path();
#else
    Dl_info info{};
    dladdr(reinterpret_cast<void*>(&module_path), &info);
    return info.dli_fname ? fs::path(info.dli_fname) : fs::path();
#endif
}

fs::path resolve_plugin_dir(openrac::Mod& mod) {
    std::error_code ec;
    // Prefer the SDK's plugins_folder() (matches mod->dir in the port on every platform including Android).
    const std::string pf = mod.plugins_folder();
    if (!pf.empty()) {
        const fs::path cand = fs::u8path(pf) / "giant-clank";
        if (fs::exists(cand / "openrac-mod.json", ec) || fs::is_directory(cand, ec)) return cand;
    }
    const fs::path dll = module_path();
    if (dll.empty()) return {};
    // Walk up from the library looking for openrac-mod.json rather than assuming a fixed directory depth.
    fs::path cur = dll.parent_path();
    for (int depth = 0; depth < 4 && !cur.empty(); ++depth) {
        if (fs::exists(cur / "openrac-mod.json", ec)) return cur;
        const fs::path parent = cur.parent_path();
        if (parent == cur) break;
        cur = parent;
    }
    return dll.parent_path().parent_path().parent_path();  // <plugin>/lib/<platform>/<dll>
}

struct Assets {
    gc::Model model;
    std::vector<int> part_joints;  // joints that have a part file, in order
    fs::path plugin_dir;
    fs::path data;                 // the launcher's data folder of this game (the discs are under it)
    gc::Model ratchet;             // Ratchet in his clinging pose, for the levels where the game cannot show him on Giant Clank's back
    std::vector<int> rider_joints; // joints that have a rider part file
    bool rider_ready = false;
    gcmod::TransformScene scene;   // the game's transformation scenes (8: Clank to Giant Clank, 9: back, 6: Veldin II's), replayed by the mod
    bool scene_ready = false;
    std::string scene_error;
    bool skin_giant = false, skin_clank = false, skin_rider = false;   // SKIN: the skinned glb of each model is derived (see namespace skinned)
    bool ready = false;
} assets;

// SKIN begin (research/findings/59-skinned-mod.md) ---------------------------------------------------------------------------------------------
// The skinned props (SDK interface 1.33, prop_set_skin): each model as ONE skinned glb, derived at run time from the player's own export like the
// rigid parts (nothing is bundled). Giant Clank twice: for play (the body's vertices carry the 0.72 the rigid parts' tint gave them, a prop has one
// tint; the head's joints 11, 14 and 15 keep full colour) and for the scenes (untinted, as the baked poses are). The textures are the ones the parts use.
// The files are written next to the parts (gc/mobys, gc/clank10/mobys, gc/ratchet/mobys), under a stamp of the three source sizes.
constexpr const char* kSkinVersion = "skin-1 body 0.72 head 11,14,15";
constexpr float kBodyTint = 0.72f;
const std::vector<int> kHeadJoints = {11, 14, 15};
constexpr const char* kSkinGiantPlay = "gc/mobys/skin_play.glb";
constexpr const char* kSkinGiantScene = "gc/mobys/skin_scene.glb";
constexpr const char* kSkinClank = "gc/clank10/mobys/skin.glb";
constexpr const char* kSkinRider = "gc/ratchet/mobys/skin.glb";

void copy_model_textures(const gc::Model& m, const fs::path& level, const fs::path& tex_out) {
    std::error_code ec;
    fs::create_directories(tex_out, ec);
    for (const std::string& uri : m.texture_uris()) {   // "../textures/<name>"
        const std::string key = "../textures/";
        if (uri.compare(0, key.size(), key) != 0) continue;
        const std::string name = uri.substr(key.size());
        if (!fs::exists(tex_out / name, ec)) fs::copy_file(level / "textures" / name, tex_out / name, fs::copy_options::overwrite_existing, ec);
    }
}

void derive_skins(const fs::path& level) {
#ifndef GC_HAVE_PROP_SKIN
    (void)level;
    return;
#endif
    std::error_code ec;
    const fs::path gcdir = assets.plugin_dir / "gc";
    const fs::path stamp = gcdir / "skin-ready.txt";
    const gc::Model* clank = assets.scene.clank_ready() ? assets.scene.clank_model() : nullptr;
    const std::string want = std::to_string(fs::file_size(level / "mobys" / "moby_419.glb", ec)) + "\n" + std::to_string(fs::file_size(level / "mobys" / "moby_10.glb", ec)) + "\n" +
                             std::to_string(fs::file_size(level / "mobys" / "moby_0.glb", ec)) + "\n" + kSkinVersion + "\n";
    std::string have;
    { std::ifstream in(stamp); std::getline(in, have, '\0'); }
    const bool fresh = have == want;
    auto have_file = [&](const char* rel) { return fs::exists(assets.plugin_dir / rel, ec); };
    std::string err;
    auto make = [&](const char* rel, const gc::Model& m, float factor, const std::vector<int>& bright, const fs::path& textures) {
        if (fresh && have_file(rel)) return true;
        copy_model_textures(m, level, textures);
        if (!m.write_skinned((assets.plugin_dir / rel).string(), factor, bright, &err)) return false;
        return true;
    };
    assets.skin_giant = make(kSkinGiantPlay, assets.model, kBodyTint, kHeadJoints, gcdir / "textures") &&
                        make(kSkinGiantScene, assets.model, 1.0f, {}, gcdir / "textures");
    assets.skin_clank = clank && make(kSkinClank, *clank, 1.0f, {}, gcdir / "clank10" / "textures");
    assets.skin_rider = assets.rider_ready && make(kSkinRider, assets.ratchet, 1.0f, {}, gcdir / "ratchet" / "textures");
    if (assets.skin_giant && (assets.skin_clank || !clank) && (assets.skin_rider || !assets.rider_ready)) std::ofstream(stamp) << want;
    else fs::remove(stamp, ec);
    (void)err;
}
// SKIN end

// VENDORPV begin (research/findings/72-vendor-preview-model.md): the vendor's floating preview of Giant Clank's rows. Giant Clank's own mesh in
// three poses, each written once as a static glb: the idle pose (clip 0 at its first frame, the game's rest pose: the ability's row), the Circle
// volley (clip 8, the first volley 8 ticks into the rocket clip: the rockets row) and the Triangle charge at full charge (clip 12 at the blast's
// key for age 85, the blast's own key formula of tick_hero: the cannon row). The class override draws them (shop.cpp) and they are rigid, so the
// posed vertices are the whole mesh. Their textures are the parts' (gc/textures); nothing else is bundled.
// Every pose is moved in x and y so its bounding-box centre is the idle pose's: the preview's spin axis (shop.cpp preview_matrix) is then the
// same for all three.
#ifdef GC_HAVE_MOBY_CLASS
constexpr const char* kVendorVersion = "vendor-pose-3 preview mesh; clip 0 time 0; rocket clip 8 time 8/60; blast clip 12 key age 85, xy centred on idle";
constexpr float kVolleyClipTime = 8.0f / 60.0f;   // Circle's first volley: 8 ticks after the rocket clip starts (combat.cpp kRocketFire60 - kRocketClip60)
constexpr int kChargeAge = 85;                   // Triangle's charge at its release (combat.cpp: the key advances 1/16 a charge tick from age 8)
void derive_vendor_pose(const fs::path& level) {
    std::error_code ec;
    const fs::path dir = (assets.plugin_dir / kVendorPose).parent_path();
    const fs::path stamp = dir / "ready.txt";
    float blast_key = 6.0f;   // playtest 7: a later step of the charge clip, the arms out (was the release key, 4.8); GC_DEBUG_BLASTKEY tunes it
    if (const char* e = gcmod::dev_env("GC_DEBUG_BLASTKEY")) blast_key = static_cast<float>(std::atof(e));   // developers: the charge key (0..7) of the Triangle pose
    // developers: GC_DEBUG_PVC "dx,dy,dz" (mesh units): the Weapons preview mesh shift from its box centre
    float pvc[3] = {5.4f, -0.33f, 3.5f};   // measured (findings 118): the game spins the preview moby about a point 5.4 mesh units off the figure's box centre in x (-0.33 in y), z lifts him to the panel centre
    if (const char* e = gcmod::dev_env("GC_DEBUG_PVC")) { std::sscanf(e, "%f,%f,%f", &pvc[0], &pvc[1], &pvc[2]); }
    const std::string want = std::to_string(fs::file_size(level / "mobys" / "moby_419.glb", ec)) + "\n" + kVendorVersion + " key " + std::to_string(blast_key) + " pvc " + std::to_string(pvc[0]) + "," + std::to_string(pvc[1]) + "," + std::to_string(pvc[2]) + "\n";
    std::string have;
    { std::ifstream in(stamp); std::getline(in, have, '\0'); }
    bool all = have == want;
    for (const char* f : {kVendorPose, kVendorPoseRocket, kVendorPoseBlast, kWeaponsPreviewPose}) all = all && fs::exists(assets.plugin_dir / f, ec);
    if (all) return;
    struct Pose { const char* out; int clip; float time; };
    const Pose poses[3] = {
        {kVendorPose, 0, 0.0f},
        {kVendorPoseRocket, 8, kVolleyClipTime},
        {kVendorPoseBlast, 12, blast_key * assets.model.clip_duration(12) / 7.0f},
    };
    fs::create_directories(dir, ec);
    float cx0 = 0.0f, cy0 = 0.0f;
    for (int i = 0; i < 3; ++i) {
        std::vector<gc::Mat4> jw;
        assets.model.evaluate(poses[i].clip, poses[i].time, jw);
        std::vector<float> pos, nrm;
        if (!assets.model.skin(jw, pos, nrm) || pos.size() < 3) { fs::remove(stamp, ec); return; }
        float lo[2] = {pos[0], pos[1]}, hi[2] = {pos[0], pos[1]};
        for (std::size_t v = 0; v + 2 < pos.size(); v += 3)
            for (int k = 0; k < 2; ++k) { lo[k] = std::min(lo[k], pos[v + k]); hi[k] = std::max(hi[k], pos[v + k]); }
        const float cx = 0.5f * (lo[0] + hi[0]), cy = 0.5f * (lo[1] + hi[1]);
        if (i == 0) {
            cx0 = cx; cy0 = cy;
            // The Weapons screen's turntable: the same idle pose with its whole bounding-box centre (x, y and z) on the origin, so the game's
            // own spin of the preview moby turns him about his own axis (findings 118). Written before the xy shift below (cx0 - cx = 0 here).
            float zlo = pos[2], zhi = pos[2];
            for (std::size_t v = 0; v + 2 < pos.size(); v += 3) { zlo = std::min(zlo, pos[v + 2]); zhi = std::max(zhi, pos[v + 2]); }
            std::vector<float> centred(pos);
            for (std::size_t v = 0; v + 2 < centred.size(); v += 3) {
                centred[v] += pvc[0] - cx; centred[v + 1] += pvc[1] - cy; centred[v + 2] += pvc[2] - 0.5f * (zlo + zhi);
            }
            std::string err0;
            if (!assets.model.write_posed((assets.plugin_dir / kWeaponsPreviewPose).string(), centred, nrm, "", &err0)) { fs::remove(stamp, ec); return; }
        }
        for (std::size_t v = 0; v + 2 < pos.size(); v += 3) { pos[v] += cx0 - cx; pos[v + 1] += cy0 - cy; }
        std::string err;
        if (!assets.model.write_posed((assets.plugin_dir / poses[i].out).string(), pos, nrm, "", &err)) { fs::remove(stamp, ec); return; }
    }
    std::ofstream(stamp) << want;
}
#else
void derive_vendor_pose(const fs::path&) {}
#endif
// VENDORPV end

// The transformation charge's 3D model (the ammunition of item 0x24): Giant Clank's own head, the part of his model the skin keeps at full colour (joints 11, 14
// and 15), cut from his bind pose at run time from the player's data (never bundled). It stands on the ammunition models' footprint (z up from 0, about 18 high,
// centred) and is written as one part into gc/ammo, where the ammunition models live (its texture is gc/textures/<name> as for the parts).
constexpr const char* kChargeVersion = "charge-head-1 joints 11,14,15 height 18";
void derive_charge_head(const fs::path& level) {
    std::error_code ec;
    const fs::path dir = assets.plugin_dir / "gc" / "ammo";
    const fs::path stamp = dir / "charge-ready.txt";
    const std::string want = std::to_string(fs::file_size(level / "mobys" / "moby_419.glb", ec)) + "\n" + kChargeVersion + "\n";
    std::string have;
    { std::ifstream in(stamp); std::getline(in, have, '\0'); }
    if (have == want && fs::exists(assets.plugin_dir / gcmod::kAmmoChargeGlb, ec)) return;
    fs::remove(stamp, ec);
    gc::Part merged;
    merged.joint = 0;   // written as part_000.glb
    bool have_prim = false;
    for (const gc::Part& part : assets.model.parts()) {
        if (std::find(kHeadJoints.begin(), kHeadJoints.end(), part.joint) == kHeadJoints.end()) continue;
        const gc::Mat4& bw = assets.model.bind_world(part.joint);
        for (const gc::PartPrim& pp : part.prims) {
            if (!have_prim) { merged.prims.push_back(gc::PartPrim()); merged.prims.back().material = pp.material; have_prim = true; }
            gc::PartPrim& m = merged.prims.front();
            if (m.material != pp.material) continue;   // the head has one material (moby_0005); another would need a second primitive
            const std::uint32_t base = static_cast<std::uint32_t>(m.pos.size() / 3);
            const std::size_t n = pp.pos.size() / 3;
            for (std::size_t v = 0; v < n; ++v) {   // bind-local -> model space (column-major: out[r] = sum_c M[c*4+r] v[c] + M[12+r]; normals turn with the upper 3x3)
                for (int r = 0; r < 3; ++r) m.pos.push_back(bw[0 * 4 + r] * pp.pos[v * 3] + bw[1 * 4 + r] * pp.pos[v * 3 + 1] + bw[2 * 4 + r] * pp.pos[v * 3 + 2] + bw[12 + r]);
                for (int r = 0; r < 3; ++r) m.nrm.push_back(bw[0 * 4 + r] * pp.nrm[v * 3] + bw[1 * 4 + r] * pp.nrm[v * 3 + 1] + bw[2 * 4 + r] * pp.nrm[v * 3 + 2]);
                m.uv.push_back(pp.uv[v * 2]); m.uv.push_back(pp.uv[v * 2 + 1]);
                for (int k = 0; k < 4; ++k) m.col.push_back(pp.col[v * 4 + k]);
                m.light.push_back(pp.light[v]);
                m.src.push_back(static_cast<std::uint32_t>(m.src.size()));
            }
            for (std::uint32_t i : pp.idx) m.idx.push_back(base + i);
        }
    }
    if (!have_prim || merged.prims.front().pos.empty()) return;
    gc::PartPrim& m = merged.prims.front();
    float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
    for (std::size_t v = 0; v + 2 < m.pos.size(); v += 3)
        for (int k = 0; k < 3; ++k) { lo[k] = std::min(lo[k], m.pos[v + k]); hi[k] = std::max(hi[k], m.pos[v + k]); }
    const float height = std::max(1e-4f, hi[2] - lo[2]), k = 18.0f / height;
    for (std::size_t v = 0; v + 2 < m.pos.size(); v += 3) {   // stand on z 0, centred on x and y, scaled to the ammunition models' size
        m.pos[v] = (m.pos[v] - 0.5f * (lo[0] + hi[0])) * k;
        m.pos[v + 1] = (m.pos[v + 1] - 0.5f * (lo[1] + hi[1])) * k;
        m.pos[v + 2] = (m.pos[v + 2] - lo[2]) * k;
    }
    std::string err;
    std::vector<gc::Part> one;
    one.push_back(std::move(merged));
    if (assets.model.write_parts(one, dir.string(), &err).empty()) return;
    std::ofstream(stamp) << want;
}

// Returns an empty string when all is well, else why Giant Clank cannot be shown.
std::string prepare_assets(openrac::Mod& mod, const std::string& disc) {
    assets.plugin_dir = resolve_plugin_dir(mod);
    if (assets.plugin_dir.empty()) return "cannot find the mod's own folder";
    fs::path data = assets.plugin_dir.parent_path().parent_path();     // <data>/plugins/<id>
    if (const char* env = gcmod::dev_env("GC_DATA_DIR")) data = env;       // for the test harness
    else if (const std::string own = gcmod::game_data_folder(mod, "rac1", data.string()); !own.empty()) data = own;  // the SDK's answer (1.34), else the guessed one
    gcmod::set_own_data_folder(data.string());
    if (gcmod::dev_env("GC_GAMEDATA_PROBE")) gcmod::probe_games(mod);
    assets.data = data;
    const fs::path level = data / "port" / disc / "level_15";
    const fs::path src = level / "mobys" / "moby_419.glb";
    std::error_code ec;
    if (!fs::exists(src, ec)) return "Giant Clank's model is not in your game data (" + src.string() + ")";
    std::string err;
    if (!assets.model.load(src.string(), &err)) return "cannot read Giant Clank's model: " + err;
    const fs::path out = assets.plugin_dir / "gc";
    const fs::path stamp = out / "ready.txt";
    const std::string want = std::to_string(fs::file_size(src, ec)) + "\nparts-8\n";
    std::string have;
    { std::ifstream in(stamp); std::getline(in, have, '\0'); }
    if (have != want) {
        fs::create_directories(out / "mobys", ec);
        fs::create_directories(out / "textures", ec);
        assets.part_joints = assets.model.write_parts((out / "mobys").string(), &err);
        if (assets.part_joints.empty()) return "cannot write Giant Clank's parts: " + err;
        // the textures the model names, copied from the same level
        std::ifstream in(src, std::ios::binary);
        const std::string bytes((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        const std::string key = "../textures/";
        for (std::size_t pos = bytes.find(key); pos != std::string::npos; pos = bytes.find(key, pos + 1)) {
            const std::size_t end = bytes.find('"', pos);
            if (end == std::string::npos || end - pos > 80) continue;
            const std::string name = bytes.substr(pos + key.size(), end - pos - key.size());
            fs::copy_file(level / "textures" / name, out / "textures" / name, fs::copy_options::overwrite_existing, ec);
        }
        std::ofstream(stamp) << want;
    } else {
        for (const gc::Part& p : assets.model.parts()) assets.part_joints.push_back(p.glow ? p.joint + 1000 : p.joint);
    }
    {   // Ratchet on his back: rigid parts of his model with the clinging clip (the game's sequence 0x81), where the game's own animation is missing
        const fs::path rsrc = level / "mobys" / "moby_0.glb";
        const fs::path rout = assets.plugin_dir / "gc" / "ratchet";
        std::string rerr;
        if (fs::exists(rsrc, ec) && assets.ratchet.load(rsrc.string(), &rerr)) {
            const std::string rwant = std::to_string(fs::file_size(rsrc, ec)) + "\nrider-5\n";
            std::string rhave;
            { std::ifstream in(rout / "ready.txt"); std::getline(in, rhave, '\0'); }
            std::vector<int> joints;
            bool okr = true;
            if (rhave != rwant) {
                fs::create_directories(rout / "mobys", ec);
                okr = gc::build_rider_parts(rsrc.string(), (rout / "mobys").string(), joints, rerr);
                if (okr) std::ofstream(rout / "ready.txt") << rwant;
            } else {   // the part files are named by their joint: part_NNN.glb
                for (const auto& e : fs::directory_iterator(rout / "mobys", ec)) {
                    const std::string n = e.path().filename().string();
                    if (n.size() > 9 && n.compare(0, 5, "part_") == 0 && n.compare(n.size() - 4, 4, ".glb") == 0) joints.push_back(std::atoi(n.c_str() + 5));
                }
                std::sort(joints.begin(), joints.end());
                okr = !joints.empty();
            }
            if (okr && gc::rider_clip_index(assets.ratchet, gc::kRiderClip) >= 0) { assets.rider_joints = joints; assets.rider_ready = true; }
        }
    }
    {   // the transformation scenes, from the player's disc
        std::string serr;
        assets.scene_ready = assets.scene.load((data / "iso_data" / "rac1" / "disc.iso").string(), assets.model, (level / "mobys" / "moby_10.glb").string(), assets.plugin_dir.string(), serr);
        if (!assets.scene_ready) assets.scene_error = serr;   // the mod then just switches
    }
    derive_skins(level);
    derive_vendor_pose(level);
    derive_charge_head(level);
    gcmod::ammo_view_init(mod, assets.plugin_dir.string(), data.string());   // the ammunition models (never bundled: derived from the installs)
    assets.ready = true;
    return "";
}

struct Body {
    std::vector<int> props;       // one prop per model part, in assets.part_joints order
    std::uint32_t loads = ~0u;
    std::vector<gc::Mat4> jw;     // the current pose: every joint's world matrix in the model's frame
    float anim_time = 0.0f;       // seconds into the current clip
    float prev_anim_key = -1.0f; // last sound key time in the current clip
    int clip = 0;
    int action_clip = -1;         // an attack's clip while it plays
    int action_ticks = 0;
    int blast_from_clip = 0;
    float blast_from_time = 0.0f;
    float grow = 0.0f;            // 0 to 1: the transformation in and out
    int arm_point_joint[2] = {-1, -1};  // the joints of the two rocket pods
    int lights[3] = {-1, -1, -1};    // glow spheres: the two eyes (green) and the antenna's light (red)
    int hero_slot = -1;
    int rider = -1;         // the figure of Ratchet on Giant Clank's back
    std::vector<int> rider_props;   // props of Ratchet's parts (levels without the game's own clinging animation)
    float rider_time = 0.0f;
    bool hidden_hero = false;
} body;

// Where Ratchet sits on Giant Clank's back, in his frame (measured in the game's own mode, Quartu), and his animation.
constexpr std::size_t kRiderJoint = 73;
constexpr unsigned kRiderSeq = 129;
constexpr float kHeroScale = 0.145f;
openrac::gaddr kHeroBase = 0x13F450;  // g_hero (gcmod::D.hero: PAL 0x13F450, NTSC 0x13F350)

// Giant Clank's feel against Ratchet's, measured in the game's own Giant Clank mode in Quartu (docs/DESIGN.md):
// jump take-off speed 0.244 vs 0.156 per tick, same gravity (so the apex is 3.70 vs 1.63 units), walk 0.099 vs 0.094 per tick.
constexpr float kJumpBoost = 0.244f / 0.156f;
constexpr float kSpeedScale = 0.099f / 0.094f;
constexpr openrac::gaddr kSpeedScaleField = 0xA6C;   // hero.speed_scale: the target speed is frame_time * 5.7 * speed_scale
float g_saved_speed_scale = 1.0f;
float g_prev_vz = 0.0f;
bool g_speed_applied = false;
bool g_cross_launch = false;   // the Cross jump carries the native launch (findings/89): its take-off is the game's own impulse, not the boost

// SKIN begin (research/findings/59-skinned-mod.md) ---------------------------------------------------------------------------------------------
// One skinned prop per model when the port has prop_set_skin (interface 1.33, the SDK this is built against has OPENRAC_PROP_JOINTS_MAX): Giant
// Clank in play, Giant Clank and Clank in the transformation scenes, Ratchet on his back. The skin matrix of joint j is joint_world[j] * ibm[j]
// (gc::Model::skin_matrices, the SDK's one convention); the prop's own pose is what the rigid parts' matrix was with the joint matrix taken out:
// the model-to-world placement (yaw, scale, origin). Every rigid path stays as the fallback, chosen at run time (enabled()).
namespace skinned {
struct Slot { int id = -1; bool failed = false; };
struct State {
    Slot giant_play, giant_scene, clank, rider;
    std::vector<float> m;   // scratch: the matrices of one call
    int calls = 0, refused = 0;
    double sum_ms = 0, max_ms = 0;
    bool warned = false;
} s;

// The port has the call, the SDK this mod is built against has it, the files are derived, and a developer did not switch it off (GC_NOSKIN, GC_DEV builds).
bool enabled(openrac::Mod& mod) {
#ifdef GC_HAVE_PROP_SKIN
    return (assets.skin_giant || assets.skin_clank || assets.skin_rider) && mod.has_prop_skin() && !gcmod::dev_env("GC_NOSKIN");
#else
    (void)mod;
    return false;
#endif
}
// Per model: what the mesh registration and the draw paths use.
bool giant_on(openrac::Mod& mod) { return assets.skin_giant && enabled(mod) && !s.giant_play.failed && !s.giant_scene.failed; }
bool clank_on(openrac::Mod& mod) { return assets.skin_clank && enabled(mod) && !s.clank.failed; }
bool rider_on(openrac::Mod& mod) { return assets.skin_rider && enabled(mod) && !s.rider.failed; }

void level_changed() { s.giant_play.id = s.giant_scene.id = s.clank.id = s.rider.id = -1; }   // the props went with their level (a failed one is tried again)

void hide(openrac::Mod& mod, const Slot& sl, bool hidden) { if (sl.id >= 0) mod.prop_hide(sl.id, hidden); }

// A model-to-world matrix: yaw about Z (cos c, sin s), uniform scale k, then the origin (column-major).
void placement(float m[16], float c, float sn, float k, const float origin[3]) {
    const float cols[3][3] = {{c * k, sn * k, 0.0f}, {-sn * k, c * k, 0.0f}, {0.0f, 0.0f, k}};
    for (int col = 0; col < 3; ++col) { for (int r = 0; r < 3; ++r) m[col * 4 + r] = cols[col][r]; m[col * 4 + 3] = 0.0f; }
    m[12] = origin[0]; m[13] = origin[1]; m[14] = origin[2]; m[15] = 1.0f;
}

// Skins and places one model: `path` is made a prop the first time (registered with the batch, so no level read), `jw` is the pose in model space,
// `pose` the placement. True when it was drawn; false (and the slot marked failed when the prop cannot be made) when the caller must use the rigid parts.
bool put(openrac::Mod& mod, Slot& sl, const char* path, const gc::Model& model, const std::vector<gc::Mat4>& jw, const float pose[16], const float* tint) {
#ifdef GC_HAVE_PROP_SKIN
    if (sl.failed) return false;
    if (sl.id < 0) {
        sl.id = gcmod::lag::created(path, mod.prop_create(path));
        if (sl.id < 0) { sl.failed = true; mod.warn(std::string("cannot create the skinned prop ") + path + "; the rigid parts are used"); return false; }
    }
    const auto t0 = std::chrono::steady_clock::now();
    model.skin_matrices(jw, s.m);
    const bool ok = mod.prop_set_skin(sl.id, s.m.data(), s.m.size() / 16);
    gcmod::parity_note("prop_set_skin", ok);
    mod.prop_hide(sl.id, false);
    if (tint) mod.prop_pose(sl.id, pose, tint, OPENRAC_PROP_OPAQUE); else mod.prop_pose(sl.id, pose);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    s.sum_ms += ms; s.max_ms = std::max(s.max_ms, ms); ++s.calls;
    if (!ok) { ++s.refused; if (!s.warned) { s.warned = true; mod.warn(std::string("prop_set_skin refused the matrices of ") + path); } }
    return true;
#else
    (void)mod; (void)sl; (void)path; (void)model; (void)jw; (void)pose; (void)tint;
    return false;
#endif
}

void log_stats(openrac::Mod& mod) {
    if (s.calls <= 0) return;
    char b[200];
    std::snprintf(b, sizeof b, "skinned props: %d skin+pose calls, %.3f ms on average, %.3f ms at most, %d refused", s.calls, s.sum_ms / s.calls, s.max_ms, s.refused);
    mod.info(b);
    s.sum_ms = s.max_ms = 0; s.calls = s.refused = 0;
}
}  // namespace skinned
// SKIN end

// ---- Ratchet on Giant Clank's back, as the game does it ----------------------------------------------------------------------------
// update_hero_bone_attachment (hero_idle_and_animation.c:801): Ratchet's own moby gets the position and the rotation rows of Giant Clank's
// bone, its flags lose the hidden bits, the game blends it to animation 0x81, advances it and rebuilds its matrix. The mod does the same
// with the game's own functions, after the hero update: the bone is the model's joint 73 (found by fitting), posed by the same clip as
// the model parts. PAL/NTSC-U symbols come from the port's function tables.
struct RiderFns {
    void (*blend)(std::uint32_t, std::int32_t, std::int32_t, std::int32_t) = nullptr;   // MobyBlendAnimation(moby, seq, frame, blend_frames)
    void (*advance)(std::uint32_t) = nullptr;                                            // MobyAnimAdvance(moby)
    void (*build)(std::uint32_t) = nullptr;                                              // moby_build_matrix(moby)
    void (*euler)(std::uint32_t, std::uint32_t) = nullptr;                               // matrix_to_euler(matrix, euler out)
    std::int32_t (*ticks)(std::int32_t) = nullptr;                                       // scale_ticks(n)
    bool ok() const { return blend && advance && build && euler && ticks; }
} rider_fns;

void attach_rider(openrac::Mod& mod, const std::vector<gc::Mat4>& jw, float yaw) {
    if (!rider_fns.ok() || jw.size() <= kRiderJoint) return;
    const auto mem = mod.memory();
    const std::uint32_t rat = mem.read<std::uint32_t>(kHeroBase + 0x2080);   // Ratchet's own moby (Hero.moby; hero+0xA88 is only a moby inside the Giant Clank levels)
    if (!rat || mod.moby_slot_of(rat) < 0) return;
    const gc::Mat4& m = jw[kRiderJoint];
    const float k = 0.75f * std::max(0.02f, body.grow);                       // Giant Clank's moby scale applies to the bone's translation only
    const float c = std::cos(yaw), s = std::sin(yaw);
    // the bone's world rotation = Rz(yaw) * the joint's rotation: axes as rows (the game's row-vector matrices), then the position
    const float ax[3][3] = {{c * m[0] - s * m[1], s * m[0] + c * m[1], m[2]},
                            {c * m[4] - s * m[5], s * m[4] + c * m[5], m[6]},
                            {c * m[8] - s * m[9], s * m[8] + c * m[9], m[10]}};
    const float hx = mem.read<float>(kHeroBase + 0x80), hy = mem.read<float>(kHeroBase + 0x84), hz = mem.read<float>(kHeroBase + 0x88);
    for (int r = 0; r < 3; ++r) {
        mem.write<float>(rat + 0xC0 + r * 0x10 + 0, ax[r][0]);
        mem.write<float>(rat + 0xC0 + r * 0x10 + 4, ax[r][1]);
        mem.write<float>(rat + 0xC0 + r * 0x10 + 8, ax[r][2]);
        mem.write<float>(rat + 0xC0 + r * 0x10 + 12, 0.0f);
    }
    mem.write<float>(rat + 0x10, hx + (c * m[12] - s * m[13]) * k);
    mem.write<float>(rat + 0x14, hy + (s * m[12] + c * m[13]) * k);
    mem.write<float>(rat + 0x18, hz + m[14] * k);
    rider_fns.euler(rat + 0xC0, rat + 0x40);                                  // matrix_to_euler(buf, m + 0x40)
    mem.write<std::uint16_t>(rat + 0x34, static_cast<std::uint16_t>(mem.read<std::uint16_t>(rat + 0x34) & 0xFFBE));   // visible again
    rider_fns.blend(rat, 0x81, 0, rider_fns.ticks(10));                      // the clinging animation
    rider_fns.advance(rat);
    rider_fns.build(rat);
    mem.write<std::uint8_t>(rat + 0x7F, 0);                                   // no shadow range: the game zeroes it on the rider too
    if (gcmod::dev_env("GC_DEBUG_RIDER")) {
        static int n = 0;
        if (++n % 100 == 1) {
            char b[400];
            { openrac_pose hq{}; hq.size = sizeof hq; mod.hero_pose(hq); char hb[200]; std::snprintf(hb, sizeof hb, "hero struct %.3f %.3f %.3f  hero_pose %.3f %.3f %.3f", mem.read<float>(kHeroBase + 0x80), mem.read<float>(kHeroBase + 0x84), mem.read<float>(kHeroBase + 0x88), hq.position[0], hq.position[1], hq.position[2]); mod.info(hb); }
            mod.info("hero moby scale " + std::to_string(mem.read<float>(rat + 0x2C)));
            mod.info("hero.moby " + std::to_string(mem.read<std::uint32_t>(kHeroBase + 0x2080)) + " rat " + std::to_string(rat) + " class(+0x20) rat " + std::to_string(mem.read<std::uint16_t>(rat + 0x20)) + " heromoby " + std::to_string(mem.read<std::uint16_t>(mem.read<std::uint32_t>(kHeroBase + 0x2080) + 0x20)));
            std::snprintf(b, sizeof b, "rider t=%d rat %p pos %.4f %.4f %.4f rows %.4f %.4f %.4f / %.4f %.4f %.4f / %.4f %.4f %.4f seq %d frame %d flags %04X", n, (void*)(std::uintptr_t)rat, mem.read<float>(rat + 0x10), mem.read<float>(rat + 0x14), mem.read<float>(rat + 0x18),
                          mem.read<float>(rat + 0xC0), mem.read<float>(rat + 0xC4), mem.read<float>(rat + 0xC8), mem.read<float>(rat + 0xD0), mem.read<float>(rat + 0xD4), mem.read<float>(rat + 0xD8), mem.read<float>(rat + 0xE0), mem.read<float>(rat + 0xE4), mem.read<float>(rat + 0xE8),
                          int(mem.read<std::uint8_t>(rat + 0x52)), int(mem.read<std::uint8_t>(rat + 0x50)), int(mem.read<std::uint16_t>(rat + 0x34)));
            mod.info(b);
        }
    }
}

// Ratchet's own parts on the seat (the levels where the game's animation of him clinging does not exist): his model posed by the clinging
// clip, at the bone's place, turned with Giant Clank, at the moby scale the game gives Ratchet.
void pose_rider_props(openrac::Mod& mod, const std::vector<gc::Mat4>& jw, float yaw, bool show) {
    if (!assets.rider_ready) return;
    if (!show || jw.size() <= kRiderJoint) { for (int id : body.rider_props) if (id >= 0) mod.prop_hide(id, true); skinned::hide(mod, skinned::s.rider, true); return; }
    if (skinned::rider_on(mod)) {   // SKIN: Ratchet's whole model as one skinned prop; the placement is what the rigid parts' matrix was without the joint's
        const auto mem = mod.memory();
        const float sr = g_ratchet_scale;
        std::vector<gc::Mat4> rw;
        if (!gc::rider_evaluate(assets.ratchet, gc::kRiderClip, 0.0f, rw)) return;   // (natively the cling never advances: frame 0 every tick, see below)
        const gc::Mat4& b = jw[kRiderJoint];
        const float k = 0.75f * std::max(0.02f, body.grow);
        const float c = std::cos(yaw), s = std::sin(yaw);
        const float hx = mem.read<float>(kHeroBase + 0x80), hy = mem.read<float>(kHeroBase + 0x84), hz = mem.read<float>(kHeroBase + 0x88);
        const float seat[3] = {hx + (c * b[12] - s * b[13]) * k, hy + (s * b[12] + c * b[13]) * k, hz + b[14] * k};
        float m[16] = {};
        for (int i = 0; i < 3; ++i) {   // column i of the bone's rotation turned by the yaw, times Ratchet's scale
            m[i * 4 + 0] = sr * (c * b[4 * i] - s * b[4 * i + 1]);
            m[i * 4 + 1] = sr * (s * b[4 * i] + c * b[4 * i + 1]);
            m[i * 4 + 2] = sr * b[4 * i + 2];
        }
        for (int r = 0; r < 3; ++r) m[12 + r] = seat[r];
        m[15] = 1.0f;
        if (skinned::put(mod, skinned::s.rider, kSkinRider, assets.ratchet, rw, m, nullptr)) return;
    }
    if (body.rider_props.empty()) {
        for (int j : assets.rider_joints) {
            char path[80];
            std::snprintf(path, sizeof path, "gc/ratchet/mobys/part_%03d.glb", j);
            body.rider_props.push_back(gcmod::lag::created(path, mod.prop_create(path)));   // LAGFIX (research/findings/52): probe note
        }
    }
    const auto mem = mod.memory();
    const float sr = g_ratchet_scale;
    body.rider_time = 0.0f;   // natively the cling never advances: frame 0 every tick (MobyBlendAnimation(m, 0x81, 0, 10) each tick; findings/34: rframe 0 in 881 of 881 ticks)
    std::vector<gc::Mat4> rw;
    if (!gc::rider_evaluate(assets.ratchet, gc::kRiderClip, body.rider_time, rw)) return;
    const gc::Mat4& b = jw[kRiderJoint];
    const float k = 0.75f * std::max(0.02f, body.grow);
    const float c = std::cos(yaw), s = std::sin(yaw);
    const float hx = mem.read<float>(kHeroBase + 0x80), hy = mem.read<float>(kHeroBase + 0x84), hz = mem.read<float>(kHeroBase + 0x88);
    const float seat[3] = {hx + (c * b[12] - s * b[13]) * k, hy + (s * b[12] + c * b[13]) * k, hz + b[14] * k};
    for (std::size_t i = 0; i < body.rider_props.size() && i < assets.rider_joints.size(); ++i) {
        if (body.rider_props[i] < 0) continue;
        const std::size_t j = static_cast<std::size_t>(assets.rider_joints[i]);
        if (j >= rw.size()) continue;
        const gc::Mat4& w = rw[j];
        // Ratchet turns with Giant Clank's joint 5 (GLB joint 73) AND his yaw: update_hero_bone_attachment (hero_idle_and_animation.c:802-818) gives him the
        // bone's rotation times the yaw (research/findings/34): ncol[i] is that rotation's column i in the world.
        float ncol[3][3];
        for (int i = 0; i < 3; ++i) { ncol[i][0] = c * b[4 * i] - s * b[4 * i + 1]; ncol[i][1] = s * b[4 * i] + c * b[4 * i + 1]; ncol[i][2] = b[4 * i + 2]; }
        float m[16];
        for (int col = 0; col < 3; ++col)
            for (int r = 0; r < 3; ++r) m[col * 4 + r] = sr * (w[col * 4 + 0] * ncol[0][r] + w[col * 4 + 1] * ncol[1][r] + w[col * 4 + 2] * ncol[2][r]);
        for (int col = 0; col < 3; ++col) m[col * 4 + 3] = w[col * 4 + 3];
        for (int r = 0; r < 3; ++r) m[12 + r] = seat[r] + sr * (w[12] * ncol[0][r] + w[13] * ncol[1][r] + w[14] * ncol[2][r]);
        m[15] = w[15];
        mod.prop_hide(body.rider_props[i], false);
        mod.prop_pose(body.rider_props[i], m);
    }
}

// Boarding diagnostics: every moby within 6 units of the hero (class, slot, hidden flag), logged once at the boarding shrink and again when the entry is requested,
// so a gadget that stays visible on Ratchet can be named from a player log (hide_hero_items covers the game's own item table only).
void log_mobys_near_hero(openrac::Mod& mod, const char* when) {
    const auto mem = mod.memory();
    const float h[3] = {mem.read<float>(kHeroBase + 0x80), mem.read<float>(kHeroBase + 0x84), mem.read<float>(kHeroBase + 0x88)};
    std::string t = std::string("ship boarding: mobys within 6 of the hero ") + when + ":";
    for (const openrac_moby& m : mod.moby_list()) {
        const float dx = m.position[0] - h[0], dy = m.position[1] - h[1], dz = m.position[2] - h[2];
        if (dx * dx + dy * dy + dz * dz < 36.0f) t += " [class " + std::to_string(m.oclass) + " slot " + std::to_string(m.slot) + " flags " + std::to_string(m.flags) + " state " + std::to_string(m.state) + " d " + std::to_string(dx).substr(0, 5) + "," + std::to_string(dy).substr(0, 5) + "," + std::to_string(dz).substr(0, 5) + "]";
    }
    mod.info(t);
}

// Hides (or shows) the mobys of the hero's items: the Clank backpack, the wrench, a held weapon. The game's own Giant Clank
// mode hides them the same way (enter_hero_vehicle_mode). Item slots are 0x50 apart from hero+0x1090; each has two mobys.
void hide_hero_items(openrac::Mod& mod, bool hide) {
    const auto mem = mod.memory();
    // Every object the game's own set_hero_item_moby_flag_bit0 / set_hero_moby_flag_bit0 flag (hero_mapped_animations.c:676, 750): Clank's antenna (a
    // moby of its own, items[3].unk0C = hero+0x118C), the hero's own moby copy (+0xA88), the object at +0x1620 and, in vehicle mode 1, at +0x1624.
    for (const std::uint32_t off : {0x118Cu, 0xA88u, 0x1620u, 0x1624u}) {
        const std::uint32_t ant = mem.read<std::uint32_t>(kHeroBase + off);
        if (!ant) continue;
        const int slot = mod.moby_slot_of(ant);
        if (gcmod::dev_env("GC_DEBUG_RIDER")) mod.info("hide extra " + std::to_string(off) + " slot " + std::to_string(slot));
        if (slot >= 0 && slot != body.hero_slot) mod.moby_hide(slot, hide);
    }
    for (int i = 0; i < 7; ++i) {
        for (int k = 0; k < 2; ++k) {
            const std::uint32_t ptr = mem.read<std::uint32_t>(kHeroBase + 0x1090 + i * 0x50 + k * 4);
            if (!ptr) continue;
            const int slot = mod.moby_slot_of(ptr);
            if (gcmod::dev_env("GC_DEBUG_RIDER")) mod.info("hide item " + std::to_string(i) + "." + std::to_string(k) + " slot " + std::to_string(slot) + " hide " + std::to_string(hide));
            if (slot >= 0) mod.moby_hide(slot, hide);
        }
    }
}

// ---- Does Giant Clank fit? ----------------------------------------------------------------------------------------------------
// The level's collision triangles inside his capsule (radius 3.75, 5.25 high, from his feet): a wall or ceiling there means the
// place is too narrow, and the mod turns him back into Ratchet (as the original game's Giant Clank never has to leave his levels).
float tri_dist_xy(const float p[2], const float a[2], const float b[2], const float c[2]) {
    auto sign = [](const float* p1, const float* p2, const float* p3) { return (p1[0] - p3[0]) * (p2[1] - p3[1]) - (p2[0] - p3[0]) * (p1[1] - p3[1]); };
    const float d1 = sign(p, a, b), d2 = sign(p, b, c), d3 = sign(p, c, a);
    if (!((d1 < 0 || d2 < 0 || d3 < 0) && (d1 > 0 || d2 > 0 || d3 > 0))) return 0.0f;   // inside
    auto seg = [&](const float* s, const float* e) {
        const float dx = e[0] - s[0], dy = e[1] - s[1];
        const float l2 = dx * dx + dy * dy;
        float u = l2 < 1e-8f ? 0.0f : ((p[0] - s[0]) * dx + (p[1] - s[1]) * dy) / l2;
        u = std::max(0.0f, std::min(1.0f, u));
        const float qx = s[0] + u * dx - p[0], qy = s[1] + u * dy - p[1];
        return std::sqrt(qx * qx + qy * qy);
    };
    return std::min(seg(a, b), std::min(seg(b, c), seg(c, a)));
}

bool giant_squeezed(openrac::Mod& mod, const float pos[3]) {
    constexpr float kRadius = 3.75f * 0.6f, kBottom = 1.6f, kTop = 5.2f;   // the game keeps walls about 3.7 away; closer than 2.25 means he is squeezed. Below 1.6 are curbs he steps over
    const float lo[3] = {pos[0] - kRadius, pos[1] - kRadius, pos[2] + kBottom};
    const float hi[3] = {pos[0] + kRadius, pos[1] + kRadius, pos[2] + kTop};
    static std::vector<openrac_collision_triangle> tris(512);
    if (!mod.has_collision()) return false;
    const int n = mod.api().collision_triangles(lo, hi, tris.data(), static_cast<int>(tris.size()));
    const float axis[2] = {pos[0], pos[1]};
    for (int i = 0; i < std::min(n, static_cast<int>(tris.size())); ++i) {
        const openrac_collision_triangle& t = tris[static_cast<std::size_t>(i)];
        if (std::fabs(t.normal[2]) > 0.65f) continue;   // floors, gentle slopes (the game's faces wind clockwise from above: a floor's normal reads DOWN) and ceilings (not tested) never squeeze
        if (t.moby >= 0) continue;                      // crates, platforms and doors move or break: not a wall of the place
        const float a[2] = {t.corners[0][0], t.corners[0][1]}, b[2] = {t.corners[1][0], t.corners[1][1]}, c[2] = {t.corners[2][0], t.corners[2][1]};
        if (tri_dist_xy(axis, a, b, c) < kRadius) {
            const float zmin = std::min(t.corners[0][2], std::min(t.corners[1][2], t.corners[2][2]));
            const float zmax = std::max(t.corners[0][2], std::max(t.corners[1][2], t.corners[2][2]));
            if (zmax > pos[2] + kBottom && zmin < pos[2] + kTop) {
                if (gcmod::dev_env("GC_DEBUG_FIT")) {
                    char b9[300];
                    std::snprintf(b9, sizeof b9, "squeeze: hero %.2f %.2f %.2f tri n %.2f %.2f %.2f type %u moby %d z %.2f..%.2f dist %.2f", pos[0], pos[1], pos[2], t.normal[0], t.normal[1], t.normal[2], t.type, t.moby, zmin, zmax, tri_dist_xy(axis, a, b, c));
                    mod.info(b9);
                }
                return true;
            }
        }
    }
    return false;
}

// ---- The ledge step ---------------------------------------------------------------------------------------------------------------
constexpr float kStepMax = 4.0f;   // 9 climbed whole Batalia buildings; keep each automatic rise below that scale.
constexpr float kStepRate = 0.25f;
constexpr float kStepClearance = 5.25f;
constexpr float kStepMinRise = 0.35f;
constexpr float kStepSearchStart = 3.0f;
constexpr float kStepSearchEnd = 6.25f;
constexpr float kStepSearchStride = 0.25f;
constexpr float kStepSupportHalfWidth = 0.25f;
constexpr float kStepRunout = 0.35f;
constexpr float kStepSupportDrop = 0.65f;

// The highest flat-topped floor in the requested height band under (x, y), or a negative number.
float step_top_at(openrac::Mod& mod, float x, float y, float feet, float min_rise = 0.9f, float max_rise = kStepMax) {
    static std::vector<openrac_collision_triangle> tris(512);
    const float lo[3] = {x - 0.3f, y - 0.3f, feet + min_rise - 0.4f};
    const float hi[3] = {x + 0.3f, y + 0.3f, feet + max_rise + 0.6f};
    const int n = mod.api().collision_triangles(lo, hi, tris.data(), static_cast<int>(tris.size()));
    if (n >= static_cast<int>(tris.size())) return -1.0f;   // a truncated source set is not enough to authorize a lift
    float best = -1.0f;
    const float at[2] = {x, y};
    for (int i = 0; i < std::min(n, static_cast<int>(tris.size())); ++i) {
        const openrac_collision_triangle& t = tris[static_cast<std::size_t>(i)];
        // Flat tops of the place only (not crates, platforms or slopes the game walks). Keep the
        // source face type: Novalis's primary ground ray passes flags 2, so bit 7 is excluded only
        // by queries that explicitly pass 0x80. The game's floor normals point DOWN.
        if (t.normal[2] > -0.9f || t.moby >= 0) continue;
        const float a[2] = {t.corners[0][0], t.corners[0][1]}, b[2] = {t.corners[1][0], t.corners[1][1]}, c[2] = {t.corners[2][0], t.corners[2][1]};
        if (tri_dist_xy(at, a, b, c) > 0.0f) continue;
        const float z = t.corners[0][2] - (t.normal[0] * (x - t.corners[0][0]) + t.normal[1] * (y - t.corners[0][1])) / t.normal[2];
        if (z - feet >= min_rise && z - feet <= max_rise && z > best) best = z;
    }
    return best;
}

bool ledge_ceiling_clear(openrac::Mod& mod, float x, float y, float low, float high) {
    constexpr float clearance = 2.25f;
    static std::vector<openrac_collision_triangle> tris(512);
    const float lo[3] = {x - clearance, y - clearance, low};
    const float hi[3] = {x + clearance, y + clearance, high};
    const int n = mod.api().collision_triangles(lo, hi, tris.data(), static_cast<int>(tris.size()));
    if (n >= static_cast<int>(tris.size())) return false;   // uncertain clearance fails closed
    const float at[2] = {x, y};
    for (int i = 0; i < std::min(n, static_cast<int>(tris.size())); ++i) {
        const auto& t = tris[static_cast<std::size_t>(i)];
        if (t.normal[2] < 0.65f || t.moby >= 0) continue;
        const float a[2] = {t.corners[0][0], t.corners[0][1]};
        const float b[2] = {t.corners[1][0], t.corners[1][1]};
        const float c[2] = {t.corners[2][0], t.corners[2][1]};
        if (tri_dist_xy(at, a, b, c) < clearance) return false;
    }
    return true;
}

struct LedgeClimb {
    int blocked = 0;
    bool rejected = false, active = false;
    float x = 0.0f, y = 0.0f, z = 0.0f, support_z = 0.0f, yaw = 0.0f;
    float top = 0.0f, distance = 0.0f, progress = 0.0f;
} g_ledge_climb;

bool ledge_route_clear(openrac::Mod& mod, const LedgeClimb& step, float dx, float dy, const char** rejected = nullptr) {
    auto reject = [&](const char* reason) {
        if (rejected) *rejected = reason;
        return false;
    };
    if (!ledge_ceiling_clear(mod, step.x, step.y, step.z + 3.0f, step.top + kStepClearance))
        return reject("blocked overhead at takeoff");
    const float end_x = step.x + dx * step.distance;
    const float end_y = step.y + dy * step.distance;
    // A narrow tread can carry the hero if its centre and modest footprint are supported.
    for (float offset : {-kStepSupportHalfWidth, 0.0f, kStepSupportHalfWidth}) {
        const float side_x = end_x - dy * offset;
        const float side_y = end_y + dx * offset;
        for (float along : {0.0f, kStepRunout}) {
            if (step_top_at(mod, side_x + dx * along, side_y + dy * along,
                            step.top, -0.25f, 0.25f) < 0.0f) return reject("unsupported landing footprint");
        }
    }
    const int samples = static_cast<int>(std::ceil((step.distance + kStepRunout) / kStepSearchStride));
    for (int i = 0; i <= samples; ++i) {
        const float d = (step.distance + kStepRunout) * static_cast<float>(i) / samples;
        const float at[3] = {step.x + dx * d, step.y + dy * d, step.top};
        const float min_rise = step.support_z - kStepSupportDrop - step.top;
        if (step_top_at(mod, at[0], at[1], step.top, min_rise, 0.25f) < 0.0f)
            return reject("unsupported edge on approach");
        if (giant_squeezed(mod, at)) return reject("blocked wall on approach");
        if (!ledge_ceiling_clear(mod, at[0], at[1], step.top + 0.7f, step.top + kStepClearance))
            return reject("blocked overhead on approach");
    }
    return true;
}

void giant_step_up(openrac::Mod& mod, bool pushing, float moved) {
    auto& step = g_ledge_climb;
    const auto mem = mod.memory();
    constexpr auto pos = 0x80u;
    constexpr auto velocity_z = 0xE8u;
    const float x = mem.read<float>(kHeroBase + pos);
    const float y = mem.read<float>(kHeroBase + pos + 4);
    const float feet = mem.read<float>(kHeroBase + pos + 8);
    const float yaw = mem.read<float>(kHeroBase + 0x98);
    if (step.active) {
        const float rise = step.top - step.z;
        step.progress = std::min(rise + step.distance, step.progress + kStepRate);
        const float d = std::max(0.0f, step.progress - rise);
        mem.write<float>(kHeroBase + pos, step.x + std::cos(step.yaw) * d);
        mem.write<float>(kHeroBase + pos + 4, step.y + std::sin(step.yaw) * d);
        mem.write<float>(kHeroBase + pos + 8, step.z + std::min(rise, step.progress));
        mem.write<float>(kHeroBase + velocity_z, 0.0f);
        if (step.progress >= rise + step.distance) {
            if (gcmod::dev_env("GC_DEBUG_STEP")) mod.info("ledge step: landed at " + std::to_string(step.top));
            step = LedgeClimb{};
        }
        return;
    }
    if (step.rejected) {
        if (pushing && std::hypot(x - step.x, y - step.y) < 0.75f &&
            std::cos(yaw - step.yaw) > 0.94f) return;
        step = LedgeClimb{};
    }
    const float gap = feet - mem.read<float>(kHeroBase + 0x2A8);
    if (!pushing || moved > 0.03f || mem.read<float>(kHeroBase + velocity_z) > 0.1f || !mod.has_collision()) {
        step.blocked = 0;
        return;
    }
    if (++step.blocked < 2) return;
    if ((gap > 0.6f || gap < -0.5f) && step_top_at(mod, x, y, feet, -0.4f, 0.4f) < 0.0f) return;
    step.x = x;
    step.y = y;
    step.z = feet;
    step.support_z = mem.read<float>(kHeroBase + 0x2A8);
    step.yaw = yaw;
    const float dx = std::cos(yaw), dy = std::sin(yaw);
    for (float d = kStepSearchStart; d <= kStepSearchEnd; d += kStepSearchStride) {
        const float top = step_top_at(mod, x + dx * d, y + dy * d, feet, kStepMinRise, kStepMax);
        if (top < 0.0f) continue;
        step.top = top;
        step.distance = d;
        const char* rejected = nullptr;
        if (!ledge_route_clear(mod, step, dx, dy, &rejected)) {
            if (gcmod::dev_env("GC_DEBUG_STEP")) {
                mod.info("ledge step: rejected d=" + std::to_string(d) + " rise=" +
                         std::to_string(top - feet) + " " + rejected);
            }
            continue;
        }
        step.active = true;
        if (gcmod::dev_env("GC_DEBUG_STEP"))
            mod.info("ledge step: accepted d=" + std::to_string(d) + " " +
                     std::to_string(feet) + " -> " + std::to_string(step.top));
        return;
    }
    step.rejected = true;
    if (gcmod::dev_env("GC_DEBUG_STEP"))
        mod.info("ledge step: no clear supported landing (max rise " + std::to_string(kStepMax) + ")");
}

// The camera: the game's own Giant Clank follow-camera preset (follow_cam_vehicle2_distance 12 and _height 15, level-0 data 0x161E6C and
// 0x161E70, and a focus about 9.4 above his feet, measured in his own mode). Its direction is the game's own camera_yaw (D_L00_00166ED8),
// the yaw the hero's left stick is turned by, so the right stick pans it and the stick moves him along what is on screen. The eye is pulled
// in to the first wall on the focus-to-eye line by the game's own coll_line against camera_collision_mask (follow_camera_springs), instant in
// and eased out. His mode would take the pull-in off; the mod runs the game's probe itself.
constexpr openrac::gaddr kCameraYaw = 0x166ED8u;            // D_L00_00166ED8: camera_yaw (level 0): the heading the camera looks along, the hero's stick turn adds to
constexpr float kPullMargin = 1.0f, kPullMinimum = 3.0f, kPullEase = 0.15f;   // the eye stops this far before a wall, never nearer than 3 to the focus; the way back out eases at this rate a frame

// The share (0..1) of the focus-to-eye segment that is clear of the level's walls, floors and ceilings (the static collision triangles the
// squeeze test reads; crates and other mobys that move are not walls). The segment is tested against each triangle (Moller-Trumbore, both faces).
float segment_clear_share(openrac::Mod& mod, const float focus[3], const float eye[3]) {
    static std::vector<openrac_collision_triangle> tris(256);
    if (!mod.has_collision()) return 1.0f;
    const float lo[3] = {std::min(focus[0], eye[0]) - 0.5f, std::min(focus[1], eye[1]) - 0.5f, std::min(focus[2], eye[2]) - 0.5f};
    const float hi[3] = {std::max(focus[0], eye[0]) + 0.5f, std::max(focus[1], eye[1]) + 0.5f, std::max(focus[2], eye[2]) + 0.5f};
    const int n = mod.api().collision_triangles(lo, hi, tris.data(), static_cast<int>(tris.size()));
    const float d[3] = {eye[0] - focus[0], eye[1] - focus[1], eye[2] - focus[2]};
    const float len = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    if (len < 1e-3f) return 1.0f;
    float best = 1.0f;
    for (int i = 0; i < std::min(n, static_cast<int>(tris.size())); ++i) {
        const openrac_collision_triangle& t = tris[static_cast<std::size_t>(i)];
        if (t.moby >= 0) continue;   // crates, platforms and doors move: not part of the place
        const float* a = t.corners[0];
        const float* b = t.corners[1];
        const float* c = t.corners[2];
        float e1[3], e2[3], p[3], s[3], q[3];
        for (int k = 0; k < 3; ++k) { e1[k] = b[k] - a[k]; e2[k] = c[k] - a[k]; }
        p[0] = d[1] * e2[2] - d[2] * e2[1]; p[1] = d[2] * e2[0] - d[0] * e2[2]; p[2] = d[0] * e2[1] - d[1] * e2[0];
        const float det = e1[0] * p[0] + e1[1] * p[1] + e1[2] * p[2];
        if (std::fabs(det) < 1e-9f) continue;
        const float inv = 1.0f / det;
        for (int k = 0; k < 3; ++k) s[k] = focus[k] - a[k];
        const float u = (s[0] * p[0] + s[1] * p[1] + s[2] * p[2]) * inv;
        if (u < 0.0f || u > 1.0f) continue;
        q[0] = s[1] * e1[2] - s[2] * e1[1]; q[1] = s[2] * e1[0] - s[0] * e1[2]; q[2] = s[0] * e1[1] - s[1] * e1[0];
        const float v = (d[0] * q[0] + d[1] * q[1] + d[2] * q[2]) * inv;
        if (v < 0.0f || u + v > 1.0f) continue;
        const float w = (e2[0] * q[0] + e2[1] * q[1] + e2[2] * q[2]) * inv;   // the hit's place along the segment, 0..1
        if (w >= 0.0f && w <= 1.0f && w < best) best = w;
    }
    return std::max(std::min(1.0f, best - kPullMargin / len), std::min(1.0f, kPullMinimum / len));
}

openrac_camera g_cam_set{};   // the camera the mod set this tick (the HUD sprites are placed in front of it)
bool g_cam_set_valid = false;

void giant_camera(openrac::Mod& mod, const openrac_pose& hp, bool on) {
    g_cam_set_valid = false;
    static bool was_on = false;
    static float cur_d = 8.0f, cur_h = 4.0f, cur_a = 1.5f, cur_pull = 1.0f;
    if (!on) { if (was_on) mod.api().camera_set(mod.handle(), nullptr); was_on = false; return; }
    openrac_camera cv{};
    cv.size = sizeof cv;
    if (mod.api().camera_view(&cv) != OPENRAC_HOOK_OK) return;
    float v[3] = {cv.eye[0] - hp.position[0], cv.eye[1] - hp.position[1], 0.0f};
    const float vl = std::sqrt(v[0] * v[0] + v[1] * v[1]);
    if (!was_on) { cur_d = vl; cur_h = cv.eye[2] - hp.position[2]; cur_a = 1.5f; cur_pull = 1.0f; was_on = true; }
    constexpr float kDistance = 12.0f, kHeight = 15.0f, kAim = 9.4f, kEase = 0.012f;
    cur_d += (kDistance - cur_d) * kEase;
    cur_h += (kHeight - cur_h) * kEase;
    cur_a += (kAim - cur_a) * kEase;
    // The camera's direction: the game's camera_yaw (the eye is on the far side of the focus from the yaw; cam_coll and the pan agree with it)
    const float yaw = mod.memory().read<float>(mod.relocate_level(0, kCameraYaw));
    if (std::isfinite(yaw)) { v[0] = -std::cos(yaw); v[1] = -std::sin(yaw); }
    else if (vl < 1e-3f) { v[0] = 1.0f; v[1] = 0.0f; } else { v[0] /= vl; v[1] /= vl; }
    if (const char* ac = gcmod::dev_env("GC_DEBUG_ATKCAM")) {   // developers: a camera at this angle from his facing (radians; 0 = in front of him, 3.14 = behind), 16 units away, to see the attack effects
        const float ang = hp.rotation[2] + static_cast<float>(std::atof(ac));
        v[0] = std::cos(ang); v[1] = std::sin(ang); cur_d = 16.0f; cur_h = 6.0f; cur_a = 5.0f;
    }
    openrac_camera nc{};
    nc.size = sizeof nc;
    nc.eye[0] = hp.position[0] + v[0] * cur_d;
    nc.eye[1] = hp.position[1] + v[1] * cur_d;
    nc.eye[2] = hp.position[2] + cur_h;
    {   // the wall pull-in: instant in to the first wall on the focus-to-eye line, eased back out
        const float focus[3] = {hp.position[0], hp.position[1], hp.position[2] + cur_a};
        if (gcmod::dev_env("GC_DEBUG_PULLDOWN")) nc.eye[2] = hp.position[2] - 6.0f;   // developers: an eye below the feet, so the probe must hit the floor (checks the hit point and the share)
        const float share = segment_clear_share(mod, focus, nc.eye);
        if (share < cur_pull) cur_pull = share; else cur_pull += (share - cur_pull) * kPullEase;
        if (gcmod::dev_env("GC_DEBUG_CAMLOG") && (share < 1.0f || cur_pull < 1.0f)) {   // CAMPULL (dev): the wall share this tick and the eased share the eye uses
            static int pl = 0;
            if (++pl % 5 == 0) {
                char bp[200];
                std::snprintf(bp, sizeof bp, "CAMPULL t%d share %.3f pull %.3f focus %.2f %.2f %.2f eye-full %.2f %.2f %.2f yaw %.4f", pl, share, cur_pull, focus[0], focus[1], focus[2], nc.eye[0], nc.eye[1], nc.eye[2], yaw);
                mod.info(bp);
            }
        }
        if (!gcmod::dev_env("GC_DEBUG_NOPULL")) for (int i = 0; i < 3; ++i) nc.eye[i] = focus[i] + (nc.eye[i] - focus[i]) * cur_pull;
    }
    float f[3] = {hp.position[0] - nc.eye[0], hp.position[1] - nc.eye[1], hp.position[2] + cur_a - nc.eye[2]};
    const float fl = std::sqrt(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]);
    if (fl < 1e-3f) return;
    for (float& x : f) x /= fl;
    float l[3] = {-f[1], f[0], 0.0f};
    const float ll = std::sqrt(l[0] * l[0] + l[1] * l[1]);
    if (ll < 1e-3f) return;
    l[0] /= ll; l[1] /= ll;
    const float u[3] = {f[1] * l[2] - f[2] * l[1], f[2] * l[0] - f[0] * l[2], f[0] * l[1] - f[1] * l[0]};
    std::memcpy(nc.forward, f, sizeof f); std::memcpy(nc.left, l, sizeof l); std::memcpy(nc.up, u, sizeof u);
    if (gcmod::dev_env("GC_DEBUG_PAN")) {   // developers: turn the camera about the up axis every tick, as a stick pan does, to see whether the HUD sprites keep up
        static int pt = 0;
        const float a = 0.015f * static_cast<float>(++pt), ca = std::cos(a), sa = std::sin(a);
        for (float* v : {nc.forward, nc.left}) { const float x = v[0], y = v[1]; v[0] = ca * x - sa * y; v[1] = sa * x + ca * y; }
        for (int i = 0; i < 3; ++i) nc.eye[i] = hp.position[i] + (nc.eye[i] - hp.position[i]);
        const float ex = nc.eye[0] - hp.position[0], ey = nc.eye[1] - hp.position[1];
        nc.eye[0] = hp.position[0] + ca * ex - sa * ey; nc.eye[1] = hp.position[1] + sa * ex + ca * ey;
        for (float* v : {nc.up}) { const float x = v[0], y = v[1]; v[0] = ca * x - sa * y; v[1] = sa * x + ca * y; }
    }
    if (gcmod::dev_env("GC_DEBUG_CAMLOG")) {   // developers: per tick, the game's view (before the set), the set eye, the hero, the raw pad sticks (bytes 2..7)
        static int clk = 0;
        if (++clk % 10 == 0) {
            char b[400];
            std::snprintf(b, sizeof b, "CAMLOG t%d hero %.2f %.2f %.2f view eye %.2f %.2f %.2f fwd %.4f %.4f %.4f set eye %.2f %.2f %.2f fwd %.4f %.4f %.4f d %.2f pad %02X %02X %02X %02X %02X %02X",
                          clk, hp.position[0], hp.position[1], hp.position[2], cv.eye[0], cv.eye[1], cv.eye[2], cv.forward[0], cv.forward[1], cv.forward[2],
                          nc.eye[0], nc.eye[1], nc.eye[2], nc.forward[0], nc.forward[1], nc.forward[2], cur_d,
                          g_dbg_stick[0], g_dbg_stick[1], g_dbg_stick[2], g_dbg_stick[3], g_dbg_stick[4], g_dbg_stick[5]);
            mod.info(b);
            const auto gm = mod.memory();   // CAMST (dev): the game's follow-camera state, p = *(*(g_current_follow_cam) + 0x70) (follow_camera.c follow_camera_springs)
            const std::uint32_t fc = gm.read<std::uint32_t>(mod.relocate_level(0, 0x166F00u));
            const std::uint32_t p = fc ? gm.read<std::uint32_t>(fc + 0x70u) : 0u;
            if (p) {
                auto fl = [&](std::uint32_t o) { return gm.read<float>(p + o); };
                char b3[400];
                std::snprintf(b3, sizeof b3, "CAMST t%d p %08X focus80 %.2f %.2f %.2f off A0 %.3f %.3f %.3f q90 %.2f %.2f %.2f q40 %.3f %.3f %.3f q50 %.3f %.3f %.3f f160 %.3f hero %.2f %.2f",
                              clk, p, fl(0x80), fl(0x84), fl(0x88), fl(0xA0), fl(0xA4), fl(0xA8), fl(0x90), fl(0x94), fl(0x98), fl(0x40), fl(0x44), fl(0x48), fl(0x50), fl(0x54), fl(0x58), fl(0x160),
                              hp.position[0], hp.position[1]);
                mod.info(b3);
                // CAMYAW (dev): the game's camera_yaw (D_L00_00166ED8, read by the hero's stick turn), the camera object's basis (fc+0, fc+4) and the eye's place
                // on the follow circle (p+0, p+4) from the hero, as angles; the pan moves all of them
                const float cy = gm.read<float>(mod.relocate_level(0, 0x166ED8u));
                const float c0 = gm.read<float>(fc + 0x0u), c4 = gm.read<float>(fc + 0x4u);
                const float ex = gm.read<float>(p + 0x0u) - hp.position[0], ey = gm.read<float>(p + 0x4u) - hp.position[1];
                char b4[200];
                std::snprintf(b4, sizeof b4, "CAMYAW t%d camera_yaw %.4f basis %.4f eyeang %.4f hero yaw %.4f pad %02X mask %d", clk, cy, std::atan2(c4, c0), std::atan2(ey, ex), hp.rotation[2], g_dbg_stick[0],
                              gm.read<std::int32_t>(mod.relocate_level(0, 0x15F058u)));
                mod.info(b4);
            }
            if (p && gcmod::dev_env("GC_DEBUG_CAMDIFF")) {   // CAMDIFF (dev): the words of the follow state (0..0x3FC) and of the camera object (fc, 0..0xFC) that changed since the last log
                static std::vector<std::uint32_t> prev_p, prev_c;
                static std::uint32_t prev_fc = 0;
                if (fc != prev_fc) { prev_p.clear(); prev_c.clear(); prev_fc = fc; }
                auto scan = [&](const char* tag, std::uint32_t base, std::uint32_t len, std::vector<std::uint32_t>& prev) {
                    if (prev.size() != len / 4) prev.assign(len / 4, 0xFFFFFFFFu);
                    std::string line = std::string("CAMDIFF ") + tag + " t" + std::to_string(clk);
                    int n = 0;
                    for (std::uint32_t i = 0; i < len / 4; ++i) {
                        const std::uint32_t w = gm.read<std::uint32_t>(base + 4u * i);
                        if (w == prev[i]) continue;
                        prev[i] = w;
                        float f;
                        std::memcpy(&f, &w, 4);
                        char e[64];
                        std::snprintf(e, sizeof e, " %03X=%.4f", 4u * i, f);
                        line += e;
                        if (++n == 40) break;
                    }
                    if (n) mod.info(line);
                };
                scan("p", p, 0x400, prev_p);
                scan("c", fc, 0x100, prev_c);
            }
        }
    }
    mod.api().camera_set(mod.handle(), &nc);
    g_cam_set = nc;
    g_cam_set_valid = true;
}

// ---- What enemies can hit ------------------------------------------------------------------------------------------------------------------
// Enemy attacks are spheres posted with MobySphereHitDirectional; the port tests them against the victim moby's collision blob (moby+0x94): the
// primitives with mask bit 1 (the enemies' queries). A cylinder primitive: height at +4, the centre of its BASE at +0x10..+0x18, radius at +0x1C,
// all in packed units (1024 to a model unit, times the moby's scale). Ratchet's own blob (radius 0.4, base 0.2, top 0.8 at his scale) times 0.75 sits
// above the floor (base 1.03) and is thin, so melee blows aimed at Giant Clank's feet pass under it. While he is Giant Clank the enemies' primitive is
// his body: from the feet up to his full height, and as wide as his capsule (research/findings/21-map-damage.md, option B2).
struct BlobPatch {
    bool on = false;
    std::uint32_t moby = 0, blob = 0;
    float was[3] = {0, 0, 0};   // height, base z, radius
    float now[3] = {0, 0, 0};
} g_blob;

void blob_patch(openrac::Mod& mod, bool want) {
    const auto mem = mod.memory();
    const std::uint32_t moby = mem.read<std::uint32_t>(kHeroBase + 0x2080);
    if (want) {
        if (!moby || mod.moby_slot_of(moby) < 0) return;
        const std::uint32_t blob = mem.read<std::uint32_t>(moby + 0x94);
        if (!blob) return;
        const std::uint32_t prim = blob + 0x10 + 0x20;   // the second primitive: mask 2, the enemies' queries
        if (mem.read<std::int8_t>(prim) != 3 || (mem.read<std::uint16_t>(prim + 2) & 0x7FFF) != 0x2) return;   // not the layout expected: leave it alone
        const float s = mem.read<float>(moby + 0x2C);
        if (s <= 0.01f) return;
        const char* bm = gcmod::dev_env("GC_BLOBMODE");   // developers: 1 = the class-419 numbers as the game stores them, 2 = leave Ratchet's own blob (scale only)
        const int bmode = bm ? std::atoi(bm) : 2;   // the default leaves the game's own: update_hero_moby (hero_idle_and_animation.c:1962-1986) rewrites primitives 0 and 1 every tick from the capsule fields the mod sets (base 3.8, 1.45 high, radius 3.75 for primitive 1: the native Giant Clank volume)
        if (bmode == 2) return;
        const float body_h = 9.0f, body_r = 3.75f;   // world units: Giant Clank's height and his capsule's radius
        if (!g_blob.on) {
            g_blob.moby = moby; g_blob.blob = blob;
            g_blob.was[0] = mem.read<float>(prim + 4); g_blob.was[1] = mem.read<float>(prim + 0x18); g_blob.was[2] = mem.read<float>(prim + 0x1C);
            g_blob.on = true;
            if (gcmod::dev_env("GC_DEBUG_BLOB")) mod.info("blob prim 1 was: height " + std::to_string(g_blob.was[0]) + " base z " + std::to_string(g_blob.was[1]) + " radius " + std::to_string(g_blob.was[2]) + " scale " + std::to_string(s));
        }
        g_blob.now[0] = body_h / s * 1024.0f; g_blob.now[1] = 0.0f; g_blob.now[2] = body_r / s * 1024.0f;
        if (bmode != 0) { g_blob.now[0] = 10922.667f * 0.75f / s; g_blob.now[1] = 9557.333f * 0.75f / s; g_blob.now[2] = 4096.0f * 0.75f / s; }   // class 419's primitive 1 as the game stores it (base z 7, 8 high, radius 3 at scale 0.75), the default: the feet stay free, so melee enemies reach the origin their bite is measured from. GC_BLOBMODE=0: the old full-height cylinder
        mem.write<float>(prim + 4, g_blob.now[0]); mem.write<float>(prim + 0x18, g_blob.now[1]); mem.write<float>(prim + 0x1C, g_blob.now[2]);
    } else if (g_blob.on) {
        g_blob.on = false;
        if (moby != g_blob.moby || mem.read<std::uint32_t>(moby + 0x94) != g_blob.blob) return;   // another level's memory: nothing of ours left to put back
        const std::uint32_t prim = g_blob.blob + 0x10 + 0x20;
        mem.write<float>(prim + 4, g_blob.was[0]); mem.write<float>(prim + 0x18, g_blob.was[1]); mem.write<float>(prim + 0x1C, g_blob.was[2]);
    }
}

// The native movement solver eases the current capsule values toward its targets.
// Restore its pre-transform state before Ratchet moves so he does not inherit that long transition.
constexpr openrac::gaddr kCapsuleFields[] = {0x220, 0x224, 0x228, 0x22C, 0x234, 0x238};
// Findings/120: the game steps a hero over a ground rise only while the capsule's lower sphere clears it (centre capsule_bottom, radius capsule_radius:
// clearance = bottom - radius; Ratchet 0.25, the native Giant Clank 0.7). With the sphere's centre at the top (5.2 against 5.25) the clearance is 1.5, about
// Ratchet's ratio of clearance to height scaled to his size, and the capsule's top (9.0), radius and the enemy hit volume (they use the top) are unchanged.
float kGiantCapsule[] = {5.25f, 5.2f, 5.25f, 5.2f, 3.75f};
struct CapsuleState {
    bool owned = false;
    std::uint32_t loads = 0;
    openrac::gaddr hero_moby = 0;
    float original[6] = {};
} g_capsule;

void restore_ratchet_capsule(openrac::Mod& mod) {
    if (!g_capsule.owned) return;
    g_capsule.owned = false;
    const auto mem = mod.memory();
    if (mod.play_status().loads != g_capsule.loads ||
        mem.read<openrac::gaddr>(kHeroBase + 0x2080) != g_capsule.hero_moby) return;
    const bool restore_radius = mem.read<float>(kHeroBase + 0x234) == kGiantCapsule[4];
    for (unsigned i = 0; i < 5; ++i) {
        const auto field = kHeroBase + kCapsuleFields[i];
        if (mem.read<float>(field) == kGiantCapsule[i]) mem.write<float>(field, g_capsule.original[i]);
    }
    // +0x238 is the native spring's radius velocity, which was driven by the enlarged radius.
    if (restore_radius) mem.write<float>(kHeroBase + 0x238, g_capsule.original[5]);
}

// ---- Seeing the world from Giant Clank's camera -------------------------------------------------------------------------------------
// The renderer hides a moby once its view depth (from the CAMERA) passes its draw distance (moby+0x32, capped at 500) and fades it over the last 16
// units; ordinary mobys carry 0x40..0xFF, so the camera's 12..19 units pull-back pushes them past it (the real Giant Clank levels tune their data).
// While he is Giant Clank every moby's draw distance is raised to the cap; the originals are put back afterwards (spawners rewrite them, so
// it is applied each tick).
constexpr std::uint16_t kDrawDistWanted = 0x1F4;
struct DrawDist { std::int32_t oclass, key; std::uint16_t draw = kDrawDistWanted, zone = 0x7F80; };
std::unordered_map<int, DrawDist> g_draw_dist;

void draw_distance_tick(openrac::Mod& mod, bool on) {
    const auto mem = mod.memory();
    const std::uint32_t base = mem.read<std::uint32_t>(kHeroBase + 0x2080);   // the hero's moby is slot 0: the others follow 0x100 apart
    const auto loads = mod.play_status().loads;
    static std::uint32_t saved_loads = ~0u;
    static std::uint32_t saved_base = 0;
    if (loads != saved_loads || base != saved_base || !base || mod.moby_slot_of(base) != 0) {
        g_draw_dist.clear();
        saved_loads = loads;
        saved_base = base;
    }
    if (!base || mod.moby_slot_of(base) != 0) return;
    const std::vector<openrac_moby> mobys = mod.moby_list();
    if (on) {
        for (const openrac_moby& m : mobys) {
            if (m.slot <= 0) continue;
            const std::uint32_t a = base + static_cast<std::uint32_t>(m.slot) * 0x100u;
            if (mod.moby_slot_of(a) != m.slot) continue;
            const std::uint16_t dd = mem.read<std::uint16_t>(a + 0x32);
            if (dd == 0) continue;   // blockers drawn never on purpose
            const std::uint16_t zone = mem.read<std::uint16_t>(a + 0x36);
            if (dd >= kDrawDistWanted && zone == 0x7F80) continue;
            auto& saved = g_draw_dist.try_emplace(m.slot, DrawDist{m.oclass, m.key}).first->second;
            if (saved.oclass != m.oclass || saved.key != m.key) saved = DrawDist{m.oclass, m.key};
            if (dd < kDrawDistWanted) {
                saved.draw = dd;
                mem.write<std::uint16_t>(a + 0x32, kDrawDistWanted);
            }
            // The distant camera can have no PVS cell. 0x7F80 keeps the moby visible there.
            if (zone != 0x7F80) {
                saved.zone = zone;
                mem.write<std::uint16_t>(a + 0x36, 0x7F80);
            }
        }
    } else if (!g_draw_dist.empty()) {   // back to Ratchet: what the level had, for the mobys still there
        for (const openrac_moby& m : mobys) {
            auto it = g_draw_dist.find(m.slot);
            if (it == g_draw_dist.end() || it->second.oclass != m.oclass || it->second.key != m.key) continue;
            const std::uint32_t a = base + static_cast<std::uint32_t>(m.slot) * 0x100u;
            if (mod.moby_slot_of(a) != m.slot) continue;
            if (it->second.draw != kDrawDistWanted && mem.read<std::uint16_t>(a + 0x32) == kDrawDistWanted)
                mem.write<std::uint16_t>(a + 0x32, it->second.draw);
            if (it->second.zone != 0x7F80 && mem.read<std::uint16_t>(a + 0x36) == 0x7F80)
                mem.write<std::uint16_t>(a + 0x36, it->second.zone);
        }
        g_draw_dist.clear();
    }
}

// ---- The transformation, as the game plays it (scene 8 in, 9 out) -----------------------------------------------------------------------------
// The scene's own camera path, Giant Clank's own unfolding pose and Clank (class 10) are replayed from the player's disc data around the hero's
// place; Ratchet and his props are hidden while it plays, and the pad is dead. The SDK's camera has no field of view: the scene's 45 degrees
// against the game's about 51 are matched by moving the eye in a little.
struct SceneState {
    bool active = false;
    bool to_giant = true;
    int kind = 0;   // the scene shown: 8, 9 or 6
    std::uint32_t loads = ~0u;
    bool fall_at_start = false;   // the game's fall-fade flag (hero +0x20B1) was already on when the scene began (a river keeps it on while he lives)
    std::vector<int> clank_props;
} g_ss;

std::uint32_t g_board_after_shrink = ~0u;
std::uint32_t g_boarded_loads = ~0u;   // the load whose native ship entry was requested: the HUD key stays released from then on
float g_ship_board_position[3] = {};

bool boarding_prompt(openrac::Mod& mod) {
    const auto mem = mod.memory();
    // update_moby_proximity_interaction requests the ship message (PAL 0x53E9, NTSC-U 0x53E4) as owner 2.
    return mem.read<std::int32_t>(mod.relocate(gcmod::D.help_owner)) == 2 &&
           mem.read<std::int32_t>(mod.relocate(gcmod::D.help_message)) == gcmod::D.msg_ship;
}

void scene_hide_props(openrac::Mod& mod) {
    for (int id : g_ss.clank_props) if (id >= 0) mod.prop_hide(id, true);
}

// UpdateViewContext's block per level (gcmod::D.view_context; port/game/rac1/game_state.cpp kRac1PalLevels / kRac1NtscLevels): +0xB0 the tangent of half the horizontal field of view, +0xB4 the vertical one.
float g_fov_saved[2] = {0.0f, 0.0f};
bool g_fov_set = false;

void scene_fov(openrac::Mod& mod, float tan_x) {   // the scene's field of view for this tick (the game restores its own at the scene's end; so does the mod)
    const int lv = mod.play_status().level;
    if (lv < 0 || lv > 18) return;
    const auto mem = mod.memory();
    const std::uint32_t a = gcmod::D.view_context[lv];
    if (!g_fov_set) { g_fov_saved[0] = mem.read<float>(a + 0xB0); g_fov_saved[1] = mem.read<float>(a + 0xB4); g_fov_set = g_fov_saved[0] > 0.05f; }
    if (!g_fov_set) return;
    mem.write<float>(a + 0xB0, tan_x);
    mem.write<float>(a + 0xB4, tan_x * (g_fov_saved[1] / g_fov_saved[0]));   // the vertical tangent keeps the game's ratio (0.4882 / 0.6299 in play)
}

void scene_fov_restore(openrac::Mod& mod) {
    if (!g_fov_set) return;
    g_fov_set = false;
    const int lv = mod.play_status().level;
    if (lv < 0 || lv > 18 || mod.play_status().loads != g_ss.loads) return;
    const auto mem = mod.memory();
    mem.write<float>(gcmod::D.view_context[lv] + 0xB0, g_fov_saved[0]);
    mem.write<float>(gcmod::D.view_context[lv] + 0xB4, g_fov_saved[1]);
}

// Developers (A/B of the mapping, GC_DEV builds only; none is set in a shipped build, so the shipped mapping is unchanged):
//   GC_DEBUG_SCENEYAW=<yaw>  subtracts that yaw from the hero's yaw (the game's scene is in world coordinates and the pad turns Ratchet to -5.70965)
//   GC_DEBUG_SCENEFREEZE=1   keeps the anchor at the feet of the scene's first tick (the game's Ratchet rises 0.5 during the scene; the scene does not)
//   GC_DEBUG_SCENEPAD=1      both, and the anchor is the scene's own Giant Clank track point above the pad's feet (A0 - F0 = 0.4524 in z)
constexpr float kPadFeet[3] = {130.5088f, 222.4155f, 25.5325f};   // the hero's feet at the pad after set_race_camera (native, scene 8 start)
constexpr float kPadTrack[3] = {130.515564f, 222.413452f, 25.984737f};   // the scene's Giant Clank track at tick 0 (scene8_class419_track.csv)
constexpr float kPadYaw = -5.70965f;                                    // the hero's yaw at the pad (native NHM, set_race_camera)
float g_anchor[3] = {0.0f, 0.0f, 0.0f};
bool g_anchor_set = false;
void scene_hero_inputs(float feet[3], float& yaw, bool begin) {
    if (begin) g_anchor_set = false;
    const bool pad = gcmod::dev_env("GC_DEBUG_SCENEPAD") != nullptr;
    {   // the scene's anchor stays where the hero stood when it began: the game's own scene does not follow the hero (whose feet settle by ~0.5 in its first frames)
        if (!g_anchor_set) {
            std::memcpy(g_anchor, feet, sizeof g_anchor);
            if (pad) for (int i = 0; i < 3; ++i) g_anchor[i] += kPadTrack[i] - kPadFeet[i];
            g_anchor_set = true;
        }
        std::memcpy(feet, g_anchor, sizeof g_anchor);
    }
    if (pad) yaw -= kPadYaw;
    if (const char* sy = gcmod::dev_env("GC_DEBUG_SCENEYAW")) yaw -= static_cast<float>(std::atof(sy));
}


void reset_giant_animation() {
    body.action_clip = -1;
    body.action_ticks = 0;
    body.clip = 0;
    body.anim_time = 0.0f;
    body.prev_anim_key = -1.0f;
    body.blast_from_clip = 0;
    body.blast_from_time = 0.0f;
}

void reset_giant_action(openrac::Mod& mod) {
    // An interrupted attack never sends the animation command that ends its held clip.
    gcmod::combat_reset(mod);
    reset_giant_animation();
}

bool start_transform(openrac::Mod& mod, bool to_giant) {
    if (!assets.scene_ready || !assets.ready || g_ss.active || gcmod::dev_env("GC_DEBUG_NOSCENE")) return false;
    const int lv = mod.play_status().level;
    const int kind = to_giant ? ((lv == 18 && assets.scene.has_scene(6)) ? 6 : 8) : 9;
    if (!assets.scene.has_scene(kind)) return false;
    const auto mem = mod.memory();
    const float feet[3] = {mem.read<float>(kHeroBase + 0x80), mem.read<float>(kHeroBase + 0x84), mem.read<float>(kHeroBase + 0x88)};
    float f0[3] = {feet[0], feet[1], feet[2]}, y0 = mem.read<float>(kHeroBase + 0x98);
    scene_hero_inputs(f0, y0, true);
    if (!assets.scene.begin(kind, f0, y0)) return false;
    g_ss.active = true;
    g_ss.to_giant = to_giant;
    g_ss.kind = kind;
    g_ss.loads = mod.play_status().loads;
    g_ss.fall_at_start = mem.read<std::uint8_t>(kHeroBase + 0x20B1) != 0;
    // PAL g_game_language; the NTSC-U disc has one language (English = 1) and its variable is elsewhere, so it is not read there
    const int language = mod.version() == "pal" ? mem.read<std::int32_t>(mod.relocate(gcmod::D.language)) : 1;
    gcmod::sounds_transform_play(mod, assets.data.string(), assets.plugin_dir.string(),
                                assets.scene.speech_sector(kind, language));
    reset_giant_action(mod);
    gcmod::fx_release_props(mod);   // the scene needs up to 126 props (Giant Clank's and Clank's parts): the effects' and the rider's go back to the port's shared 256 and are made again when needed
    for (int id : body.rider_props) if (id >= 0) mod.prop_remove(id);
    body.rider_props.clear();
    mod.info(std::string("transformation scene ") + std::to_string(kind) + " starts");
    gcmod::lag::event("transformation scene " + std::to_string(kind) + " starts");   // LAGFIX (research/findings/52)
    return true;
}

// The game's OWN Giant Clank is on (Quartu's and Veldin II's sections: Hero.vehicle_mode == 2 while the mod's Giant Clank is not): the mod stays out of it, the sections are the game's
// as they are. The mod's own Giant Clank sets vehicle_mode 2 too (enter_hero_vehicle_mode), so it and its scenes are told apart by g.giant and g_ss.
bool native_giant_active(openrac::Mod& mod) {
    return !g.giant && !g_ss.active && mod.memory().read<std::uint8_t>(kHeroBase + 0x20A4) == 2;
}

// Native Quartu / Veldin II Giant Clank entered (enter_hero_vehicle_mode sets +0x20A4 = 2 and swaps g_hero.moby
// to class 0x1A3, electric_water.c:1374). If mod Giant Clank or its transform scene was active, yield immediately
// WITHOUT writing +0x20A4 = 0, hero + 0x2C, or restoring Ratchet's capsule onto native Giant Clank.
void disarm_for_native_giant(openrac::Mod& mod) {
    const auto mem = mod.memory();
    // The game's own Giant Clank swaps the hero's moby to class MOBY_CLASS_GIANT_CLANK (0x1A3); the mod's Giant Clank keeps Ratchet's (hidden) moby, so that class is what tells the two
    // apart (the mod's own Giant Clank has vehicle_mode 2 too, between its hero updates). The mod's own scenes are left alone.
    constexpr std::uint16_t kClassGiantClank = 0x1A3;
    const std::uint32_t hm = mem.read<std::uint32_t>(kHeroBase + 0x2080);
    if (!g.giant || g_ss.active || hm == 0 || mem.read<std::uint8_t>(kHeroBase + 0x20A4) != 2 || mem.read<std::uint16_t>(hm + 0xA6) != kClassGiantClank) return;
    mod.api().camera_set(mod.handle(), nullptr);
    g_cam_set_valid = false;
    draw_distance_tick(mod, false);
    blob_patch(mod, false);
    for (int id : body.props) if (id >= 0) mod.prop_hide(id, true);
    skinned::hide(mod, skinned::s.giant_play, true);
    for (int id : body.rider_props) if (id >= 0) mod.prop_hide(id, true);
    body.grow = 0.0f;
    g.giant = false;
    g_dying = false;
    g_death_fired = false;
    g_vendor_open_req = false;
    g_squeeze = 0;
    reset_giant_action(mod);
    gcmod::hud_icons_suspend(mod, "native Giant Clank active");
    if (body.hidden_hero) { hide_hero_items(mod, false); body.hidden_hero = false; }
    if (g_hero_hidden_by_mod && body.hero_slot >= 0) mod.moby_hide(body.hero_slot, false);
    g_hero_hidden_by_mod = false;
    if (g_speed_applied) { mem.write<float>(kHeroBase + kSpeedScaleField, g_saved_speed_scale); g_speed_applied = false; }
    if (g_mechanics_off) { mem.write<std::int16_t>(kHeroBase + 0x22D8, 0); mem.write<std::int16_t>(kHeroBase + 0x1B0, 0); g_mechanics_off = false; }
    g_capsule.owned = false;
    mod.info("native Giant Clank entered: mod Giant Clank disarmed");
}

int fire_clank_weapon(void* user, std::uint32_t item) {
    auto& mod = *static_cast<openrac::Mod*>(user);
    if (item != gcmod::kItemGiantClank || !gcmod::W.owned || g.giant || g_ss.active || g_dying || native_giant_active(mod)) {
        mod.info("weapon fire refused: item " + std::to_string(item) + " owned " + std::to_string(gcmod::W.owned) + " giant " + std::to_string(g.giant) +
                 " scene " + std::to_string(g_ss.active) + " dying " + std::to_string(g_dying));
        return 0;
    }
    openrac_pose pose{};
    pose.size = sizeof pose;
    if (mod.hero_pose(pose) && giant_squeezed(mod, pose.position)) {
        mod.info("weapon fire refused: not enough room at " + std::to_string(pose.position[0]) + "," + std::to_string(pose.position[1]) + "," + std::to_string(pose.position[2]));
        say("Not enough room for Giant Clank");
        return 0;
    }
    if (!gcmod::spend_charge(mod)) {
        mod.info("weapon fire refused: no charge");
        say("No Giant Clank charge: buy one at a vendor");
        return 0;
    }
    if (!start_transform(mod, true)) {
        g.giant = true;
        g_squeeze = 0;
        reset_giant_action(mod);
        g_gc_hp = kGiantHp;
        g_dying = false;
        g_death_fired = false;
        mod.memory().write<std::int32_t>(kHeroBase + 0x1630, 200);
        mod.info("transform: Giant Clank on");
    }
    g.combo_latched = true;
    g.hold_ticks = 0;
    return 1;
}

// ---- Developers: the game's own Quartu scene against the mod's (GC_DEV builds only) ---------------------------------------------------------------
// GC_DEBUG_NATIVESCENE=8|9 plays the game's own scene 8 (in) or 9 (out); GC_DEBUG_MODSCENE=8|9 plays the mod's. Both start at frame GC_SCENE_T0
// (default 1600, in play) from the same state: set_race_camera puts Ratchet where the pad puts him (the placement's spot and yaw, electric_water.c:1369).
// Native (the game's chain, electric_water.c:1370-1376 and 1339-1348): scene 8 = the placement shown, enter(2, 0x5A, gc), start_scene(8);
// scene 9 = enter, the exit's hide, restore_saved_hero_moby_and_clear_vehicle_mode, MobySetAnimation, start_scene(9). The mod does nothing else then.
// Mod: start_transform, as the mod's combo would start it. Logs: NS / NCAM / NA / NH / NHM / NI per frame (native), MT per tick (mod).
namespace nscene {
constexpr std::uint32_t kCutscene = 0x0016CEE0;     // D_L15_0016CEE0: cutscene_state (+0x30 scene, +0x34 f34, +0x38 f38, +0x3C f3C, +0x40 h40, +0x44 h44, +0x178 actors)
constexpr std::uint32_t kCinematicMode = 0x0015F6A8;   // D_L00_0015F6A8 (2 while a cutscene plays)
constexpr std::uint32_t kCamEye = 0x00167440;       // D_L15_00167440: the camera's position; the rows follow at +0x210 (forward), +0x220 (left), +0x230 (up)
constexpr std::uint32_t kViewBlock = 0x0016D0C0;    // UpdateViewContext's block for Quartu: +0xB0 the horizontal tangent, +0xB4 the vertical one

int kind = 0;               // 8 or 9 for a dev run; 0 for none
bool native = false;        // the game's own scene plays
bool started = false, ended = false, busy = false;
int frames = 0;             // on_frame calls since the level loaded (this run's frame counter)
int t0 = 1600;              // frame at which the state is set and the scene starts
int k0 = 0;                 // frame at which the scene started
std::uint32_t gc = 0;       // the level's placement Giant Clank (class 419): the pad's target moby
std::uint32_t base0 = 0;
int tick_count_ = 0;    // Ratchet's moby (slot 0) at the start: the mobys sit 0x100 apart from it
std::uint32_t a_cs = 0, a_cm = 0, a_eye = 0, a_view = 0;   // Quartu addresses, relocated once at the start

using SetRaceCamera = void (*)(std::uint32_t, std::uint32_t, int, int);   // func_L00_00217718 (guest addresses)
using EnterVehicle = void (*)(int, int, std::uint32_t);      // func_L00_002110C0
using StartScene = void (*)(int);                            // func_L00_00299B68
using Restore = void (*)();                                  // func_L15_002092E0
using MobyAnim = void (*)(std::uint32_t, int, int);          // func_00213D28

std::uint32_t find_gc(openrac::Mod& mod, std::uint32_t slot0) {
    for (const openrac_moby& m : mod.moby_list()) {
        if (m.oclass != 419 || m.slot <= 0) continue;
        const std::uint32_t a = slot0 + static_cast<std::uint32_t>(m.slot) * 0x100u;   // the mobys sit 0x100 apart from the hero's (draw_distance_tick)
        if (mod.moby_slot_of(a) == m.slot) return a;
    }
    return 0;
}

// The state the pad leaves: Ratchet at the placement's spot and yaw (set_race_camera writes the hero's motion and moby position and rotation).
bool set_pad_state(openrac::Mod& mod) {
    auto mem = mod.memory();
    const std::uint32_t hm = mem.read<std::uint32_t>(kHeroBase + 0x2080);
    if (!hm || mod.moby_slot_of(hm) != 0) { mod.info("nscene: the hero's moby is not slot 0"); return false; }
    gc = find_gc(mod, hm);
    base0 = hm;
    if (!gc) { mod.info("nscene: no class 419 placement in this level"); return false; }
    auto set_race = mod.function<SetRaceCamera>(gcmod::fname("func_L00_00217718"));
    if (!set_race) { mod.info("nscene: set_race_camera not found"); return false; }
    // The arguments are guest addresses: a point and a rotation in the hero's saved_pos_rot (0x1D00), which the scene's own start overwrites.
    const std::uint32_t va = kHeroBase + 0x1D00, ra = kHeroBase + 0x1D10;
    mem.write<float>(va, mem.read<float>(gc + 0x10)); mem.write<float>(va + 4, mem.read<float>(gc + 0x14));
    mem.write<float>(va + 8, mem.read<float>(gc + 0x18) + 0.1f); mem.write<float>(va + 12, 0.0f);   // probe_ground_height is not called: the placement's own z
    mem.write<float>(ra, mem.read<float>(gc + 0x40)); mem.write<float>(ra + 4, mem.read<float>(gc + 0x44));
    mem.write<float>(ra + 8, mem.read<float>(gc + 0x48)); mem.write<float>(ra + 12, 0.0f);                       // the pad moby's rot is not located: the placement's
    set_race(va, ra, 0, 1);
    a_cs = mod.relocate_level(15, kCutscene);
    a_cm = mod.relocate_level(15, kCinematicMode);
    a_eye = mod.relocate_level(15, kCamEye);
    a_view = mod.relocate_level(15, kViewBlock);
    char b[300];
    std::snprintf(b, sizeof b, "nscene: state set: feet %.4f %.4f %.4f yaw %.5f gc 0x%08X pos %.4f %.4f %.4f rot %.4f cs 0x%X cm 0x%X eye 0x%X view 0x%X",
                  mem.read<float>(kHeroBase + 0x80), mem.read<float>(kHeroBase + 0x84), mem.read<float>(kHeroBase + 0x88), mem.read<float>(kHeroBase + 0x98),
                  static_cast<unsigned>(gc), mem.read<float>(gc + 0x10), mem.read<float>(gc + 0x14), mem.read<float>(gc + 0x18), mem.read<float>(gc + 0x48),
                  static_cast<unsigned>(a_cs), static_cast<unsigned>(a_cm), static_cast<unsigned>(a_eye), static_cast<unsigned>(a_view));
    mod.info(b);
    return true;
}

void native_start(openrac::Mod& mod) {
    auto mem = mod.memory();
    auto enter = mod.function<EnterVehicle>(gcmod::fname("func_L00_002110C0"));
    auto start = mod.function<StartScene>(gcmod::fname("func_L00_00299B68"));
    auto restore = mod.function<Restore>(gcmod::fname("func_L15_002092E0"));
    auto anim = mod.function<MobyAnim>(gcmod::fname("func_00213D28"));
    if (!enter || !start || !restore || !anim) { mod.info("nscene: a game function is missing"); return; }
    auto save_pos_rot = [&] {   // saved_pos_rot = motion.pos, motion.rot (electric_water.c:1377-1378, 1383-1384)
        for (int i = 0; i < 8; ++i) mem.write<std::uint32_t>(kHeroBase + 0x1D00 + 4 * i, mem.read<std::uint32_t>(kHeroBase + 0x80 + 4 * i));
    };
    if (kind == 8) {
        mem.write<std::uint16_t>(gc + 0x34, static_cast<std::uint16_t>(mem.read<std::uint16_t>(gc + 0x34) & 0xFFFE));   // electric_water.c:1370-1373
        mem.write<std::uint8_t>(gc + 0x31, 1);
        mem.write<std::uint32_t>(gc + 0x94, mem.read<std::uint32_t>(mem.read<std::uint32_t>(gc + 0x24) + 0x10));
        enter(2, 0x5A, gc);                                                                                             // electric_water.c:1374
        start(8);                                                                                                       // electric_water.c:1376
        save_pos_rot();
    } else {
        save_pos_rot();
        enter(2, 0x5A, gc);
        mem.write<std::uint16_t>(gc + 0x34, static_cast<std::uint16_t>(mem.read<std::uint16_t>(gc + 0x34) | 1));      // electric_water.c:1341-1343: the target hidden
        mem.write<std::uint32_t>(gc + 0x94, 0);
        mem.write<std::uint8_t>(gc + 0x31, 0);
        restore();                                                                                                      // electric_water.c:1345
        anim(gc, 0, 0);                                                                                                 // electric_water.c:1346
        start(9);                                                                                                       // electric_water.c:1348
    }
}

void native_log(openrac::Mod& mod) {
    auto mem = mod.memory();
    const int scene = mem.read<std::int32_t>(a_cs + 0x30), f34 = mem.read<std::int32_t>(a_cs + 0x34), f38 = mem.read<std::int32_t>(a_cs + 0x38);
    const int f3c = mem.read<std::int32_t>(a_cs + 0x3C), h40 = mem.read<std::uint16_t>(a_cs + 0x40), h44 = mem.read<std::uint16_t>(a_cs + 0x44);   // u16: the actor count is the low half of +0x44
    const int cmode = mem.read<std::int32_t>(a_cm);
    const int k = frames - k0;
    const std::uint32_t hm = mem.read<std::uint32_t>(kHeroBase + 0x2080);
    char b[320];
    std::snprintf(b, sizeof b, "NS k=%d frame=%d f34=%d f38=%d f3C=%d h40=%d h44=%d scene=%d cm=%d vmode=%u hero_moby=0x%08X",
                  k, frames, f34, f38, f3c, h40, h44, scene, cmode, static_cast<unsigned>(mem.read<std::uint8_t>(kHeroBase + 0x20A4)), static_cast<unsigned>(hm));
    mod.info(b);
    if (scene != kind || cmode != 2) { std::snprintf(b, sizeof b, "NEND k=%d f34=%d scene=%d cm=%d", k, f34, scene, cmode); mod.info(b); ended = true; return; }
    std::snprintf(b, sizeof b, "NCAM k=%d eye %.4f %.4f %.4f fwd %.5f %.5f %.5f left %.5f %.5f %.5f up %.5f %.5f %.5f tanx %.6f tany %.6f",
                  k, mem.read<float>(a_eye), mem.read<float>(a_eye + 4), mem.read<float>(a_eye + 8),
                  mem.read<float>(a_eye + 0x210), mem.read<float>(a_eye + 0x214), mem.read<float>(a_eye + 0x218),
                  mem.read<float>(a_eye + 0x220), mem.read<float>(a_eye + 0x224), mem.read<float>(a_eye + 0x228),
                  mem.read<float>(a_eye + 0x230), mem.read<float>(a_eye + 0x234), mem.read<float>(a_eye + 0x238),
                  mem.read<float>(a_view + 0xB0), mem.read<float>(a_view + 0xB4));
    mod.info(b);
    for (int i = 0; i < h44 && i < 8; ++i) {   // the scene's actors (render_sequence_t slots, cutscene_state +0x178)
        const std::uint32_t p = mem.read<std::uint32_t>(a_cs + 0x178 + 4 * i);
        if (!p) continue;
        std::snprintf(b, sizeof b, "NA k=%d i=%d m=0x%08X cls=%d state=%u flags=%04X vis=%u draw=%d pos %.4f %.4f %.4f rot %.4f %.4f %.4f scale %.5f seq %u/%u frame %u/%u anim %.4f speed %.4f",
                      k, i, static_cast<unsigned>(p), mem.read<std::int16_t>(p + 0xA6), mem.read<std::uint8_t>(p + 0x20), mem.read<std::uint16_t>(p + 0x34),
                      mem.read<std::uint8_t>(p + 0x31), mem.read<std::int16_t>(p + 0x32), mem.read<float>(p + 0x10), mem.read<float>(p + 0x14), mem.read<float>(p + 0x18),
                      mem.read<float>(p + 0x40), mem.read<float>(p + 0x44), mem.read<float>(p + 0x48), mem.read<float>(p + 0x2C),
                      mem.read<std::uint8_t>(p + 0x52), mem.read<std::uint8_t>(p + 0x53), mem.read<std::uint8_t>(p + 0x50), mem.read<std::uint8_t>(p + 0x51),
                      mem.read<float>(p + 0x54), mem.read<float>(p + 0x58));
        mod.info(b);
    }
    std::snprintf(b, sizeof b, "NH k=%d gc=0x%08X cls=%d flags=%04X vis=%u state=%u pos %.4f %.4f %.4f scale %.5f seq %u frame %u",
                  k, static_cast<unsigned>(gc), mem.read<std::int16_t>(gc + 0xA6), mem.read<std::uint16_t>(gc + 0x34), mem.read<std::uint8_t>(gc + 0x31),
                  mem.read<std::uint8_t>(gc + 0x20), mem.read<float>(gc + 0x10), mem.read<float>(gc + 0x14), mem.read<float>(gc + 0x18), mem.read<float>(gc + 0x2C),
                  mem.read<std::uint8_t>(gc + 0x52), mem.read<std::uint8_t>(gc + 0x50));
    mod.info(b);
    std::snprintf(b, sizeof b, "NHM k=%d hero_moby=0x%08X slot0 %d vmode=%u a84=0x%08X a88=0x%08X feet %.4f %.4f %.4f yaw %.5f",
                  k, static_cast<unsigned>(hm), hm ? mod.moby_slot_of(hm) : -1, static_cast<unsigned>(mem.read<std::uint8_t>(kHeroBase + 0x20A4)),
                  static_cast<unsigned>(mem.read<std::uint32_t>(kHeroBase + 0xA84)), static_cast<unsigned>(mem.read<std::uint32_t>(kHeroBase + 0xA88)),
                  mem.read<float>(kHeroBase + 0x80), mem.read<float>(kHeroBase + 0x84), mem.read<float>(kHeroBase + 0x88), mem.read<float>(kHeroBase + 0x98));
    mod.info(b);
    std::string items = "NI k=" + std::to_string(k);   // the hero's item mobys (flags +0x34, visible +0x31); 0 = none
    auto item = [&](const char* name, std::uint32_t a) {
        char ib[96];
        std::snprintf(ib, sizeof ib, " %s=%08X/%04X/%u", name, static_cast<unsigned>(a), a ? mem.read<std::uint16_t>(a + 0x34) : 0u, a ? mem.read<std::uint8_t>(a + 0x31) : 0u);
        items += ib;
    };
    item("A88", mem.read<std::uint32_t>(kHeroBase + 0xA88));
    for (int i = 0; i < 7; ++i) {
        item("s", mem.read<std::uint32_t>(kHeroBase + 0x1090 + i * 0x50));
        item("t", mem.read<std::uint32_t>(kHeroBase + 0x1090 + i * 0x50 + 4));
    }
    mod.info(items);
    if (k % 20 == 0) {   // the mobys within 12 units of the feet, with their own flags (0x34) and visibility (0x31): what the camera can see near the scene
        for (const openrac_moby& m : mod.moby_list()) {
            if (m.slot <= 0) continue;
            const std::uint32_t a = base0 + static_cast<std::uint32_t>(m.slot) * 0x100u;
            const float dx = m.position[0] - mem.read<float>(kHeroBase + 0x80), dy = m.position[1] - mem.read<float>(kHeroBase + 0x84), dz = m.position[2] - mem.read<float>(kHeroBase + 0x88);
            const float d = std::sqrt(dx * dx + dy * dy + dz * dz);
            if (d > 12.0f || mod.moby_slot_of(a) != m.slot) continue;
            std::snprintf(b, sizeof b, "NM k=%d slot=%d cls=%d d=%.2f pos %.3f %.3f %.3f flags=%04X vis=%u draw=%d occl=%04X", k, m.slot, m.oclass, d, m.position[0], m.position[1], m.position[2],
                          mem.read<std::uint16_t>(a + 0x34), mem.read<std::uint8_t>(a + 0x31), mem.read<std::int16_t>(a + 0x32), mem.read<std::uint16_t>(a + 0x36));
            mod.info(b);
        }
    }
}

// The first thing in each game tick. True: the native run owns the tick (the mod's own logic is skipped, so the mod is inert there).
bool tick(openrac::Mod& mod) {
    static bool parsed = false;
    if (!parsed) {
        parsed = true;
        if (const char* v = gcmod::dev_env("GC_DEBUG_NATIVESCENE")) { native = true; kind = std::atoi(v) == 9 ? 9 : 8; }
        else if (const char* w = gcmod::dev_env("GC_DEBUG_MODSCENE")) kind = std::atoi(w) == 9 ? 9 : 8;
        if (const char* t = gcmod::dev_env("GC_SCENE_T0")) t0 = std::atoi(t);
    }
    if (!kind) return false;
    ++frames;
    if (busy) return native;   // the game's own start waits for vsync inside start_scene, which calls this callback again
    if (!started) {
        if (frames < t0) return native;
        busy = true;
        if (!set_pad_state(mod)) { busy = false; kind = 0; return false; }
        started = true;
        k0 = frames;
        if (native) native_start(mod);
        else if (!start_transform(mod, kind == 8)) mod.info("nscene: the mod's scene did not start");
        busy = false;
        char b[120];
        std::snprintf(b, sizeof b, "nscene: scene %d started at frame %d (%s)", kind, frames, native ? "native" : "mod");
        mod.info(b);
        if (!native) return false;
    }
    if (!native) return false;
    if (!ended) native_log(mod);
    return true;
}

// The mod's scene, per tick: where its parts are, against the native log (world positions; the camera; the placement and Ratchet).
void mod_log(openrac::Mod& mod, const gcmod::TransformFrame& fr) {
    if (!kind || native) return;
    auto mem = mod.memory();
    const float c = std::cos(fr.models_yaw), s = std::sin(fr.models_yaw);
    float gj[3] = {0, 0, 0}, cj[3] = {0, 0, 0};
    if (!fr.giant_joint_world.empty()) {
        const gc::Mat4& m = fr.giant_joint_world[0];
        gj[0] = (c * m[12] - s * m[13]) * gcmod::kGiantScale + fr.giant_origin[0];
        gj[1] = (s * m[12] + c * m[13]) * gcmod::kGiantScale + fr.giant_origin[1];
        gj[2] = m[14] * gcmod::kGiantScale + fr.giant_origin[2];
    }
    if (fr.clank_valid && !fr.clank_joint_world.empty()) {
        const gc::Mat4& m = fr.clank_joint_world[0];
        cj[0] = (c * m[12] - s * m[13]) * gcmod::kClank10Scale + fr.clank_origin[0];
        cj[1] = (s * m[12] + c * m[13]) * gcmod::kClank10Scale + fr.clank_origin[1];
        cj[2] = m[14] * gcmod::kClank10Scale + fr.clank_origin[2];
    }
    const std::uint32_t hm = mem.read<std::uint32_t>(kHeroBase + 0x2080);
    char b[420];
    std::snprintf(b, sizeof b, "MT k=%d tick=%d frame=%d eye %.4f %.4f %.4f fwd %.5f %.5f %.5f tanx %.6f origin_gc %.4f %.4f %.4f origin_cl %.4f %.4f %.4f yaw %.5f gcj0 %.4f %.4f %.4f clj0 %.4f %.4f %.4f gc_flags %04X gc_vis %u hero_moby %08X hero_flags %04X hero_vis %u feet %.4f %.4f %.4f",
                  frames - k0, fr.tick, frames, fr.camera.eye[0], fr.camera.eye[1], fr.camera.eye[2], fr.camera.forward[0], fr.camera.forward[1], fr.camera.forward[2],
                  fr.tan_half_fov, fr.giant_origin[0], fr.giant_origin[1], fr.giant_origin[2], fr.clank_origin[0], fr.clank_origin[1], fr.clank_origin[2], fr.models_yaw,
                  gj[0], gj[1], gj[2], cj[0], cj[1], cj[2],
                  static_cast<unsigned>(gc ? mem.read<std::uint16_t>(gc + 0x34) : 0u), static_cast<unsigned>(gc ? mem.read<std::uint8_t>(gc + 0x31) : 0u),
                  static_cast<unsigned>(hm), static_cast<unsigned>(hm ? mem.read<std::uint16_t>(hm + 0x34) : 0u), static_cast<unsigned>(hm ? mem.read<std::uint8_t>(hm + 0x31) : 0u),
                  mem.read<float>(kHeroBase + 0x80), mem.read<float>(kHeroBase + 0x84), mem.read<float>(kHeroBase + 0x88));
    mod.info(b);
    if (tick_count_ % 40 == 0) {   // the level mobys within 4 units of the scene camera (the mobys that sit in front of the lens)
        for (const openrac_moby& m : mod.moby_list()) {
            if (m.slot < 0) continue;
            const float dx = m.position[0] - fr.camera.eye[0], dy = m.position[1] - fr.camera.eye[1], dz = m.position[2] - fr.camera.eye[2];
            const float d = std::sqrt(dx * dx + dy * dy + dz * dz);
            if (d > 4.0f) continue;
            char cb[220];
            std::snprintf(cb, sizeof cb, "MN k=%d slot=%d cls=%d d_cam=%.2f pos %.3f %.3f %.3f scale %.4f flags=%04X vis=%u", frames - k0, m.slot, m.oclass, d, m.position[0], m.position[1], m.position[2], m.scale,
                          static_cast<unsigned>(m.flags), static_cast<unsigned>(m.state));
            mod.info(cb);
        }
    }
    if (tick_count_ % 20 == 0) {   // the port's own view after the mod's camera_set, read back (is the set camera the one drawn?)
        openrac_camera cv{};
        cv.size = sizeof cv;
        if (mod.api().camera_view(&cv) == OPENRAC_HOOK_OK) {
            char vb[260];
            std::snprintf(vb, sizeof vb, "MV k=%d set eye %.3f %.3f %.3f fwd %.4f %.4f %.4f | view eye %.3f %.3f %.3f fwd %.4f %.4f %.4f", frames - k0,
                          fr.camera.eye[0], fr.camera.eye[1], fr.camera.eye[2], fr.camera.forward[0], fr.camera.forward[1], fr.camera.forward[2],
                          cv.eye[0], cv.eye[1], cv.eye[2], cv.forward[0], cv.forward[1], cv.forward[2]);
            mod.info(vb);
        }
    }
    ++tick_count_;
}
}  // namespace nscene


// BAKED begin (research/findings/48-baked-scene-poses.md) -------------------------------------------------------------------------------------
// Exact skinning of the transformation scenes. A prop is one rigid mesh with one matrix, so the 63 rigid parts per actor show seams and the
// eyelid band. The mod instead skins every tick of scenes 8 and 9 on the CPU (gc::Model::skin on the scene's own joint matrices) and writes
// each pose as ONE mesh per actor per tick under <plugin>/gc/baked/mobys, all derived at run time from the player's game data. A background
// thread does it on the first run (about a second; stamp gc/baked/ready.txt); until it is done, or when anything is missing, the scene uses
// the rigid parts exactly as before. The port reads a prop's mesh when the LEVEL loads (not at prop_create), so every baked mesh must be
// registered (prop_create + prop_remove once) before a scene needs it: that makes the port read the level again once, and every later level
// load reads the registered meshes too. Registered only when the player owns Giant Clank (nobody else needs them).
namespace baked {
constexpr const char* kVersion = "baked-1";

struct Cur { int prop = -1; int rep = -1; };

// LAGFIX (research/findings/52-first-use-lag.md): meshes registered with the port together. A batch is built once, registered in
// up to 64 prop_create/prop_remove pairs (the port shares 256 props), and resumes at `next` if the port has no free prop at the moment.
struct Batch { std::vector<std::string> paths; std::size_t next = 0; bool built = false, done = false, warned = false; };

struct State {
    std::atomic<int> phase{0};   // 0 not started, 1 baking, 2 ready, 3 failed (the rigid parts stay in use)
    std::atomic<bool> cancel{false};
    std::thread worker;
    std::mutex m;                // guards `lines`
    std::vector<std::string> lines;
    std::vector<int> rep[2][2];  // [scene 8 / 9][giant / clank]: tick -> the tick whose file shows its pose (empty: no baked poses)
    fs::path dir;                // <plugin>/gc/baked/mobys
    bool registered = false;             // a batch was registered (poll's log of a long tick after it)
    // REGMODE (research/findings/62-mod-sdk-features.md): how meshes get to the port. A port with incremental prop meshes (the SDK work's PR 2: a new prop mesh is
    // read and uploaded alone, 5 to 17 ms) needs no registration: every prop is made when it is needed (Lazy). An older port reads the whole level again at the first
    // prop of each new mesh path (about a second), so the mod registers every mesh together at a quiet moment (Batch, findings 52). The port has no flag for it (no
    // interface change), so it is measured: the first mesh is registered alone and the gap of the next ticks says which port this is.
    enum class Reg { Probe, Lazy, Batch };
    Reg reg = Reg::Probe;
    int probe_stage = 0, probe_ticks = 0, play_ticks = 0;
    std::uint32_t probe_loads = 0;
    double probe_gap_ms = 0;
    std::string probe_path;
    Batch plain_b;                       // LAGFIX: every other mesh the mod makes props of (see poll)
    Batch baked_b;                       // the baked scene meshes (usable only when this one is done)
    Cur cur[2];                  // the props shown now: [giant / clank]
    // frame-time statistics of the baked path (ms per scene tick), and the time the registration took
    double sum_ms = 0, max_ms = 0;
    int ticks = 0, created = 0;
    bool warned = false;
    std::chrono::steady_clock::time_point last_tick{};
    double reg_ms = 0;
    std::chrono::steady_clock::time_point reg_at{};
} s;

void say(const std::string& t) { std::lock_guard<std::mutex> l(s.m); s.lines.push_back(t); }

std::string rel_path(int scene, bool giant, int tick) { return "gc/baked/mobys/" + gcmod::TransformScene::baked_file_name(scene, giant, tick); }

// The thread: checks the stamp, bakes scenes 8 and 9 when it is missing or stale, loads the indices. Never throws; any failure leaves phase 3.
void run(fs::path plugin, std::string level_textures, std::string stamp_want, int step) {
    using Clock = std::chrono::steady_clock;
    try {
        const fs::path base = plugin / "gc" / "baked";
        const fs::path mobys = base / "mobys";
        const fs::path stamp = base / "ready.txt";
        auto load_index = [&]() {
            for (int sc = 0; sc < 2; ++sc)
                for (int a = 0; a < 2; ++a) {
                    std::vector<int>& r = s.rep[sc][a];
                    r.clear();
                    if (!gcmod::TransformScene::read_baked_index(mobys.string(), sc == 0 ? 8 : 9, a == 0, r)) { r.clear(); if (a == 0) return false; continue; }
                    std::error_code ec;
                    for (std::size_t t = 0; t < r.size(); ++t)
                        if (r[t] == int(t) && !fs::exists(mobys / gcmod::TransformScene::baked_file_name(sc == 0 ? 8 : 9, a == 0, int(t)), ec)) { r.clear(); return false; }
                }
            for (int a = 0; a < 2; ++a) {   // Clank's static buffer must be there when its poses are
                std::error_code ec;
                if (!s.rep[0][a].empty() && !fs::exists(mobys / (a == 0 ? "giant_static.bin" : "clank_static.bin"), ec)) return false;
            }
            return true;
        };
        std::string have;
        { std::ifstream in(stamp); std::getline(in, have, '\0'); }
        if (have == stamp_want && load_index()) {
            say("baked scenes: ready (stamp matches, " + std::string(kVersion) + ")");
            s.phase = 2;
            return;
        }
        // (re)bake: no stamp while the files change
        std::error_code ec;
        fs::remove(stamp, ec);
        fs::remove_all(mobys, ec);
        fs::create_directories(mobys, ec);
        if (ec) { say("baked scenes: cannot create " + mobys.string() + ": " + ec.message() + "; the rigid parts stay in use"); s.phase = 3; return; }
        const auto t0 = Clock::now();
        gcmod::BakeStats total;
        for (int sc : {8, 9}) {
            if (s.cancel.load(std::memory_order_relaxed)) { s.phase = 3; return; }
            gcmod::BakeStats st;
            std::string err;
            if (!assets.scene.bake_scene(sc, mobys.string(), level_textures, nullptr, st, err, step)) {
                say("baked scenes: scene " + std::to_string(sc) + " failed: " + err + "; the rigid parts stay in use");
                fs::remove_all(mobys, ec);
                s.phase = 3;
                return;
            }
            total.ticks += st.ticks; total.files += st.files; total.duplicates += st.duplicates; total.bytes += st.bytes;
            total.skin_ms += st.skin_ms; total.write_ms += st.write_ms;
            char b[240];
            std::snprintf(b, sizeof b, "baked scenes: scene %d: %d poses, %d files, %d identical to an earlier tick, %.1f MB (skin %.0f ms, write %.0f ms)", sc, st.ticks, st.files, st.duplicates, st.bytes / 1048576.0, st.skin_ms, st.write_ms);
            say(b);
        }
        if (s.cancel.load(std::memory_order_relaxed)) { s.phase = 3; return; }
        if (!load_index()) { say("baked scenes: the written files do not read back; the rigid parts stay in use"); s.phase = 3; return; }
        {
            std::ofstream o(stamp);
            o << stamp_want;
            o.flush();
            if (!o) { say("baked scenes: cannot write the ready stamp; the rigid parts stay in use"); fs::remove(stamp, ec); s.phase = 3; return; }
        }
        char b[200];
        std::snprintf(b, sizeof b, "baked scenes: baked in %.2f s (%d files, %.1f MB), ready", std::chrono::duration<double>(Clock::now() - t0).count(), total.files, total.bytes / 1048576.0);
        say(b);
        s.phase = 2;
    } catch (...) {
        say("baked scenes: failed (exception); the rigid parts stay in use");
        s.phase = 3;
    }
}

// Joins any running bake worker before the library is unloaded (prevents use-after-dlclose on Android/PC).
void stop() {
    s.cancel.store(true, std::memory_order_relaxed);
    if (s.worker.joinable()) s.worker.join();
}

// At mod load, after the assets are ready: starts the background bake worker (joined on unload).
void start(const fs::path& level, int mode) {   // level: <data>/port/<disc>/level_15; mode: the setting baked_scenes (0 off, 1 every tick, 2 every second tick)
    stop();
    if (mode < 1 || !assets.scene_ready || !assets.scene.has_scene(8) || !assets.scene.has_scene(9) || gcmod::dev_env("GC_NOBAKED")) return;
    std::error_code ec;
    const std::uintmax_t gsz = fs::file_size(level / "mobys" / "moby_419.glb", ec), csz = fs::file_size(level / "mobys" / "moby_10.glb", ec);
    const int step = mode >= 2 ? 2 : 1;
    const std::string want = std::to_string(gsz) + "\n" + std::to_string(csz) + "\n" + kVersion + "\nstep " + std::to_string(step) + "\n";
    s.cancel.store(false, std::memory_order_relaxed);
    s.phase = 1;
    s.worker = std::thread(run, assets.plugin_dir, (level / "textures").string(), want, step);
}

// LAGFIX (research/findings/52-first-use-lag.md): the paths of the first batch: every prop the mod makes that is not a baked scene mesh,
// as far as its file is on disk (a path with no file would make the port warn at every level load).
void build_plain(openrac::Mod& mod, std::vector<std::string>& out) {
    std::vector<std::string> all;
    // SKIN: a model drawn skinned registers its one skinned mesh in this same batch instead of its rigid parts (the fallback, used only if the skinned prop cannot be made)
    const bool sk_giant = skinned::giant_on(mod), sk_clank = skinned::clank_on(mod), sk_rider = skinned::rider_on(mod);
    if (sk_giant) { all.push_back(kSkinGiantPlay); all.push_back(kSkinGiantScene); }
    if (sk_clank) all.push_back(kSkinClank);
    if (sk_rider) all.push_back(kSkinRider);
    if (!sk_giant)
    for (int joint : assets.part_joints) {   // Giant Clank's parts (and his glow spheres)
        char path[64];
        std::snprintf(path, sizeof path, joint >= 1000 ? "gc/mobys/glow_%03d.glb" : "gc/mobys/part_%03d.glb", joint % 1000);
        all.push_back(path);
    }
    if (assets.rider_ready && !sk_rider)   // Ratchet's parts on his back (the levels without the game's own clinging animation)
        for (int j : assets.rider_joints) {
            char path[80];
            std::snprintf(path, sizeof path, "gc/ratchet/mobys/part_%03d.glb", j);
            all.push_back(path);
        }
    for (const std::string& p : gcmod::fx_mesh_paths()) all.push_back(p);     // the effect sprites, the missile and the landing ring
    if (!gcmod::hudgfx_overlay_active())   // the HUD's gauge and ammo sprites are props only when the port has no screen overlay (then they are used)
        for (const std::string& p : gcmod::hudgfx_mesh_paths()) all.push_back(p);
    if (assets.scene.clank_ready() && !sk_clank)   // Clank's rigid parts (the scene's fallback when the baked scene is not there)
        for (int j : assets.scene.clank_part_joints()) all.push_back(assets.scene.clank_part_prop_path(j));
    std::error_code ec;
    for (const std::string& p : all) if (fs::exists(assets.plugin_dir / p, ec)) out.push_back(p);
}

// LAGFIX (research/findings/52-first-use-lag.md): the paths of the second batch: every distinct baked mesh, relative to the plugin folder.
void build_baked(std::vector<std::string>& out) {
    for (int sc = 0; sc < 2; ++sc)
        for (int a = 0; a < 2; ++a)
            for (std::size_t t = 0; t < s.rep[sc][a].size(); ++t)
                if (s.rep[sc][a][t] == int(t)) out.push_back(rel_path(sc == 0 ? 8 : 9, a == 0, int(t)));
}

// LAGFIX (research/findings/52-first-use-lag.md): makes a batch's props (up to 64 at a time, then removed: the meshes stay registered with the
// port, which is all this is for). True when the whole batch is in; false when the port had no free prop (the batch resumes next tick).
bool register_batch(openrac::Mod& mod, Batch& b, const char* what) {
    using Clock = std::chrono::steady_clock;
    const auto t0 = Clock::now();
    gcmod::lag::Scope lag_reg(std::string("register ") + what + " (" + std::to_string(b.paths.size()) + " meshes)");
    std::vector<int> ids;
    bool failed = false;
    for (; b.next < b.paths.size(); ++b.next) {
        const int id = mod.prop_create(b.paths[b.next]);
        if (id < 0) { failed = true; break; }
        gcmod::lag::seen(b.paths[b.next]);   // (the probe: this mesh is registered, so its first prop later is no new read)
        ids.push_back(id);
        if (ids.size() >= 64) { for (int i : ids) mod.prop_remove(i); ids.clear(); }
    }
    for (int i : ids) mod.prop_remove(i);
    const double ms = std::chrono::duration<double, std::milli>(Clock::now() - t0).count();
    s.reg_ms += ms;
    if (failed) {
        if (!b.warned) { b.warned = true; mod.info(std::string("baked scenes: no free prop to register the ") + what + " now; will retry"); }
        return false;
    }
    std::uintmax_t bytes = 0;
    std::error_code ec;
    for (const std::string& p : b.paths) { const std::uintmax_t n = fs::file_size(assets.plugin_dir / p, ec); if (!ec) bytes += n; ec.clear(); }
    s.registered = true;
    s.reg_at = Clock::now();
    char msg[240];
    std::snprintf(msg, sizeof msg, "registered with the port: %s, %zu meshes (%.1f MB on disk) in %.1f ms", what, b.paths.size(), bytes / 1048576.0, ms);
    mod.info(msg);
    return true;
}

// Every tick (also outside a scene): the thread's log lines, and the one-time registration of the meshes with the port.
void poll(openrac::Mod& mod) {
    using Clock = std::chrono::steady_clock;
    const auto now = Clock::now();
    if (s.last_tick.time_since_epoch().count() != 0 && s.registered && now - s.reg_at < std::chrono::seconds(6)) {   // a long gap right after the registration is the port reading the level again
        const double gap = std::chrono::duration<double, std::milli>(now - s.last_tick).count();
        if (gap > 150.0) { char b[120]; std::snprintf(b, sizeof b, "baked scenes: a tick took %.0f ms after the registration (the port reads the level again)", gap); mod.info(b); }
    } else if (s.last_tick.time_since_epoch().count() != 0 && gcmod::dev_env("GC_DEBUG_TICKGAP")) {   // developers: every long tick (level reads show as gaps)
        const double gap = std::chrono::duration<double, std::milli>(now - s.last_tick).count();
        if (gap > 300.0) { char b[80]; std::snprintf(b, sizeof b, "tick gap %.0f ms", gap); mod.info(b); }
    }
    const double tick_gap_ms = s.last_tick.time_since_epoch().count() != 0 ? std::chrono::duration<double, std::milli>(now - s.last_tick).count() : 0.0;
    s.last_tick = now;
    std::vector<std::string> out;
    { std::lock_guard<std::mutex> l(s.m); out.swap(s.lines); }
    for (const std::string& l : out) mod.info(l);
    // LAGFIX (research/findings/52-first-use-lag.md): every mesh the mod makes a prop of is registered before the player can need it. The
    // port reads a mesh path it has not read yet by reading the whole level again (about a second), so a prop made for the first time in the
    // middle of a shot or a transformation costs that hitch. The first batch (every mesh but the baked scenes) goes in as soon as the player
    // owns Giant Clank; the baked scenes follow when their baking is over. Usually the baking ends before the level starts, and both batches
    // are made at the level's first tick, so the port reads the level once for them. Nothing is registered while a scene plays.
    if (!(gcmod::W.owned || gcmod::dev_env("GC_OWNED")) || g_ss.active) return;
    // REGMODE begin
    if (s.reg == State::Reg::Probe) {
        if (!s.plain_b.built) { build_plain(mod, s.plain_b.paths); s.plain_b.built = true; }
        if (const char* forced = gcmod::dev_env("GC_REGISTER")) {   // developers: GC_REGISTER=batch or lazy skips the probe
            s.reg = std::string(forced) == "batch" ? State::Reg::Batch : State::Reg::Lazy;
            mod.info(std::string("prop meshes: registration forced to ") + forced);
        } else if (s.probe_stage == 0) {
            // The probe comes when the level has been in play for a while (2 s): an older port reads the level again at the next frame that draws it, which is not the case
            // during the level's start (its own long ticks would read as the port's).
            const openrac_play_status st = mod.play_status();
            if (st.phase != OPENRAC_PLAY_PLAYING || st.loads != s.probe_loads) { s.probe_loads = st.loads; s.play_ticks = 0; return; }
            if (++s.play_ticks < 120) return;
            // the probe: the smallest mesh the mod has, registered alone (a prop made and removed at once). On an older port the level is read again after this tick.
            std::error_code ec;
            std::uintmax_t best = ~std::uintmax_t(0);
            for (const std::string& p : s.plain_b.paths) {
                const std::uintmax_t n = fs::file_size(assets.plugin_dir / p, ec);
                if (!ec && n < best) { best = n; s.probe_path = p; }
                ec.clear();
            }
            if (s.probe_path.empty()) { s.reg = State::Reg::Lazy; return; }   // no mesh to make: nothing to register
            const int id = mod.prop_create(s.probe_path);
            if (id < 0) return;   // no free prop right now: the next tick tries again
            mod.prop_remove(id);
            gcmod::lag::seen(s.probe_path);
            s.probe_stage = 1;
            return;
        } else {
            // the three ticks after it: the longest gap between ticks. Incremental loading reads and uploads the mesh (a few ms); a port that reads the level again stalls for much longer.
            s.probe_gap_ms = std::max(s.probe_gap_ms, tick_gap_ms);
            if (++s.probe_ticks < 3) return;
            const bool slow = s.probe_gap_ms > 200.0;
            s.reg = slow ? State::Reg::Batch : State::Reg::Lazy;
            char b[260];
            std::snprintf(b, sizeof b, "prop meshes: the probe mesh %s left a gap of %.0f ms between ticks: %s", s.probe_path.c_str(), s.probe_gap_ms,
                          slow ? "this port reads the level again for a new mesh, so the mod registers all its meshes together" : "this port loads a new mesh incrementally, so props are made when they are needed");
            mod.info(b);
        }
        if (s.reg == State::Reg::Lazy) { s.plain_b.done = true; s.baked_b.done = true; (void)mod.relocate_level(15, 0x167300); return; }
    }
    if (s.reg == State::Reg::Lazy) return;
    // REGMODE end
    if (!s.plain_b.done) {
        if (!s.plain_b.built) { build_plain(mod, s.plain_b.paths); s.plain_b.built = true; }
        if (!register_batch(mod, s.plain_b, "effects, HUD and parts")) return;
        s.plain_b.done = true;
        // The first contact of a missile relocates the game's level-15 program (contact_shake's camera words: about 100 ms, the first time):
        // done here, at the same quiet moment, not at the first contact.
        (void)mod.relocate_level(15, 0x167300);
    }
    if (!s.baked_b.done && s.phase != 1) {   // (phase 1: still baking; 0 and 3: no baked meshes, so nothing to register)
        if (s.phase == 2 && !s.baked_b.built) { build_baked(s.baked_b.paths); s.baked_b.built = true; }
        if (s.phase != 2 || register_batch(mod, s.baked_b, "baked scenes")) s.baked_b.done = true;
    }
}

// A level was loaded: the props of the old one are gone (their ids may be reused).
void level_changed() { s.cur[0] = Cur(); s.cur[1] = Cur(); }

bool usable(int scene, int actor) {   // actor 0 giant, 1 clank
    if (s.phase != 2 || !s.baked_b.done || (scene != 8 && scene != 9)) return false;   // LAGFIX (research/findings/52): usable once its batch is in (was: s.registered)
    return !s.rep[scene == 9][actor].empty();
}

void hide(openrac::Mod& mod) { for (const Cur& c : s.cur) if (c.prop >= 0) mod.prop_hide(c.prop, true); }   // loading: nothing of the old world stays drawn
void release(openrac::Mod& mod) {   // the scene is over (or a level change): no baked prop stays behind
    for (Cur& c : s.cur) { if (c.prop >= 0) mod.prop_remove(c.prop); c = Cur(); }
    if (s.ticks > 0) {
        char b[200];
        std::snprintf(b, sizeof b, "baked scenes: %d scene ticks shown, %d props created, baked path %.3f ms per tick on average, %.3f ms at most", s.ticks, s.created, s.sum_ms / s.ticks, s.max_ms);
        mod.info(b);
    }
    s.sum_ms = s.max_ms = 0; s.ticks = s.created = 0;
}
}  // namespace baked
// BAKED end

// One tick of the scene; true while it plays.
bool scene_tick(openrac::Mod& mod, const openrac_pose& hp) {
    baked::poll(mod);   // (the thread's log lines; registers the baked meshes with the port once)
    if (!g_ss.active) return false;
    gcmod::TransformFrame fr;
    const auto mem = mod.memory();
    float feet[3] = {mem.read<float>(kHeroBase + 0x80), mem.read<float>(kHeroBase + 0x84), mem.read<float>(kHeroBase + 0x88)};
    float yaw = mem.read<float>(kHeroBase + 0x98);
    scene_hero_inputs(feet, yaw, false);
    assets.scene.set_hero(feet, yaw);
    bool scene_alive;
    if (const char* hold = gcmod::dev_env("GC_DEBUG_SCENEHOLD")) {   // developers (research 59): the scene stays on this tick, so a screenshot is the pose of that tick whatever the frame timing
        scene_alive = assets.scene.frame_at(std::atoi(hold), fr);
        fr.finished = false;
    } else scene_alive = assets.scene.step(1.0f / g.ticks_per_second, fr);
    // He fell past the world or died while the scene played (the time limit's shrink can start in mid-air): the game's own fall or death fade runs and Ratchet respawns,
    // so the scene ends here as Ratchet (a scene left playing kept the camera at the abyss after the respawn). A fall flag that was already on at the start is not this.
    if (scene_alive && (mem.read<std::int32_t>(kHeroBase + 0x22A8) <= 0 ||
                        (mem.read<std::uint8_t>(kHeroBase + 0x20B1) != 0 && !g_ss.fall_at_start))) {
        mod.info("transformation scene ends early: Ratchet fell or died during it");
        scene_alive = false;
        g_ss.to_giant = false;
        gcmod::sounds_transform_stop(mod);
    }
    if (!scene_alive) {   // over
        g_ss.active = false;
        scene_hide_props(mod);
        for (int id : g_ss.clank_props) if (id >= 0) mod.prop_remove(id);   // Clank's 63 parts are made again for the next scene: the port shares 256 props among everything
        g_ss.clank_props.clear();
        baked::release(mod);
        assets.scene.end();
        scene_fov_restore(mod);
        mod.api().camera_set(mod.handle(), nullptr);
        g_cam_set_valid = false;
        for (int id : body.props) if (id >= 0) mod.prop_hide(id, !g_ss.to_giant);
        skinned::hide(mod, skinned::s.giant_scene, true); skinned::hide(mod, skinned::s.clank, true); skinned::hide(mod, skinned::s.giant_play, !g_ss.to_giant);   // SKIN
        skinned::log_stats(mod);
        g.giant = g_ss.to_giant;
        body.grow = g_ss.to_giant ? 1.0f : 0.0f;
        if (g.giant) { g_gc_hp = kGiantHp; g_dying = false; g_death_fired = false; mem.write<std::int32_t>(kHeroBase + 0x1630, 200); }
        else mem.write<std::uint8_t>(kHeroBase + 0x20A4, 0);
        mod.info(g.giant ? "transform: Giant Clank on" : "transform: Giant Clank off");
        gcmod::lag::event(std::string("transformation scene over: Giant Clank ") + (g.giant ? "on" : "off"));   // LAGFIX (research/findings/52)
        return false;
    }
    nscene::mod_log(mod, fr);
    hide_hero_items(mod, true);   // Ratchet's wrench, gadgets, Clank's backpack and antenna are mobys of their own: the game hides them all during the scene (flag bit 0)
    body.hidden_hero = true;
    mem.write<std::int16_t>(kHeroBase + 0x22D8, 1);   // the hero's draw callback (draw_hero_glow_quads) draws the heli-pack glow at Ratchet's back unless pack_disabled is set; it is no moby, so hiding mobys does not stop it
    g_mechanics_off = true;                           // so that the way back (Hero_Update) clears it again when Giant Clank is not on after the scene
    if (gcmod::dev_env("GC_DEBUG_MOBYS")) {   // developers: the mobys within 12 units of Ratchet while the scene plays, every 30 ticks, with their flags
        static int n = 0;
        static bool equip_done = false;
        if (!equip_done) {   // developers: GC_DEBUG_EQUIP=ITEM gives the game's own GiveItem(ITEM, equip 1) once, at the scene's first tick (the gadget goes in hand)
            equip_done = true;
            if (const char* eq = gcmod::dev_env("GC_DEBUG_EQUIP")) {
                using GiveFn = void (*)(std::int32_t, std::int32_t);
                GiveFn give = nullptr;
                for (const char* name : {"Item_Give", "FUN_L00_00260860", "func_L00_002618D8"}) if (!give) give = mod.function<GiveFn>(name);
                char eb[160];
                std::snprintf(eb, sizeof eb, "equip: GiveItem(%d, 1) %s", std::atoi(eq), give ? "called" : "not found");
                mod.info(eb);
                if (give) give(std::atoi(eq), 1);
            }
        }
        if (++n % 30 == 1) {
            struct Item { std::string name; std::uint32_t addr; };
            std::vector<Item> items{{"A88", mem.read<std::uint32_t>(kHeroBase + 0xA88)}};
            for (int i = 0; i < 7; ++i)
                for (int k = 0; k < 2; ++k) items.push_back({"1090." + std::to_string(i) + "." + std::to_string(k), mem.read<std::uint32_t>(kHeroBase + 0x1090 + i * 0x50 + k * 4)});
            items.push_back({"118C", mem.read<std::uint32_t>(kHeroBase + 0x118C)});
            items.push_back({"1620", mem.read<std::uint32_t>(kHeroBase + 0x1620)});
            items.push_back({"1624", mem.read<std::uint32_t>(kHeroBase + 0x1624)});
            const std::uint32_t hm = mem.read<std::uint32_t>(kHeroBase + 0x2080);
            char hb[240];
            std::snprintf(hb, sizeof hb, "mobys t=%d hero moby 0x%X slot %d feet %.2f %.2f %.2f", n, static_cast<unsigned>(hm), hm ? mod.moby_slot_of(hm) : -1, feet[0], feet[1], feet[2]);
            mod.info(hb);
            for (int i = 0; i < 7; ++i) {   // HeroItemSlot (rac1-decomp include/structs/hero.h): moby +0x00, moby2 +0x04, state +0x24, item_id +0x28; slot 0 is the equipped gadget
                const std::uint32_t sb = kHeroBase + 0x1090 + i * 0x50;
                char slb[200];
                std::snprintf(slb, sizeof slb, "  slot %d: moby 0x%X moby2 0x%X state %d item_id %d", i, static_cast<unsigned>(mem.read<std::uint32_t>(sb)),
                              static_cast<unsigned>(mem.read<std::uint32_t>(sb + 4)), mem.read<std::int32_t>(sb + 0x24), mem.read<std::int32_t>(sb + 0x28));
                mod.info(slb);
            }
            {
                char lb[160];
                std::snprintf(lb, sizeof lb, "  hero+0x1620 = 0x%X slot %d", static_cast<unsigned>(mem.read<std::uint32_t>(kHeroBase + 0x1620)),
                              mem.read<std::uint32_t>(kHeroBase + 0x1620) ? mod.moby_slot_of(mem.read<std::uint32_t>(kHeroBase + 0x1620)) : -1);
                mod.info(lb);
            }
            {   // the hero's draw callback (draw_hero_glow_quads): drawn outside the moby list, not gated by a moby's hidden bit
                char gl[220];
                std::snprintf(gl, sizeof gl, "  glow: pack_disabled(+0x22D8) %d queue(+0x1EB0) %d once(+0x1EB2) %d vehicle_mode(+0x20A4) %d joint3(+0x1D80) %.2f %.2f %.2f",
                              static_cast<int>(mem.read<std::int16_t>(kHeroBase + 0x22D8)), static_cast<int>(mem.read<std::int16_t>(kHeroBase + 0x1EB0)),
                              static_cast<int>(mem.read<std::int16_t>(kHeroBase + 0x1EB2)), static_cast<int>(mem.read<std::uint8_t>(kHeroBase + 0x20A4)),
                              mem.read<float>(kHeroBase + 0x1D80), mem.read<float>(kHeroBase + 0x1D84), mem.read<float>(kHeroBase + 0x1D88));
                mod.info(gl);
            }
            for (const Item& it : items) {
                if (!it.addr) continue;
                const int islot = mod.moby_slot_of(it.addr);
                char ib[200];
                std::snprintf(ib, sizeof ib, "  item %s = 0x%X slot %d%s flags34 0x%04X", it.name.c_str(), static_cast<unsigned>(it.addr), islot,
                              islot < 0 ? " (not a live moby)" : "", islot < 0 ? 0u : static_cast<unsigned>(mem.read<std::uint16_t>(it.addr + 0x34)));
                mod.info(ib);
            }
            for (const openrac_moby& m : mod.moby_list()) {
                if (m.slot < 0) continue;
                const float dx = m.position[0] - feet[0], dy = m.position[1] - feet[1], dz = m.position[2] - feet[2];
                const float d = std::sqrt(dx * dx + dy * dy + dz * dz);
                if (d > 12.0f) continue;
                const std::uint32_t a = hm + static_cast<std::uint32_t>(m.slot) * 0x100u;   // the hero's moby is slot 0, the others 0x100 apart (draw_distance_tick)
                const bool ok = hm && mod.moby_slot_of(a) == m.slot;
                const unsigned f34 = ok ? mem.read<std::uint16_t>(a + 0x34) : 0u;
                std::string tag = ok && a == hm ? "HERO" : "-";
                for (const Item& it : items) if (ok && it.addr == a) tag = it.name;
                char mb[320];
                std::snprintf(mb, sizeof mb, "  near slot %d class %d addr 0x%X%s flags34 0x%04X bit0 %u api 0x%X hidden %d item %s d %.2f pos %.2f %.2f %.2f",
                              m.slot, m.oclass, static_cast<unsigned>(a), ok ? "" : " (unverified)", f34, f34 & 1u, static_cast<unsigned>(m.flags),
                              (m.flags & OPENRAC_MOBY_HIDDEN) ? 1 : 0, tag.c_str(), d, m.position[0], m.position[1], m.position[2]);
                mod.info(mb);
            }
        }
    }
    const float c = std::cos(fr.models_yaw), s = std::sin(fr.models_yaw);
    int put_joint = -1;   // (the joint of the part being put: for GC_DEBUG_PARTCOLOR)
    auto put = [&](int prop, const gc::Mat4& jw, const float origin[3], float k) {
        if (prop < 0) return;
        float m[16];
        for (int col = 0; col < 4; ++col) {
            const float x = jw[col * 4 + 0], y = jw[col * 4 + 1], z = jw[col * 4 + 2];
            m[col * 4 + 0] = (c * x - s * y) * k;
            m[col * 4 + 1] = (s * x + c * y) * k;
            m[col * 4 + 2] = z * k;
            m[col * 4 + 3] = jw[col * 4 + 3];
        }
        m[12] = (c * jw[12] - s * jw[13]) * k + origin[0];
        m[13] = (s * jw[12] + c * jw[13]) * k + origin[1];
        m[14] = jw[14] * k + origin[2];
        mod.prop_hide(prop, false);
        if (put_joint >= 0 && gcmod::dev_env("GC_DEBUG_PARTCOLOR")) {   // developers: every part in a colour of its own joint (hue = joint * 137.5 degrees), to find which joint a piece of the picture belongs to
            const float h = std::fmod(static_cast<float>(put_joint) * 137.5f, 360.0f) / 60.0f;
            const int hi = static_cast<int>(h) % 6;
            const float f = h - std::floor(h);
            const float rgb6[6][3] = {{1, f, 0}, {1 - f, 1, 0}, {0, 1, f}, {0, 1 - f, 1}, {f, 0, 1}, {1, 0, 1 - f}};
            const float tint[4] = {rgb6[hi][0], rgb6[hi][1], rgb6[hi][2], 1.0f};
            mod.prop_pose(prop, m, tint, OPENRAC_PROP_OPAQUE);
        } else mod.prop_pose(prop, m);
    };
    // The baked poses (exact skinning, see BAKED above): one prop per actor per tick when the files are there; else the rigid parts below, as before.
    const gc::Mat4 ident = {1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 1.0f};
    auto baked_put = [&](int actor, const float origin[3], float k) -> bool {   // actor 0 Giant Clank, 1 Clank
        const int sc = g_ss.kind;
        if (!baked::usable(sc, actor) || gcmod::dev_env("GC_NOBAKED")) return false;
        const std::vector<int>& rep = baked::s.rep[sc == 9][actor];
        baked::Cur& c = baked::s.cur[actor];
        if (fr.tick < 0 || fr.tick >= static_cast<int>(rep.size())) { if (c.prop >= 0) mod.prop_hide(c.prop, true); return false; }
        const int r = rep[static_cast<std::size_t>(fr.tick)];
        int old = -1;
        if (c.prop < 0 || c.rep != r) {
            const std::string bpath = baked::rel_path(sc, actor == 0, r);
            const int id = gcmod::lag::created(bpath, mod.prop_create(bpath));   // LAGFIX (research/findings/52): the probe's first-use note
            if (id < 0) {
                if (!baked::s.warned) { baked::s.warned = true; mod.warn("cannot create a baked scene prop; the rigid parts are used"); }
                if (c.prop >= 0) mod.prop_hide(c.prop, true);
                return false;
            }
            old = c.prop;
            c.prop = id;
            c.rep = r;
            ++baked::s.created;
        }
        put(c.prop, ident, origin, k);
        if (old >= 0) mod.prop_remove(old);   // (after the new one is posed: never a tick without the actor)
        return true;
    };
    // SKIN: one skinned prop per actor when the port has prop_set_skin (the baked poses and the rigid parts below stay the fallback)
    bool sk_giant = false, sk_clank = false;
    if (skinned::giant_on(mod)) {
        float m[16];
        skinned::placement(m, c, s, gcmod::kGiantScale, fr.giant_origin);
        sk_giant = skinned::put(mod, skinned::s.giant_scene, kSkinGiantScene, assets.model, fr.giant_joint_world, m, nullptr);
        if (sk_giant) skinned::hide(mod, skinned::s.giant_play, true);
    }
    if (skinned::clank_on(mod) && fr.clank_valid && assets.scene.clank_model()) {
        float m[16];
        skinned::placement(m, c, s, gcmod::kClank10Scale, fr.clank_origin);
        sk_clank = skinned::put(mod, skinned::s.clank, kSkinClank, *assets.scene.clank_model(), fr.clank_joint_world, m, nullptr);
    }
    if (!sk_clank) skinned::hide(mod, skinned::s.clank, true);
    const auto bk0 = std::chrono::steady_clock::now();
    const bool bk_giant = !sk_giant && baked_put(0, fr.giant_origin, gcmod::kGiantScale);
    const bool bk_clank = !sk_clank && fr.clank_valid && baked_put(1, fr.clank_origin, gcmod::kClank10Scale);
    if ((sk_clank || !fr.clank_valid) && baked::s.cur[1].prop >= 0) mod.prop_hide(baked::s.cur[1].prop, true);
    if (sk_giant && baked::s.cur[0].prop >= 0) mod.prop_hide(baked::s.cur[0].prop, true);
    if (bk_giant || bk_clank) {
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - bk0).count();
        baked::s.sum_ms += ms; baked::s.max_ms = std::max(baked::s.max_ms, ms); ++baked::s.ticks;
    }
    if (gcmod::dev_env("GC_DEBUG_BAKEDLOG")) { char b[120]; std::snprintf(b, sizeof b, "BK tick=%d scene=%d giant_baked=%d clank_baked=%d giant_file=%d clank_file=%d", fr.tick, g_ss.kind, bk_giant ? 1 : 0, bk_clank ? 1 : 0, baked::s.cur[0].rep, baked::s.cur[1].rep); mod.info(b); }   // developers: which pose file shows each tick (research 48)
    if (bk_giant || sk_giant) for (int id : body.props) if (id >= 0) mod.prop_hide(id, true);   // (the rigid parts of an actor shown baked stay hidden)
    if (!bk_giant && !sk_giant && body.props.empty()) {
        for (int joint : assets.part_joints) {
            char path[64];
            std::snprintf(path, sizeof path, joint >= 1000 ? "gc/mobys/glow_%03d.glb" : "gc/mobys/part_%03d.glb", joint % 1000);
            { const int id = gcmod::lag::created(path, mod.prop_create(path)); if (id < 0) mod.warn(std::string("cannot create the prop ") + path); body.props.push_back(id); }   // LAGFIX (research/findings/52): probe note
        }
    }
    for (std::size_t i = 0; !bk_giant && !sk_giant && i < body.props.size() && i < assets.part_joints.size(); ++i) {   // Giant Clank: the scene's pose on the same parts
        const std::size_t j = static_cast<std::size_t>(assets.part_joints[i] % 1000);
        if (j < fr.giant_joint_world.size()) put(body.props[i], fr.giant_joint_world[j], fr.giant_origin, gcmod::kGiantScale);
    }
    if (bk_clank || sk_clank) scene_hide_props(mod);
    else if (fr.clank_valid && assets.scene.clank_ready()) {   // Clank (class 10)
        const std::vector<int>& cj = assets.scene.clank_part_joints();
        if (g_ss.clank_props.empty()) { for (int j : cj) { const int id = gcmod::lag::created(assets.scene.clank_part_prop_path(j), mod.prop_create(assets.scene.clank_part_prop_path(j))); if (id < 0) mod.warn(std::string("cannot create the prop ") + assets.scene.clank_part_prop_path(j)); g_ss.clank_props.push_back(id); } }
        for (std::size_t i = 0; i < g_ss.clank_props.size() && i < cj.size(); ++i) {
            const std::size_t j = static_cast<std::size_t>(cj[i]);
            put_joint = static_cast<int>(j);
            if (j < fr.clank_joint_world.size()) put(g_ss.clank_props[i], fr.clank_joint_world[j], fr.clank_origin, gcmod::kClank10Scale);
            put_joint = -1;
        }
    } else scene_hide_props(mod);
    if (const char* hs = gcmod::dev_env("GC_DEBUG_HIDESLOT")) { int a = 0, b = 0; if (std::sscanf(hs, "%d-%d", &a, &b) < 2) b = a; for (int sl = a; sl <= b; ++sl) mod.moby_hide(sl, true); }   // developers: level moby slots A-B (or one slot) hidden during the scene (A/B)
    if (gcmod::dev_env("GC_DEBUG_NOPROPS")) {   // developers: the scene's own props hidden, to tell what else is drawn in the mod's frames
        for (int id : body.props) if (id >= 0) mod.prop_hide(id, true);
        for (int id : g_ss.clank_props) if (id >= 0) mod.prop_hide(id, true);
        for (const baked::Cur& c : baked::s.cur) if (c.prop >= 0) mod.prop_hide(c.prop, true);
        skinned::hide(mod, skinned::s.giant_scene, true); skinned::hide(mod, skinned::s.clank, true);
    }
    if (fr.camera_valid) {   // the scene's camera, its field of view matched by distance
        openrac_camera cam = fr.camera;
        scene_fov(mod, fr.tan_half_fov);   // the scene's own field of view, as the engine sets it
        if (const char* fc = gcmod::dev_env("GC_DEBUG_FREECAM")) {   // developers: look at Giant Clank from the front, at this distance, whatever the scene's camera does
            const float dist = static_cast<float>(std::atof(fc)) > 1.0f ? static_cast<float>(std::atof(fc)) : 14.0f;
            const float ang = fr.models_yaw + (gcmod::dev_env("GC_DEBUG_FREECAMANG") ? static_cast<float>(std::atof(gcmod::dev_env("GC_DEBUG_FREECAMANG"))) : 1.2f);
            const float tgt[3] = {fr.giant_origin[0], fr.giant_origin[1], fr.giant_origin[2] + 3.5f};
            const float eye[3] = {tgt[0] + std::cos(ang) * dist, tgt[1] + std::sin(ang) * dist, tgt[2] + 2.0f};
            float f[3] = {tgt[0] - eye[0], tgt[1] - eye[1], tgt[2] - eye[2]};
            const float fl = std::sqrt(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]);
            for (float& x : f) x /= fl;
            float l[3] = {-f[1], f[0], 0.0f};
            const float ll = std::sqrt(l[0] * l[0] + l[1] * l[1]);
            l[0] /= ll; l[1] /= ll;
            const float u[3] = {f[1] * l[2] - f[2] * l[1], f[2] * l[0] - f[0] * l[2], f[0] * l[1] - f[1] * l[0]};
            for (int i = 0; i < 3; ++i) { cam.eye[i] = eye[i]; cam.forward[i] = f[i]; cam.left[i] = l[i]; cam.up[i] = u[i]; }
        }
        mod.api().camera_set(mod.handle(), &cam);
        if (gcmod::dev_env("GC_DEBUG_SCENELOG") && fr.tick % 20 == 0) {   // developers: where the scene's camera and Giant Clank are, and where the camera sees him
            const float d[3] = {fr.giant_origin[0] - cam.eye[0], fr.giant_origin[1] - cam.eye[1], fr.giant_origin[2] + 4.0f - cam.eye[2]};
            char b[400];
            std::snprintf(b, sizeof b, "scenelog t%d eye %.2f %.2f %.2f fwd %.3f %.3f %.3f left %.3f %.3f %.3f up %.3f %.3f %.3f gc %.2f %.2f %.2f yaw %.3f | gc in view: fwd %.2f left %.2f up %.2f", fr.tick, cam.eye[0], cam.eye[1], cam.eye[2], cam.forward[0], cam.forward[1], cam.forward[2], cam.left[0], cam.left[1], cam.left[2], cam.up[0], cam.up[1], cam.up[2], fr.giant_origin[0], fr.giant_origin[1], fr.giant_origin[2], fr.models_yaw, d[0] * cam.forward[0] + d[1] * cam.forward[1] + d[2] * cam.forward[2], d[0] * cam.left[0] + d[1] * cam.left[1] + d[2] * cam.left[2], d[0] * cam.up[0] + d[1] * cam.up[1] + d[2] * cam.up[2]);
            mod.info(b);
            float lo[3] = {1e9f, 1e9f, 1e9f}, hi[3] = {-1e9f, -1e9f, -1e9f};   // the extent of Giant Clank's joints in model units (x0.75 in the world)
            for (const gc::Mat4& m : fr.giant_joint_world) for (int k = 0; k < 3; ++k) { lo[k] = std::min(lo[k], m[12 + k]); hi[k] = std::max(hi[k], m[12 + k]); }
            std::snprintf(b, sizeof b, "scenelog t%d giant joints extent x %.1f..%.1f y %.1f..%.1f z %.1f..%.1f (%zu joints), root joint translation %.2f %.2f %.2f", fr.tick, lo[0], hi[0], lo[1], hi[1], lo[2], hi[2], fr.giant_joint_world.size(), fr.giant_joint_world.empty() ? 0.0f : fr.giant_joint_world[0][12], fr.giant_joint_world.empty() ? 0.0f : fr.giant_joint_world[0][13], fr.giant_joint_world.empty() ? 0.0f : fr.giant_joint_world[0][14]);
            mod.info(b);
            {   // the accumulated scale (axis lengths) and place of a few joints, to see whether the pose collapses
                std::string s;
                for (std::size_t j : {0u, 1u, 2u, 6u, 20u, 40u, 60u}) if (j < fr.giant_joint_world.size()) {
                    const gc::Mat4& m = fr.giant_joint_world[j];
                    char q[160];
                    std::snprintf(q, sizeof q, " j%zu |%.2f %.2f %.2f| at %.1f %.1f %.1f;", j, std::sqrt(m[0] * m[0] + m[1] * m[1] + m[2] * m[2]), std::sqrt(m[4] * m[4] + m[5] * m[5] + m[6] * m[6]), std::sqrt(m[8] * m[8] + m[9] * m[9] + m[10] * m[10]), m[12], m[13], m[14]);
                    s += q;
                }
                mod.info("scenelog t" + std::to_string(fr.tick) + s);
            }
            if (fr.tick == 0) {   // the model's own bind pose, for scale
                float blo = 1e9f, bhi = -1e9f;
                for (int j = 0; j < static_cast<int>(fr.giant_joint_world.size()); ++j) { const gc::Mat4& m = assets.model.bind_world(j); blo = std::min(blo, m[14]); bhi = std::max(bhi, m[14]); }
                std::snprintf(b, sizeof b, "scenelog bind pose z extent %.2f..%.2f (model units)", blo, bhi);
                mod.info(b);
            }
        }
        g_cam_set = cam;
        g_cam_set_valid = true;
        if (gcmod::dev_env("GC_DEBUG_SCENECAMBLOCK")) {   // developers (A/B): the game's own camera block written as the native cutscene writes it (apply_cutscene_camera_key: eye at 0x167440, rows at +0x210 forward, +0x220 left, +0x230 up)
            const std::uint32_t eye = mod.relocate_level(15, 0x00167440u);
            for (int i = 0; i < 3; ++i) {
                mem.write<float>(eye + 4u * i, cam.eye[i]);
                mem.write<float>(eye + 0x210u + 4u * i, cam.forward[i]);
                mem.write<float>(eye + 0x220u + 4u * i, cam.left[i]);
                mem.write<float>(eye + 0x230u + 4u * i, cam.up[i]);
            }
        }
    }
    (void)hp;
    return true;
}

// While the game loads a level or flies between planets (play phase LOADING: the load screen's own space scene, level 98) the old world's props are still
// registered with the port until the first tick of the new level, and that scene's camera draws them: a Giant Clank hung there floating (findings 118).
// Nothing of the old world may be drawn: every prop the mod has up is hidden each tick of the phase. The next level's own load resets the mod's state (body_tick).
void hide_for_loading(openrac::Mod& mod) {
    for (int id : body.props) if (id >= 0) mod.prop_hide(id, true);
    for (int id : body.rider_props) if (id >= 0) mod.prop_hide(id, true);
    for (int id : g_ss.clank_props) if (id >= 0) mod.prop_hide(id, true);
    skinned::hide(mod, skinned::s.giant_play, true);
    skinned::hide(mod, skinned::s.giant_scene, true);
    skinned::hide(mod, skinned::s.clank, true);
    skinned::hide(mod, skinned::s.rider, true);
    baked::hide(mod);
    gcmod::fx_hide_all(mod);
}

void body_tick(openrac::Mod& mod) {
    openrac_pose hp{};
    hp.size = sizeof hp;
    if (!mod.hero_pose(hp)) return;
    for (int i = 0; i < 3; ++i) hp.position[i] = mod.memory().read<float>(kHeroBase + 0x80 + 4 * i);   // where the hero IS: his moby is moved to Giant Clank's back (the rider) after each update
    const openrac_play_status st = mod.play_status();
    if (gcmod::dev_env("GC_DEBUG_RESP")) {   // developers (findings/110): the hero's state, health and Giant Clank's flags every 30 ticks, at each change and at each jump
        static int rt = 0, last_state = -999, last_hp = -999, last_giant = -1, last_dying = -1, last_cam = -1, last_ctl = -999;
        static float last_pos[3] = {0.0f, 0.0f, 0.0f};
        const auto m = mod.memory();
        const int state = m.read<std::int32_t>(kHeroBase + 0x2084), ctl = m.read<std::int32_t>(kHeroBase + 0x208C);
        const int hpv = m.read<std::int32_t>(kHeroBase + 0x22A8), vhp = m.read<std::int32_t>(kHeroBase + 0x1630);
        const int af = m.read<std::int32_t>(kHeroBase + 0xA98), ffp = m.read<std::uint8_t>(kHeroBase + 0x20B1);
        const float z = m.read<float>(kHeroBase + 0x88);
        const float dx = hp.position[0] - last_pos[0], dy = hp.position[1] - last_pos[1], dz = z - last_pos[2];
        const bool jump = dx * dx + dy * dy + dz * dz > 9.0f;
        const int cam = g_cam_set_valid ? 1 : 0;
        ++rt;
        if (rt % 30 == 0 || jump || g.hold_ticks > 0 || state != last_state || ctl != last_ctl || hpv != last_hp || (g.giant ? 1 : 0) != last_giant || (g_dying ? 1 : 0) != last_dying || cam != last_cam) {
            char b[420];
            std::snprintf(b, sizeof b, "resp t=%d%s state %d ctl %d hp %d vhp %d af %d ffp %d pos %.2f %.2f %.2f giant %d dying %d gc_hp %.1f cam %d loads %u hold %d latch %d",
                          rt, jump ? " JUMP" : "", state, ctl, hpv, vhp, af, ffp, hp.position[0], hp.position[1], z, g.giant ? 1 : 0, g_dying ? 1 : 0, g_gc_hp, cam, static_cast<unsigned>(st.loads), g.hold_ticks, g.combo_latched ? 1 : 0);
            mod.info(b);
        }
        last_state = state; last_ctl = ctl; last_hp = hpv; last_giant = g.giant ? 1 : 0; last_dying = g_dying ? 1 : 0; last_cam = cam;
        last_pos[0] = hp.position[0]; last_pos[1] = hp.position[1]; last_pos[2] = z;
    }
    if (st.loads != body.loads) {
        if (g_ss.active && g_ss.loads != st.loads) {
            // The renderer has already retired the old world's props. Their ids
            // and camera block can now refer to the new world.
            assets.scene.end();
            g_ss = {};
            g_fov_set = false;
            g_cam_set_valid = false;
            mod.api().camera_set(mod.handle(), nullptr);
        }
        if (g_board_after_shrink != st.loads) g_board_after_shrink = ~0u;
        g_vendor_near = 0;
        g_vendor_open_req = false;
        g_vendor_resume = false;
        gcmod::sounds_transform_stop(mod);
        gcmod::lag::event("level loaded (play status loads " + std::to_string(st.loads) + ")");   // LAGFIX (research/findings/52)
        if (body.loads != ~0u) { g.giant = false; g_dying = false; g_gc_hp = kGiantHp; body.grow = 0.0f; }   // playtest 8: no shrinking animation on the new life   // a new level (or a new life): Ratchet again
        // findings/110: a hold that began before the reload (the fall into an abyss, a death) does not carry over: the combo must be let go and pressed again
        g.hold_ticks = 0;
        g.combo_latched = true;
        body.props.clear();
        body.rider_props.clear();
        baked::level_changed();
        skinned::level_changed();   // SKIN
        for (int& l : body.lights) l = -1;
        body.hero_slot = -1;
        body.rider = -1;
        body.hidden_hero = false;
        // The new hero already has native values. Discard previous-world restoration state.
        g_hero_hidden_by_mod = false;
        g_speed_applied = false;
        g_mechanics_off = false;
        g_blob = BlobPatch{};
        g_capsule = CapsuleState{};
        g_ledge_climb = LedgeClimb{};
        g_prev_vz = 0.0f;
        g_cross_launch = false;
        reset_giant_animation();
        body.loads = st.loads;
        gcmod::hudgfx_reset();
        gcmod::fx_reset();
        gcmod::ammo_view_forget();
        // TRIFX begin: a new level starts with the engine's charge tint off
        gcmod::combat_tri_clear(mod);
        gcmod::blast_native_clear(mod);   // the game's blast moby goes with the level (findings/87)
        // TRIFX end
    }
    if (body.hero_slot < 0) {  // the hero's moby: class 0 at his place
        float best = 1e30f;
        for (const openrac_moby& m : mod.moby_list()) {
            if (m.oclass != 0) continue;
            const float dx = m.position[0] - hp.position[0], dy = m.position[1] - hp.position[1], dz = m.position[2] - hp.position[2];
            const float d = dx * dx + dy * dy + dz * dz;
            if (d < best) { best = d; body.hero_slot = m.slot; }
        }
        if (body.hero_slot >= 0) mod.info("hero moby slot " + std::to_string(body.hero_slot));
    }
    const bool scene_playing = scene_tick(mod, hp);
    giant_camera(mod, hp, gcmod::dev_env("GC_DEBUG_MODCAM") && g.giant && !g_dying && !scene_playing && !gcmod::dev_env("GC_DEBUG_CAMFIX") && !gcmod::dev_env("GC_DEBUG_CAMSET"));
    // BEEPROBE begin (research 37-bees; developers only, GC_DEBUG_BEES). Every tick: the bee-class mobys within 40 units of Ratchet with their
    // AI state, the amoeboid fields (AmoeboidVars offsets) and the hits posted to him. GC_DEBUG_BEES_CLASS=572,866 sets the classes (default
    // 572,577,815,865,866). GC_DEBUG_BEES_TP=x,y,z,tick puts Ratchet's feet (hero struct +0x80..+0x88) there at that tick.
    if (gcmod::dev_env("GC_DEBUG_BEES")) {
        static int bt = 0;
        static int lines = 0;
        static int tp_at = -1;
        static float tp[3] = {0.0f, 0.0f, 0.0f};
        static bool parsed = false, dumped = false;
        static std::vector<int> classes;
        static std::int32_t last_hits = -1, last_hp = -1;
        static int last_hslot = -2;
        ++bt;
        if (!parsed) {
            parsed = true;
            classes = {572, 577, 815, 865, 866};
            if (const char* ce = gcmod::dev_env("GC_DEBUG_BEES_CLASS")) {
                classes.clear();
                const std::string s(ce);
                std::size_t p = 0;
                while (p < s.size()) {
                    std::size_t q = s.find(',', p);
                    if (q == std::string::npos) q = s.size();
                    classes.push_back(std::atoi(s.substr(p, q - p).c_str()));
                    p = q + 1;
                }
            }
            if (const char* te = gcmod::dev_env("GC_DEBUG_BEES_TP")) {
                int f = -1;
                if (std::sscanf(te, "%f,%f,%f,%d", &tp[0], &tp[1], &tp[2], &f) == 4) tp_at = f;
            }
        }
        const auto mem = mod.memory();
        static const int tp_rep = gcmod::dev_env("GC_DEBUG_BEES_TPREP") ? std::atoi(gcmod::dev_env("GC_DEBUG_BEES_TPREP")) : 0;   // developers: put the feet there again every N ticks after the first
        if (tp_at >= 0 && (bt == tp_at || (tp_rep > 0 && bt > tp_at && (bt - tp_at) % tp_rep == 0))) {
            for (int i = 0; i < 3; ++i) mem.write<float>(kHeroBase + 0x80 + 4 * i, tp[i]);
            char tb[160];
            std::snprintf(tb, sizeof tb, "beeprobe t%d: Ratchet's feet set to %.2f %.2f %.2f", bt, tp[0], tp[1], tp[2]);
            mod.info(tb);
        }
        const std::uint32_t hm = mem.read<std::uint32_t>(kHeroBase + 0x2080);
        if (hm && mod.moby_slot_of(hm) >= 0 && lines < 60000) {
            float feet[3], org[3];
            for (int i = 0; i < 3; ++i) {
                feet[i] = mem.read<float>(kHeroBase + 0x80 + 4 * i);
                org[i] = mem.read<float>(hm + 0x10 + 4 * i);   // the hit gates use the hero moby's origin (moby +0x10)
            }
            const std::int32_t hits = mem.read<std::int32_t>(0x15EFA8);   // hero_hit_count (D_0015EFA8)
            const std::int32_t hp = mem.read<std::int32_t>(kHeroBase + 0x1630);   // vehicle_hp
            const int hslot = mem.read<std::uint8_t>(hm + 0xA4);   // the hero moby's hit_slot (0xFF none)
            const int vmode = mem.read<std::uint8_t>(kHeroBase + 0x20A4);
            const std::int32_t inv = mem.read<std::int32_t>(kHeroBase + 0x1C0);   // invulnerable_frames (27-enemy-reach section 2)
            char b[520];
            if (bt % 10 == 0 || hits != last_hits || hp != last_hp) {
                std::snprintf(b, sizeof b, "beeprobe t%d hero feet %.2f %.2f %.2f origin %.2f %.2f %.2f vmode %d vehicle_hp %d gc_hp %.1f hero_hit_count %d (was %d) hslot %d inv %d giant %d",
                              bt, feet[0], feet[1], feet[2], org[0], org[1], org[2], vmode, static_cast<int>(hp), static_cast<double>(g_gc_hp), static_cast<int>(hits), static_cast<int>(last_hits), hslot, static_cast<int>(inv), g.giant ? 1 : 0);
                mod.info(b);
                ++lines;
            }
            if (hits != last_hits && last_hits >= 0) {   // hero_hit_count rose: the ring records that name him as victim (the newest is the hit)
                for (int i = 0; i < 64; ++i) {
                    const std::uint32_t r = 0x178200u + static_cast<std::uint32_t>(i) * 0x40u;
                    if (mem.read<std::uint32_t>(r + 0x34) != hm) continue;
                    const std::uint32_t att = mem.read<std::uint32_t>(r + 0x20);
                    const float ax = att ? mem.read<float>(att + 0x10) : 0.0f, ay = att ? mem.read<float>(att + 0x14) : 0.0f, az = att ? mem.read<float>(att + 0x18) : 0.0f;
                    char rb[320];
                    std::snprintf(rb, sizeof rb, "beeprobe t%d RING entry %d attacker 0x%X class %d mask 0x%X damage %.2f | attacker-feet xy %.2f dz %.2f | hits now %d",
                                  bt, i, static_cast<unsigned>(att), att ? static_cast<int>(mem.read<std::uint16_t>(att + 0xA6)) : -1, static_cast<unsigned>(mem.read<std::uint32_t>(r + 0x24)),
                                  static_cast<double>(mem.read<float>(r + 0x2C)), static_cast<double>(std::sqrt((ax - feet[0]) * (ax - feet[0]) + (ay - feet[1]) * (ay - feet[1]))), static_cast<double>(az - feet[2]), static_cast<int>(hits));
                    mod.info(rb);
                    ++lines;
                }
            }
            last_hits = hits;
            last_hp = hp;
            if (hslot != last_hslot && hslot != 0xFF) {   // a hit posted to the hero: its record in the ring (D_L00_00178200, 0x40 each), victim checked
                const std::uint32_t r = 0x178200u + static_cast<std::uint32_t>(hslot) * 0x40u;
                const std::uint32_t att = mem.read<std::uint32_t>(r + 0x20);
                const std::uint32_t mask = mem.read<std::uint32_t>(r + 0x24);
                const float dmg = mem.read<float>(r + 0x2C);
                const std::uint32_t vic = mem.read<std::uint32_t>(r + 0x34);
                int acls = -1;
                float ap[3] = {0.0f, 0.0f, 0.0f};
                if (att) {
                    acls = mem.read<std::uint16_t>(att + 0xA6);
                    for (int i = 0; i < 3; ++i) ap[i] = mem.read<float>(att + 0x10 + 4 * i);
                }
                std::snprintf(b, sizeof b, "beeprobe t%d HIT slot %d attacker 0x%X class %d mask 0x%X damage %.2f victim 0x%X (hero 0x%X) attacker-feet xy %.2f dz %.2f attacker-origin xy %.2f dz %.2f",
                              bt, hslot, static_cast<unsigned>(att), acls, static_cast<unsigned>(mask), static_cast<double>(dmg), static_cast<unsigned>(vic), static_cast<unsigned>(hm),
                              static_cast<double>(std::sqrt((ap[0] - feet[0]) * (ap[0] - feet[0]) + (ap[1] - feet[1]) * (ap[1] - feet[1]))), static_cast<double>(ap[2] - feet[2]),
                              static_cast<double>(std::sqrt((ap[0] - org[0]) * (ap[0] - org[0]) + (ap[1] - org[1]) * (ap[1] - org[1]))), static_cast<double>(ap[2] - org[2]));
                mod.info(b);
                ++lines;
            }
            last_hslot = hslot;
            const auto list = mod.moby_list2();
            if (!dumped && bt == 120) {   // once: each beehive's group id (its spawner vars, src_id at pvars+0) and the classes of the mobys whose group byte (moby +0x21) is that id
                dumped = true;
                for (const openrac_moby2& h : list) {
                    if (h.oclass != 815) continue;
                    const std::uint32_t ha = hm + static_cast<std::uint32_t>(h.slot) * 0x100u;
                    const std::uint32_t hpv = mem.read<std::uint32_t>(ha + 0x78);
                    const std::int32_t src = hpv ? mem.read<std::int32_t>(hpv) : -9;
                    const std::int32_t cnt = hpv ? mem.read<std::int32_t>(hpv + 8) : -9;
                    std::string members;
                    std::vector<std::pair<int, int>> tally;
                    for (const openrac_moby2& m : list) {
                        const std::uint32_t ma = hm + static_cast<std::uint32_t>(m.slot) * 0x100u;
                        if (mem.read<std::uint8_t>(ma + 0x21) != static_cast<std::uint8_t>(src)) continue;
                        bool found = false;
                        for (auto& t : tally) if (t.first == m.oclass) { ++t.second; found = true; }
                        if (!found) tally.push_back({m.oclass, 1});
                    }
                    for (const auto& t : tally) members += " class " + std::to_string(t.first) + " x" + std::to_string(t.second) + ";";
                    char hb[400];
                    std::snprintf(hb, sizeof hb, "beeprobe hive slot %d at %.2f %.2f %.2f: src_id %d count %d; group members:%s", h.slot, h.position[0], h.position[1], h.position[2], static_cast<int>(src), static_cast<int>(cnt), members.c_str());
                    mod.info(hb);
                    ++lines;
                }
            }
            for (const openrac_moby2& m : list) {
                bool bee = false;
                for (int c : classes) if (c == m.oclass) bee = true;
                if (!bee) continue;
                const float fx = m.position[0] - feet[0], fy = m.position[1] - feet[1], fz = m.position[2] - feet[2];
                const float ox = m.position[0] - org[0], oy = m.position[1] - org[1], oz = m.position[2] - org[2];
                const float fxy = std::sqrt(fx * fx + fy * fy), oxy = std::sqrt(ox * ox + oy * oy);
                if (fxy > 40.0f && oxy > 40.0f) continue;
                const std::uint32_t a = hm + static_cast<std::uint32_t>(m.slot) * 0x100u;
                const int acls = mem.read<std::uint16_t>(a + 0xA6);
                const float yaw = mem.read<float>(a + 0x48);   // rot.z
                const float want = std::atan2(org[0] - m.position[0], org[1] - m.position[1]);   // the game's fast_atan2(dx, dy) toward the hero's origin
                float dyaw = yaw - want;
                while (dyaw > 3.14159265f) dyaw -= 6.2831853f;
                while (dyaw < -3.14159265f) dyaw += 6.2831853f;
                const std::uint32_t pv = mem.read<std::uint32_t>(a + 0x78);
                std::string amoeboid;
                if (pv && (acls == 572 || acls == 865 || acls == 866)) {   // AmoeboidVars (water_pool_and_sand_mouse.c:78)
                    char q[320];
                    std::snprintf(q, sizeof q, " | amoeboid: mode %d timer %d target 0x%X (hero %d) home %.2f %.2f %.2f leash 0x228 %.2f homez 0x1C8 %.2f size %.2f health %.2f flag230 %d move_ctl %d",
                                  mem.read<std::int32_t>(pv + 0x204), mem.read<std::int32_t>(pv + 0x22C), static_cast<unsigned>(mem.read<std::uint32_t>(pv + 0x200)), mem.read<std::uint32_t>(pv + 0x200) == hm ? 1 : 0,
                                  static_cast<double>(mem.read<float>(pv + 0x210)), static_cast<double>(mem.read<float>(pv + 0x214)), static_cast<double>(mem.read<float>(pv + 0x218)),
                                  static_cast<double>(mem.read<float>(pv + 0x228)), static_cast<double>(mem.read<float>(pv + 0x1C8)), static_cast<double>(mem.read<float>(pv + 0x250)),
                                  static_cast<double>(mem.read<float>(pv + 0x20)), mem.read<std::int32_t>(pv + 0x230), mem.read<std::int32_t>(pv + 0x170));
                    amoeboid = q;
                }
                char c[700];
                std::snprintf(c, sizeof c, "beeprobe t%d bee slot %d class %d%s state %u seq %u prev %u frame %u anim_time %.2f speed %.2f aflags 0x%X flags 0x%X vis %u grp %u hit_slot %u | feet xy %.2f dz %.2f | origin xy %.2f dz %.2f | yaw %.1f to origin %.1f diff %.1f | pos %.2f %.2f %.2f%s",
                              bt, m.slot, static_cast<int>(m.oclass), acls == m.oclass ? "" : " (MISMATCH)", static_cast<unsigned>(mem.read<std::uint8_t>(a + 0x20)),
                              static_cast<unsigned>(mem.read<std::uint8_t>(a + 0x52)), static_cast<unsigned>(mem.read<std::uint8_t>(a + 0x53)), static_cast<unsigned>(mem.read<std::uint8_t>(a + 0x50)),
                              static_cast<double>(mem.read<float>(a + 0x54)), static_cast<double>(mem.read<float>(a + 0x58)), static_cast<unsigned>(mem.read<std::uint8_t>(a + 0x70)),
                              static_cast<unsigned>(mem.read<std::uint16_t>(a + 0x34)), static_cast<unsigned>(mem.read<std::uint8_t>(a + 0x31)), static_cast<unsigned>(mem.read<std::uint8_t>(a + 0x21)),
                              static_cast<unsigned>(mem.read<std::uint8_t>(a + 0xA4)), static_cast<double>(fxy), static_cast<double>(fz), static_cast<double>(oxy), static_cast<double>(oz),
                              static_cast<double>(yaw * 57.29578f), static_cast<double>(want * 57.29578f), static_cast<double>(dyaw * 57.29578f),
                              static_cast<double>(m.position[0]), static_cast<double>(m.position[1]), static_cast<double>(m.position[2]), amoeboid.c_str());
                mod.info(c);
                ++lines;
            }
        }
    }
    // BEEPROBE end
    {   // Giant Clank's own HUD: the gauge, the ammunition icons and, while the Triangle attack charges, the red veil over the picture
        draw_distance_tick(mod, g.giant && !g_dying);
        blob_patch(mod, g.giant && !g_dying && !scene_playing);
        float veil[4];
        gcmod::combat_screen_tint(veil);
        const bool inf = gcmod::S.infinite_ammo;
        // In-play ammo boxes: the game's own weapon ammo element (hud_icons.cpp), showing renders of our two ammunition models: the HUD arena gets their keys
        // (0xEAB0 / 0xEAB1) while Giant Clank is on, and the element is queued once they are in.
        // Not while a menu is up (playtest 8): the pause menu re-links the HUD banks and our pictures came back as black squares after it; the keys go out
        // when it opens and come back when it closes (the vendor asks for them itself while it is open).
        const auto mem = mod.memory();
        const bool hud_field = st.phase == OPENRAC_PLAY_PLAYING && !g_dying &&
            mem.read<std::int32_t>(kHeroBase + 0x22A8) > 0 &&
            mem.read<std::uint8_t>(kHeroBase + 0x20B1) == 0;
        {   // evidence for the river (playtest 15): the game's fall-fade flag staying on while he lives (swimmable water keeps him in the fall animation), and a scene starting then
            static int stuck = 0;
            static bool scene_was = false;
            const bool fade_alive = st.phase == OPENRAC_PLAY_PLAYING && mem.read<std::uint8_t>(kHeroBase + 0x20B1) != 0 && mem.read<std::int32_t>(kHeroBase + 0x22A8) > 0;
            const auto where = [&] { return " at " + std::to_string(mem.read<float>(kHeroBase + 0x80)) + ", " + std::to_string(mem.read<float>(kHeroBase + 0x84)) + ", " + std::to_string(mem.read<float>(kHeroBase + 0x88)) + ", item in hand " + std::to_string(mem.read<std::int32_t>(kHeroBase + 0x10B8)) + ", giant " + std::to_string(g.giant ? 1 : 0); };
            if (fade_alive) { if (++stuck == 60) mod.info("RIVER: the fall-fade flag has stayed on for a second while he lives" + where()); }
            else { if (stuck >= 60) mod.info("RIVER: the fall-fade flag cleared after " + std::to_string(stuck) + " ticks" + where()); stuck = 0; }
            if (scene_playing && !scene_was && stuck > 0) mod.info("RIVER: a scene started with the fall-fade flag on (" + std::to_string(stuck) + " ticks)" + where());
            scene_was = scene_playing;
        }
        const bool hud_play = hud_field && g.giant && !scene_playing;
        const bool native_giant = native_giant_active(mod);   // the game's own Giant Clank: its HUD is the game's, nothing of the mod's is put in the arena
        const bool ratchet_charges = hud_field && !inf && !g.giant && gcmod::W.owned && !scene_playing && !native_giant;
        const bool native_charge_held =
            mod.memory().read<std::int32_t>(kHeroBase + 0x10B8) == gcmod::kItemGiantClank;
        // the port shows the charges while the weapon is held, and only then (playtest 12)
        // The weapon's own native HUD (the port draws item 36's charges while it is held, key 0xEAB2) needs the key in the arena for as long as it is
        // drawn, scenes included, or it draws whatever tile the level has at that slot (playtest 12: a chicken icon during the transformation).
        const bool charge_key_needed = hud_field && native_charge_held && g_boarded_loads != st.loads && !native_giant;
        gcmod::hud_icons_play_wanted(hud_play || ratchet_charges || charge_key_needed);
        gcmod::hud_native_ammo_update(mod, hud_play && !inf, false);
        const int overlay_charges = -1;
        gcmod::hudgfx_draw(mod, std::max(0.0f, g_gc_hp) / kGiantHp, inf ? gcmod::S.max_rockets : gcmod::ammo_count(mod, 1), gcmod::S.max_rockets, inf ? gcmod::S.max_cannon : gcmod::ammo_count(mod, 0), gcmod::S.max_cannon,
                           g.giant && !g_dying && !scene_playing, gcmod::combat_cooling(), veil,
                           g_cam_set_valid ? &g_cam_set : nullptr, overlay_charges);
        {   // the effects' particles face the camera drawn this tick
            openrac_camera ec{};
            ec.size = sizeof ec;
            if (g_cam_set_valid) ec = g_cam_set; else if (mod.api().camera_view(&ec) != OPENRAC_HOOK_OK) ec.size = 0;
            if (ec.size) gcmod::fx_tick(mod, ec);
        }
    }
    {   // the transformation: Giant Clank grows in (and out) over about 0.7 seconds
        const float step = 1.0f / (0.7f * gcmod::D.ticks_per_second);
        body.grow = g.giant ? std::min(1.0f, body.grow + step) : std::max(0.0f, body.grow - step);
    }
    if (!scene_playing && (g.giant || body.grow > 0.0f)) {
        if (body.arm_point_joint[0] < 0 && assets.ready && assets.model.joint_count() > 72) {
            // Native punches and rockets both query attachment points 3 and 4. The exported rig puts them at joints 52 and 72.
            // Found at tick 1847 by matching the joint world against native joints 3 and 4 (joint 52 within 0.001, joint 72 within 0.002; findings/86 round 8)
            body.arm_point_joint[0] = 52;
            body.arm_point_joint[1] = 72;
            mod.info("rocket pods: joints " + std::to_string(body.arm_point_joint[0]) + " and " + std::to_string(body.arm_point_joint[1]));
        }
        const bool sk_play = skinned::giant_on(mod);   // SKIN: Giant Clank as one skinned prop (the rigid parts below are the fallback)
        if (!sk_play && body.props.empty() && assets.ready) {
            for (int joint : assets.part_joints) {
                char path[64];
                std::snprintf(path, sizeof path, joint >= 1000 ? "gc/mobys/glow_%03d.glb" : "gc/mobys/part_%03d.glb", joint % 1000);
                const int id = gcmod::lag::created(path, mod.prop_create(path));   // LAGFIX (research/findings/52): probe note
                if (id < 0) mod.warn(std::string("cannot create the prop ") + path);
                body.props.push_back(id);
            }
            mod.info("created " + std::to_string(body.props.size()) + " model parts");
        }
        if (sk_play || !body.props.empty()) {  // choose the clip from what Ratchet's body does, then pose every part
            const auto mem = mod.memory();
            const float speed = mem.read<float>(kHeroBase + 0x160);                         // speed_xy, units per tick
            const float ground_gap = mem.read<float>(kHeroBase + 0x88) - mem.read<float>(kHeroBase + 0x2A8);   // his height above the ground point under him
            {   // the game's Cross jump (findings/89; native hero_hud_and_actions.c case 94). A Cross press on the ground, in the game's jump state, takes the
                // native, each tick past the apex the hit at his feet (the game's MobySphereHitDirectional); the touchdown is
                // the game's own rail_land_frames == 1: the touchdown sphere and the camera shake of that tick. The state ends past rail 13.
                static bool cross_air = false;
                const std::int32_t st = mem.read<std::int32_t>(kHeroBase + 0x2084);
                const std::int32_t rail = mem.read<std::int32_t>(kHeroBase + 0x418);
                const std::int16_t past = mem.read<std::int16_t>(kHeroBase + 0x41E);
                if (gcmod::g_cross_edge && !cross_air && ground_gap < 0.6f && st == 0x7) {   // 0x7: the game's jump state
                    cross_air = true;
                    g_cross_launch = true;
                    // The native Cross launch (hero_idle_animation.c, state 0x5E; the common jump entry first): these values replace
                    // Ratchet's at the press, so hero_integrate_velocity makes the native impulse sqrt(2 * jump_gravity * unk430)
                    // at takeoff 19, the native apex and touchdown, with no animation-driven term. g = g_frame_time (1/60 s).
                    const float g = 0.01666666753590106964111328125f, g2 = 0.000277777784503996372222900390625f;
                    auto put = [&](openrac::gaddr off, auto v) { mem.write<decltype(v)>(kHeroBase + off, v); };
                    put(0x3E8, std::int32_t{-1});            // unk3E8
                    put(0x3F8, g2 * 50.0f);                  // fall_gravity
                    put(0x414, g * 4.3633232f);              // air_turn_rate
                    put(0x418, std::int32_t{0});             // rail_land_frames
                    put(0x41C, std::int16_t{0});             // velocity_keys_active
                    put(0x41E, std::int16_t{0});             // past_jump_apex
                    put(0x420, std::int32_t{19});            // takeoff_frame (scale_ticks(0x13))
                    put(0x424, g * 4.0f);                    // air_stick_speed
                    put(0x428, 0.0f);                        // unk428 (the pending impulse)
                    put(0x42C, 0.0f);                        // unk42C
                    put(0x430, 4.2f);                        // unk430 (ramps to unk48C while the jump is held)
                    put(0x434, 0.6f);                        // unk434
                    // 0x440/0x444/0x448/0x494 (the jump's animation frames and retime) are NOT written: they belong to the animation of the moby that runs the state, and that is Ratchet's
                    // hidden one (his jump sequence is shorter than Giant Clank's 77-frame clip). jump_land_anim_frame 40 made set_hero_animation(seq, 42, ...) read past the sequence's frames
                    // on an early landing and crash in compute_interpolated_record_value (level 8, 2026-11-23).
                    put(0x480, g2 * 20.0f);                  // air_speed_step_up
                    put(0x484, g2 * 11.0f);                  // jump_decel
                    put(0x488, 4.2f);                        // jump_height_start
                    put(0x48C, 4.3f);                        // unk48C
                    put(0x490, 2.5f);                        // fall_start_distance
                    put(0x498, std::int16_t{15});            // unk498 (scale_ticks(0xF))
                    put(0x49A, std::int16_t{80});            // jump_max_frames (scale_ticks(0x50))
                    put(0x4A0, g2 * 30.0f);                  // jump_gravity
                    put(0x4A6, std::int16_t{0});             // unk4A6
                    put(0x4AA, std::int16_t{70});            // fall_delay_frames (scale_ticks(0x46))
                    put(0x22B4, std::int32_t{0});            // unk22B4
                }
                if (cross_air) {
                    const float feet[3] = {hp.position[0], hp.position[1], mem.read<float>(kHeroBase + 0x2A8)};
                    if (past != 0) gcmod::combat_descent(mod, feet);
                    if (rail == 1) {
                        const float at[3] = {feet[0], feet[1], feet[2] + 0.2f};
                        gcmod::combat_landing(mod, at);
                    }
                    if (rail > 13 || st != 0x7) {
                        cross_air = false;
                        g_cross_launch = false;
                    }
                }
            }
            static float s_prev_z = 0.0f;
            const float zhero = mem.read<float>(kHeroBase + 0x88);
            const float vz = zhero - s_prev_z;
            s_prev_z = zhero;
            {   // playtest 9: a landing after a fall (a ledge, a high jump that was not the Cross jump) has the game's touchdown too: the sphere and the camera shake
                static bool s_air = false;
                static float s_peak = 0.0f;
                static int s_air_ticks = 0;
                if (ground_gap > 1.0f) {
                    if (!s_air) { s_air = true; s_peak = zhero; s_air_ticks = 0; }
                    s_peak = std::max(s_peak, zhero);
                    ++s_air_ticks;
                } else if (s_air && ground_gap <= 0.6f) {
                    s_air = false;
                    if (!g_cross_launch && !g_dying && s_peak - zhero >= 3.0f && s_air_ticks >= 12) {
                        const float at[3] = {hp.position[0], hp.position[1], mem.read<float>(kHeroBase + 0x2A8) + 0.2f};
                        gcmod::combat_landing(mod, at);
                        if (gcmod::dev_env("GC_DEBUG_LANDING")) mod.info("landing after a fall of " + std::to_string(s_peak - zhero) + " in " + std::to_string(s_air_ticks) + " ticks");
                    }
                }
            }
            int want = ground_gap > 2.5f ? (vz > 0.02f ? 4 : 5) : (speed > 0.02f ? 3 : 0);   // in the air: the jump clip rising (his jump is the game's clip 4), the fall clip falling   // the game's rule: fall (5) when the ground is more than 2.5 below                                // the game's idle 0, walk 3, fall 5
            if (vz > 0.04f && ground_gap > 0.2f && ground_gap <= 2.5f) want = 4;   // a jump's rise, even a low one
            if (body.action_ticks > 0) { --body.action_ticks; want = body.action_clip; }
            if (g_dying) want = kClipDeath;
            if (want != body.clip) { body.clip = want; body.anim_time = 0.0f; body.prev_anim_key = -1.0f; }
            const float rate = (want == 3 && body.action_ticks <= 0) ? std::max(0.75f, speed * 8.0f) : 1.0f;   // the game's own playback speed rule
            const int blast_age = want == 12 ? gcmod::combat_blast_age() : -1;
            constexpr float blast_blend_ticks = 8.0f;
            float blast_blend_weight = 1.0f;
            if (blast_age >= 0) {
                // Quartu blends into sequence 12 over eight ticks. Its eight keys
                // advance 1/16 per 60 Hz charge tick and 1/8 from release (age 86).
                const float age = blast_age * 60.0f / g.ticks_per_second;
                blast_blend_weight = std::min(1.0f, age / blast_blend_ticks);
                const float key = std::max(0.0f, std::min(age, 85.0f) - blast_blend_ticks) / 16.0f
                                + std::max(0.0f, age - 85.0f) / 8.0f;
                body.anim_time = key * assets.model.clip_duration(want) / 7.0f;
            } else {
                body.anim_time += rate / g.ticks_per_second;
            }
            if (!g_dying || !g_death_fired) {   // the game plays class sounds from triggers inside the animation: the same, at the same clip times
                const float cdur = assets.model.clip_duration(body.clip);
                if (body.clip >= 9 && body.clip <= 11) {   // the Square's punches: the native sound keys run on the key time, 1 + 0.25 a tick from the clip's start (findings/89, census)
                    if (body.grow >= 1.0f) {
                        const float frames = body.clip == 11 ? 15.0f : 13.0f;
                        const float ticks_in = std::round(body.anim_time * static_cast<float>(g.ticks_per_second));   // whole ticks: the float clock drifts a hair under a key
                        const float kt = (body.clip == 11 ? 3.0f : 1.0f) + 0.25f * ticks_in;
                        gcmod::sounds_clip_tick(mod, body.clip, body.prev_anim_key, kt, frames, static_cast<int>(frames));
                        body.prev_anim_key = kt;
                    }
                } else if (cdur > 0.0f && body.grow >= 1.0f) {
                    const float tcl = body.clip == kClipDeath ? std::min(body.anim_time, cdur) : std::fmod(body.anim_time, cdur);
                    gcmod::sounds_clip_tick(mod, body.clip, body.prev_anim_key, tcl, cdur, 0);
                    // Quartu's run shakes on frames 0 and 30. The native
                    // clock advances two frame units per key of sequence 3.
                    const float step = cdur * (15.0f / 23.0f);
                    if (body.clip == 3 && g.giant && !g_dying &&
                        st.phase == OPENRAC_PLAY_PLAYING && body.prev_anim_key >= 0.0f &&
                        (tcl < body.prev_anim_key || (body.prev_anim_key <= step && tcl > step)) &&
                        !gcmod::dev_env("GC_DEBUG_NOSHAKE")) {
                        const bool applied = mod.camera_shake(0, 0.1f, 20);
                        gcmod::parity_note("camera_shake quartu step", applied);
                        if (gcmod::dev_env("GC_DEBUG_COMBAT"))
                            mod.info(applied ? "Quartu step shake applied" : "Quartu step shake unavailable");
                    }
                    body.prev_anim_key = tcl;
                }
            }
            if (g_dying) {   // the death plays once and holds its last pose; then the game kills Ratchet in its own way
                const float dur = assets.model.clip_duration(kClipDeath);
                if (body.anim_time >= dur) {
                    body.anim_time = dur - 0.001f;
                    if (!g_death_fired) {
                        // findings/110: hero_hurt takes at most 1 hit point a call (hero_change_health): Ratchet's health goes to 0 in a few calls, then the game's own death runs
                        g_death_fired = true;
                        int left = 1;
                        g_killing_hero = true;
                        for (int i = 0; i < 16 && left > 0; ++i) left = mod.api().hero_hurt(mod.handle(), 9999);
                        g_killing_hero = false;
                        mod.info("Giant Clank: death, Ratchet falls (health " + std::to_string(left) + ")");
                    }
                }
            }
            std::vector<gc::Mat4>& joint_world = body.jw;
            if (blast_blend_weight < 1.0f) {
                assets.model.evaluate_blend(body.blast_from_clip, body.blast_from_time,
                                            body.clip, body.anim_time, blast_blend_weight, joint_world);
            } else {
                assets.model.evaluate(body.clip, body.anim_time, joint_world);
            }
            const float c = std::cos(hp.rotation[2]), s = std::sin(hp.rotation[2]);
            // model -> world: yaw about Z, the moby scale 0.75, the hero's place (column-major)
            const float k = 0.75f * std::max(0.02f, body.grow);
            if (sk_play) {   // SKIN: the placement is the rigid parts' matrix without the joint's; the body's 0.72 tint is in the mesh's vertex colours (the head's joints keep 1)
                float m[16];
                skinned::placement(m, c, s, k, hp.position);
                const float tint[4] = {1.0f, 1.0f, 1.0f, 1.0f};
                if (gcmod::dev_env("GC_DEBUG_NOMODEL")) skinned::hide(mod, skinned::s.giant_play, true);
                else if (!skinned::put(mod, skinned::s.giant_play, kSkinGiantPlay, assets.model, joint_world, m, tint)) { /* the prop cannot be made: the next tick makes the rigid parts */ }
            }
            for (std::size_t i = 0; !sk_play && i < body.props.size(); ++i) {
                if (body.props[i] < 0) continue;
                const int pj = assets.part_joints[i];
                const gc::Mat4& jw = joint_world[static_cast<std::size_t>(pj % 1000)];
                float m[16];
                for (int col = 0; col < 4; ++col) {
                    const float x = jw[col * 4 + 0], y = jw[col * 4 + 1], z = jw[col * 4 + 2], w = jw[col * 4 + 3];
                    m[col * 4 + 0] = (c * x - s * y) * k;
                    m[col * 4 + 1] = (s * x + c * y) * k;
                    m[col * 4 + 2] = z * k;
                    m[col * 4 + 3] = w;
                }
                m[12] = (c * jw[12] - s * jw[13]) * k + hp.position[0];
                m[13] = (s * jw[12] + c * jw[13]) * k + hp.position[1];
                m[14] = jw[14] * k + hp.position[2];
                mod.prop_hide(body.props[i], gcmod::dev_env("GC_DEBUG_NOMODEL") != nullptr);
                // The game lights his body with the level's light on his own moby; a prop is lit more brightly (measured: native torso about 0.7 of
                // the prop's brightness in the same view), so the body parts take that factor. The head (eyes, antenna) is left as it is.
                const bool head = pj == 11 || pj == 14 || pj == 15;
                const float tint[4] = {head ? 1.0f : 0.72f, head ? 1.0f : 0.72f, head ? 1.0f : 0.72f, 1.0f};
                mod.prop_pose(body.props[i], m, tint, OPENRAC_PROP_OPAQUE);
            }
        }
        {   // Ratchet on his back: posed from this frame's joints (see the Hero_Update hook, where only the hide is done)
            const bool native_cling_f = (mod.play_status().level == 15 || mod.play_status().level == 18) && gcmod::dev_env("GC_DEBUG_NATIVE_RIDER") != nullptr;
            if (g.giant && !g_dying && !native_cling_f && !g_ss.active && !body.jw.empty())
                pose_rider_props(mod, body.jw, mod.memory().read<float>(kHeroBase + 0x98), true);
        }
        const float yaw = hp.rotation[2];
        if (g.giant && !g_dying && body.grow >= 1.0f && !body.jw.empty()) {  // his attacks
            gcmod::Frame fr;
            for (int i = 0; i < 3; ++i) fr.pos[i] = hp.position[i];
            fr.yaw = yaw;
            fr.hero_slot = body.hero_slot;
            fr.have_arm_points = body.arm_point_joint[0] >= 0 && body.arm_point_joint[1] >= 0;
            if (fr.have_arm_points) {
                const float c = std::cos(yaw), s = std::sin(yaw);
                for (int side = 0; side < 2; ++side) {
                    const gc::Mat4& m = body.jw[static_cast<std::size_t>(body.arm_point_joint[side])];
                    fr.arm_points[side][0] = hp.position[0] + (c * m[12] - s * m[13]) * 0.75f;
                    fr.arm_points[side][1] = hp.position[1] + (s * m[12] + c * m[13]) * 0.75f;
                    fr.arm_points[side][2] = hp.position[2] + m[14] * 0.75f;
                }
            }
            int ticks = 0;
            if (gcmod::dev_env("GC_PART_LOG")) mod.info("PHASE tick=" + std::to_string(gcmod::fx_clock_now()) + " phase=" + std::to_string(st.phase));   // developers: the play phase each tick (a particle_spawn is refused unless PLAYING)
            const int clip = gcmod::combat_tick(mod, fr, &ticks);
            if (clip >= 0 && !assets.model.clip_name(clip).empty()) {
                if (clip == 12) {
                    body.blast_from_clip = body.clip;
                    body.blast_from_time = body.anim_time;
                }
                body.action_clip = clip;
                body.action_ticks = ticks;
                body.anim_time = 0.0f;
            }
            // TRITRACE begin (findings/39-triangle-trace.md: the mod's own Triangle, per tick, with the hero clip it plays and the veil)
            if (const char* tw = gcmod::dev_env("GC_DEBUG_TRITRACE")) {
                const int from = std::atoi(tw);
                const char* dash = std::strchr(tw, '-');
                const int to = dash ? std::atoi(dash + 1) : from + 1500;
                if (g_tt_mod >= from && g_tt_mod <= to) {
                    float veil[4] = {};
                    gcmod::combat_screen_tint(veil);
                    const std::uint32_t hm = mod.memory().read<std::uint32_t>(kHeroBase + 0x2080);
                    char b[360];
                    std::snprintf(b, sizeof b, "TRI t=%d MOD clip=%d action_clip=%d action_ticks=%d body_clip=%d anim_time=%.3f busy=%d cooling=%d veil=%.3f,%.3f,%.3f,%.3f hero_state=0x%X vmode=%u gc=%d triangle_in=%d",
                                  g_tt_mod, clip, body.action_clip, body.action_ticks, body.clip, body.anim_time, gcmod::combat_busy() ? 1 : 0, gcmod::combat_cooling() ? 1 : 0,
                                  veil[0], veil[1], veil[2], veil[3], static_cast<unsigned>(mod.memory().read<std::int32_t>(kHeroBase + 0x2084)),
                                  static_cast<unsigned>(mod.memory().read<std::uint8_t>(kHeroBase + 0x20A4)), g.giant ? 1 : 0, gcmod::In.triangle ? 1 : 0);
                    mod.info(b);
                    (void)hm;
                }
            }
            // TRITRACE end
        }
    } else if (!scene_playing) {   // (while the transformation scene plays, scene_tick owns the parts, Ratchet's items and his moby: nothing is put back here)
        for (int id : body.props) mod.prop_hide(id, true);
        skinned::hide(mod, skinned::s.giant_play, true);   // SKIN
        if (body.hidden_hero) { body.hidden_hero = false; hide_hero_items(mod, false); if (body.hero_slot >= 0) mod.moby_hide(body.hero_slot, false); }
    }
}

// Reference mode (environment GC_DEBUG_REF=1, developers only): in Quartu, put the game's own Giant Clank mode on
// and log his real numbers (speed, jump, animation) under scripted input, to copy them 1:1.
namespace ref {
constexpr openrac::gaddr kHero = 0x13F450;
int tick = 0;
bool entered = false;
// MOBYDUMP (findings/97, developers): GC_DEBUG_MOBYDUMP=REL,REL,... prints the blast moby's record (class 0x5F3 = 1523) and its data block at those
// ticks after the Triangle's rising pad edge (the same press clock as GC_DEBUG_TRITRACE). Reads only; the mod's own run and the native run use the same code.
void mobydump_frame(openrac::Mod& mod, int tick) {
    const char* list = gcmod::dev_env("GC_DEBUG_MOBYDUMP");
    if (!list || !*list) return;
    const auto mem = mod.memory();
    // The anchor is the tick the blast moby first exists (set_pos spawns it): the pad's rising edge is not readable in the mod's play run.
    // Native: the anchor is 8 ticks after the Triangle pad edge (tritrace), so the native release (state 0 -> 1) is at anchor+78.
    static int appear = -1;
    // the tracked pointer (the game's own global; in level 1 the moby's oclass is not 0x5F3, so the class is not used to find it)
    openrac::gaddr m = 0;
    const openrac::gaddr cands[3] = {mem.read<std::uint32_t>(mod.relocate_level(0, 0x161490)), mem.read<std::uint32_t>(mod.relocate_level(15, 0x161490)), mem.read<std::uint32_t>(0x161490)};
    for (openrac::gaddr c : cands) if (c > 0x10000u) { m = c; break; }   // the printed oclass shows whether it is the blast (1523)
    if (!m) { appear = -1; return; }
    if (appear < 0) { appear = tick; mod.info("MOBYDUMP appear t=" + std::to_string(tick)); }
    const int rel = tick - appear;
    bool want = false;
    for (const char* p = list; *p;) {
        const int v = std::atoi(p);
        if (v == rel) want = true;
        while (*p && *p != ',') ++p;
        if (*p == ',') ++p;
    }
    if (!want) return;
    char b[512];
    std::snprintf(b, sizeof b, "MOBYDUMP t=%d rel=%d moby=%x state=%d group=%d slot=%d alpha=%d pclass=%x next=%x scale=%.4f upd_dist=%d visible=%d draw_dist=%d flags=%x occl=%x spawn_frame=%u update=%x pvars=%x oclass=%d",
                  tick, rel, m, mem.read<std::uint8_t>(m + 0x20), mem.read<std::uint8_t>(m + 0x21), mem.read<std::uint8_t>(m + 0x22), mem.read<std::uint8_t>(m + 0x23),
                  mem.read<std::uint32_t>(m + 0x24), mem.read<std::uint32_t>(m + 0x28), mem.read<float>(m + 0x2C), mem.read<std::uint8_t>(m + 0x30), mem.read<std::uint8_t>(m + 0x31),
                  mem.read<std::int16_t>(m + 0x32), mem.read<std::uint16_t>(m + 0x34), mem.read<std::uint16_t>(m + 0x36), mem.read<std::uint32_t>(m + 0x38),
                  mem.read<std::uint32_t>(m + 0x74), mem.read<std::uint32_t>(m + 0x78), static_cast<int>(mem.read<std::int16_t>(m + 0xA6)));
    mod.info(b);
    for (int row = 0; row < 8; ++row) {
        char h[8];
        std::snprintf(h, sizeof h, "%02X", row * 16);
        std::string s = std::string("MOBYHEX +") + h + ":";
        for (int i = 0; i < 16; ++i) { std::snprintf(h, sizeof h, " %02X", mem.read<std::uint8_t>(m + row * 16 + i)); s += h; }
        mod.info(s);
    }
    const openrac::gaddr d = mem.read<std::uint32_t>(m + 0x78);
    if (d) {
        std::string s = "MOBYDATA:";
        char h[8];
        for (int i = 0; i < 0x30; ++i) { std::snprintf(h, sizeof h, " %02X", mem.read<std::uint8_t>(d + i)); s += h; }
        mod.info(s);
    }
}

// TRITRACE begin (findings/39-triangle-trace.md)
// Developers: GC_DEBUG_TRITRACE=FROM-TO logs the game's own Giant Clank Triangle chain, tick by tick (see the block below).
void tritrace_frame(openrac::Mod& mod, int tick) {
    const auto mem = mod.memory();
    // The game's own Giant Clank Triangle chain, tick by tick: the pad, the hero and his animation, the blast moby (class 1523) and its
    // data, every moby that appears or goes, the particle pool (live count by type, each new particle), the screen overlays, fog, view
    // parameters, the camera, the lights, the hud state, and every word of the watched blocks that changed. 'rel' counts ticks from the
    // last rising edge of Triangle on the pad. Only reads game memory: no behaviour change.
    if (const char* tw = gcmod::dev_env("GC_DEBUG_TRITRACE")) {
        struct TriWatch {
            const char* name;
            int level;               // -1 the executable's address, 0 or 15 a level's (relocated every tick), used when dyn is 0
            int dyn;                 // 0 fixed; 1 Ratchet's / Giant Clank's moby (hero+0x2080); 2 the class-1523 moby; 3 its class data
            openrac::gaddr addr;
            std::uint32_t bytes;
            std::vector<std::uint32_t> prev;
            openrac::gaddr last;
            bool have;
        };
        static std::vector<TriWatch> watches;
        static bool made = false;
        static std::vector<unsigned char> prev_live(2048, 0);
        static std::vector<std::pair<int, int>> prev_mobys;
        static int press = -1, prev_held = 0;
        if (!made) {
            made = true;
            auto add = [&](const char* n, int lvl, int dyn, openrac::gaddr a, std::uint32_t b) {
                watches.push_back(TriWatch{n, lvl, dyn, a, b, {}, 0, false});
            };
            add("screen_overlay", 15, 0, 0x15F430, 16);          // quartu_screen_overlay: on, rgba, GS reg (+0, +4, +8)
            add("screen_overlay_2nd", 15, 0, 0x15F420, 16);      // quartu_secondary_screen_overlay
            add("fog", -1, 0, 0x15F584, 0x20);                   // fog_color_*, fog near/far, level_fog_mode
            add("view_fog_mul", -1, 0, 0x160C30, 8);
            add("underwater_tint", -1, 0, 0x1611C0, 8);
            add("view_params", 0, 0, 0x16CB40, 0x100);           // render_view_params (fov scale +0xB0, far, fog, background)
            add("l15_camera", 15, 0, 0x167300, 0x100);
            add("quartu_lights", 15, 0, 0x180940, 0x100);        // 0x20-byte light slots: the first eight
            add("frame_count", 15, 0, 0x15F6B0, 4);
            add("hud_state", -1, 0, 0x19A4E8, 0x40);
            add("hero_0x2060", -1, 0, 0x13F450 + 0x2060, 0x60);  // hero state, vehicle mode and the moby pointer around them
            add("hero_cooldown", -1, 0, 0x140A84, 8);            // vehicle_triangle_cooldown at +0x1636 (s16)
            add("hero_moby", -1, 1, 0, 0x100);
            add("blast_moby", -1, 2, 0, 0x100);
            add("blast_data", -1, 3, 0, 0x30);
        }
        const int from = std::atoi(tw);
        const char* dash = std::strchr(tw, '-');
        const int to = dash ? std::atoi(dash + 1) : from + 1500;
        const bool show = tick >= from && tick <= to;

        // the pad, as the game reads it (PadState at 0x13CA40: held +0x1A0, pressed +0x1A4); the game's own Triangle bit is 0x10
        // (the port's pad mask 0x1000 is the same button: the decomp's pad_pressed_within(0x10) for Triangle)
        const int held = mem.read<std::int32_t>(0x13CBE0), pressed_now = mem.read<std::int32_t>(0x13CBE4);
        if ((held & 0x10) && !(prev_held & 0x10)) press = tick;
        prev_held = held;
        const int rel = press < 0 ? -1 : tick - press;

        // the blast moby: the tracked class-0x5F3 pointer (shared code's global, tracked_class_5f3_moby) found among the mobys by slot
        openrac::gaddr tri_moby = 0;
        int tri_slot = -1;
        const std::vector<openrac_moby> mobys = mod.moby_list();
        for (const openrac_moby& m : mobys) {
            if (m.oclass != 1523) continue;
            const openrac::gaddr cands[3] = {mem.read<std::uint32_t>(mod.relocate_level(0, 0x161490)), mem.read<std::uint32_t>(mod.relocate_level(15, 0x161490)), mem.read<std::uint32_t>(0x161490)};
            for (openrac::gaddr c : cands) if (c && mod.moby_slot_of(c) == m.slot) { tri_moby = c; tri_slot = m.slot; break; }
            break;
        }
        const openrac::gaddr tri_data = tri_moby ? mem.read<std::uint32_t>(tri_moby + 0x78) : 0;

        static bool announced = false;
        for (TriWatch& w : watches) {
            openrac::gaddr a = 0;
            if (w.dyn == 0) a = w.level == -1 ? w.addr : mod.relocate_level(w.level, w.addr);
            else if (w.dyn == 1) a = mem.read<std::uint32_t>(kHero + 0x2080);
            else if (w.dyn == 2) a = tri_moby;
            else a = tri_data;
            if (show && !announced) mod.info("TRI watch " + std::string(w.name) + " at " + std::to_string(a) + " bytes " + std::to_string(w.bytes));
            if (!a) { w.have = false; continue; }
            if (a != w.last) { w.have = false; w.last = a; }
            const std::uint32_t n = w.bytes / 4;
            std::vector<std::uint32_t> cur(n);
            for (std::uint32_t i = 0; i < n; ++i) cur[i] = mem.read<std::uint32_t>(a + 4 * i);
            if (show && w.have && w.prev.size() == n) {
                for (std::uint32_t i = 0; i < n; ++i) {
                    if (cur[i] == w.prev[i]) continue;
                    float o = 0.0f, nw = 0.0f;
                    std::memcpy(&o, &w.prev[i], 4);
                    std::memcpy(&nw, &cur[i], 4);
                    char b[256];
                    std::snprintf(b, sizeof b, "TRI t=%d rel=%d WATCH %s+0x%03X %08X->%08X (%g->%g)", tick, rel, w.name, static_cast<unsigned>(4 * i), w.prev[i], cur[i], o, nw);
                    mod.info(b);
                }
            }
            w.prev = cur;
            w.have = true;
        }

        announced = announced || show;
        if (show) {   // the pad, the hero and his animation, the game's camera
            const std::uint32_t gcm = mem.read<std::uint32_t>(kHero + 0x2080);
            char b[400];
            std::snprintf(b, sizeof b, "TRI t=%d rel=%d PAD held=%04X pressed=%04X HERO state=0x%X vmode=%u cooldown=%d moby=%X seq=%u frame=%u anim_time=%.3f anim_speed=%.3f pos=%.3f,%.3f,%.3f",
                          tick, rel, static_cast<unsigned>(held & 0xFFFF), static_cast<unsigned>(pressed_now & 0xFFFF), static_cast<unsigned>(mem.read<std::int32_t>(kHero + 0x2084)),
                          static_cast<unsigned>(mem.read<std::uint8_t>(kHero + 0x20A4)), static_cast<int>(mem.read<std::int16_t>(0x140A86)), gcm,
                          gcm ? mem.read<std::uint8_t>(gcm + 0x52) : 0u, gcm ? mem.read<std::uint8_t>(gcm + 0x50) : 0u, gcm ? mem.read<float>(gcm + 0x54) : 0.0f,
                          gcm ? mem.read<float>(gcm + 0x58) : 0.0f, mem.read<float>(kHero + 0x80), mem.read<float>(kHero + 0x84), mem.read<float>(kHero + 0x88));
            mod.info(b);
            // CPADLOG (dev only): the Circle bit of the report of this tick, on the TRI counter (the same counter as the PART+ lines)
            std::snprintf(b, sizeof b, "TRI t=%d rel=%d REPORT circle=%d", tick, rel, (g_dbg_report_down & OPENRAC_PAD_CIRCLE) != 0 ? 1 : 0);
            mod.info(b);
            openrac_camera cv{};
            cv.size = sizeof cv;
            if (mod.api().camera_view(&cv) == OPENRAC_HOOK_OK) {
                std::snprintf(b, sizeof b, "TRI t=%d rel=%d CAM eye=%.3f,%.3f,%.3f fwd=%.4f,%.4f,%.4f up=%.4f,%.4f,%.4f", tick, rel, cv.eye[0], cv.eye[1], cv.eye[2],
                              cv.forward[0], cv.forward[1], cv.forward[2], cv.up[0], cv.up[1], cv.up[2]);
                mod.info(b);
            }
        }

        if (tri_moby && show) {   // the blast's own fields (sentrybot.c giant_clank_charged_blast_update)
            char b[400];
            std::snprintf(b, sizeof b, "TRI t=%d rel=%d BLAST slot=%d moby=%X state=%u pos=%.3f,%.3f,%.3f data=%X vel=%.3f,%.3f,%.3f f10=%d f14=%d light=%d active=%d",
                          tick, rel, tri_slot, tri_moby, static_cast<unsigned>(mem.read<std::uint8_t>(tri_moby + 0x20)), mem.read<float>(tri_moby + 0x10), mem.read<float>(tri_moby + 0x14),
                          mem.read<float>(tri_moby + 0x18), tri_data, tri_data ? mem.read<float>(tri_data) : 0.0f, tri_data ? mem.read<float>(tri_data + 4) : 0.0f,
                          tri_data ? mem.read<float>(tri_data + 8) : 0.0f, tri_data ? mem.read<std::int32_t>(tri_data + 0x10) : 0, tri_data ? mem.read<std::int32_t>(tri_data + 0x14) : 0,
                          tri_data ? static_cast<int>(mem.read<std::int16_t>(tri_data + 0x2C)) : 0, tri_data ? static_cast<int>(mem.read<std::int16_t>(tri_data + 0x2E)) : 0);
            mod.info(b);
        }

        // every moby that appears or goes (slot and class), with its place
        std::vector<std::pair<int, int>> now_mobys;
        for (const openrac_moby& m : mobys) now_mobys.push_back({m.slot, m.oclass});
        if (show) {
            for (const openrac_moby& m : mobys) {
                if (std::find(prev_mobys.begin(), prev_mobys.end(), std::make_pair(m.slot, m.oclass)) != prev_mobys.end()) continue;
                char b[260];
                std::snprintf(b, sizeof b, "TRI t=%d rel=%d MOBY+ slot=%d class=%d state=%u flags=0x%X pos=%.2f,%.2f,%.2f seq=%u", tick, rel, m.slot, m.oclass, m.state, m.flags, m.position[0], m.position[1], m.position[2], m.seq);
                mod.info(b);
            }
            for (const auto& pr : prev_mobys)
                if (std::find(now_mobys.begin(), now_mobys.end(), pr) == now_mobys.end()) {
                    char b[120];
                    std::snprintf(b, sizeof b, "TRI t=%d rel=%d MOBY- slot=%d class=%d", tick, rel, pr.first, pr.second);
                    mod.info(b);
                }
        }
        prev_mobys = now_mobys;

        // the particle pool: 2048 records of 0x40 bytes at part_instance_pool (0x1601AC), live when its bit is set in part_slot_bitmap (0x1CDB00)
        // particle_pool (level-0 shared data, 0x16022C) is set by the level's load: the pool's guest address, relocated in this level
        // alloc_part_slot (nonmatching/game/func_00218930.c) takes the slot base from part_instance_pool (0x1601AC) and sets the bit in
        // part_slot_bitmap (0x1CDB00); the level-0 copy of particle_pool is tried when that one is empty
        static int pool_from = -1;
        std::uint32_t pool = mem.read<std::uint32_t>(0x1601AC);
        if (pool) pool_from = 9;
        if (!pool) {
            const openrac::gaddr pc[3] = {mod.relocate_level(15, 0x16022C), mod.relocate_level(0, 0x16022C), 0x16022Cu};
            static bool said = false;
            for (int k = 0; k < 3 && !pool; ++k) {
                const std::uint32_t v = pc[k] ? mem.read<std::uint32_t>(pc[k]) : 0u;
                if (show && !said) mod.info("TRI pool word " + std::to_string(k) + " at " + std::to_string(pc[k]) + " = " + std::to_string(v));
                if (v >= 0x100000u && v < 0x2000000u) { pool = v; if (pool_from != k) { pool_from = k; mod.info("TRI pool candidate " + std::to_string(k) + " at " + std::to_string(pc[k]) + " -> " + std::to_string(v)); } }
            }
            if (show) said = true;
        }
        std::vector<unsigned char> live(2048, 0);
        int nlive = 0, bytype[81] = {0};
        if (pool) {
            // live by the record (the bitmap at 0x1CDB00 is not cleared by KillPart in this build: 1127 set all run long)
            for (int i = 0; i < 2048; ++i) {
                const std::uint32_t base = pool + 0x40 * static_cast<std::uint32_t>(i);
                const std::uint8_t t0 = mem.read<std::uint8_t>(base), f1 = mem.read<std::uint8_t>(base + 1);
                if ((f1 & 0x80) || !(t0 || f1 || mem.read<std::uint32_t>(base + 4))) continue;
                live[static_cast<std::size_t>(i)] = 1;
                ++nlive;
                if (t0 < 81) ++bytype[t0];
            }
        }
        int alt_live = 0;   // by the record itself: not dead (flags 0x80 clear) and not blank
        for (int i = 0; i < 2048 && pool; ++i) {
            const std::uint32_t base = pool + 0x40 * static_cast<std::uint32_t>(i);
            const std::uint8_t t0 = mem.read<std::uint8_t>(base), f1 = mem.read<std::uint8_t>(base + 1);
            if (!(f1 & 0x80) && (t0 || f1 || mem.read<std::uint32_t>(base + 4))) ++alt_live;
        }
        int gone = 0;
        for (int i = 0; i < 2048 && pool; ++i) {
            const std::size_t k = static_cast<std::size_t>(i);
            if (live[k] && !prev_live[k]) {
                if (!show) continue;
                std::uint8_t r[0x40];
                for (int q = 0; q < 0x40; ++q) r[q] = mem.read<std::uint8_t>(pool + 0x40 * static_cast<std::uint32_t>(i) + static_cast<std::uint32_t>(q));
                std::uint32_t col = 0, sp = 0;
                float size = 0.0f, p3[3] = {}, d3[3] = {};
                std::int16_t timer = 0;
                std::memcpy(&col, r + 4, 4);
                std::memcpy(&size, r + 0x0C, 4);
                std::memcpy(&timer, r + 0x0A, 2);
                std::memcpy(p3, r + 0x10, 12);
                std::memcpy(d3, r + 0x20, 12);
                sp = r[8];
                char b[420];
                std::snprintf(b, sizeof b,
                              "TRI t=%d rel=%d PART+ idx=%d type=%u flags=%02X tex=%u blend=%02X color=%08X rgb=%u,%u,%u alpha=%u spin=%u timer=%d size=%g pos=%.3f,%.3f,%.3f vel_or_data=%.4f,%.4f,%.4f",
                              tick, rel, i, r[0], r[1], r[2], r[3], col, col & 0xFF, (col >> 8) & 0xFF, (col >> 16) & 0xFF, col >> 24, sp, timer, size, p3[0], p3[1], p3[2], d3[0], d3[1], d3[2]);
                mod.info(b);
            } else if (!live[k] && prev_live[k]) {
                ++gone;
            }
        }
        if (show && pool) {
            std::string s;
            for (int ty = 0; ty < 81; ++ty)
                if (bytype[ty]) s += " " + std::to_string(ty) + ":" + std::to_string(bytype[ty]);
            char b[600];
            std::snprintf(b, sizeof b, "TRI t=%d rel=%d PART live=%d alt=%d gone=%d active=%u pool=%X bytype%s", tick, rel, nlive, alt_live, gone, mod.memory().read<std::uint32_t>(0x1601B8), pool, s.c_str());
            mod.info(b);
        }
        prev_live = live;
    }
}
// TRITRACE end

// CIRCLETRACE begin (findings/46-circle-trace.md): developers, GC_DEBUG_CIRCLETRACE=FROM-TO (reference mode only): the Circle missile's
// numbers the Triangle trace does not read: the screen shake the game's contact sets in the camera (l15_camera +0x160 amplitude, +0x168
// ticks) and the point lights the contact allocates (quartu_lights, 0x20 bytes a slot: colour +0, intensity +0xC, position +0x10, radius
// +0x1C). Logged when they change. Reads only.
void circletrace_frame(openrac::Mod& mod, int tick) {
    const char* tw = gcmod::dev_env("GC_DEBUG_CIRCLETRACE");
    if (!tw) return;
    const int from = std::atoi(tw);
    const char* dash = std::strchr(tw, '-');
    const int to = dash ? std::atoi(dash + 1) : from + 1500;
    if (tick < from || tick > to) return;
    const auto mem = mod.memory();
    static float prev_amp = -1.0f;
    static int prev_ticks = -1;
    const openrac::gaddr cam = mod.relocate_level(15, 0x167300);
    const float amp = mem.read<float>(cam + 0x160);
    const int shake = mem.read<std::int32_t>(cam + 0x168);
    if (amp != prev_amp || shake != prev_ticks) {
        char b[200];
        std::snprintf(b, sizeof b, "CT t=%d CAMSHAKE amp(+0x160)=%g ticks(+0x168)=%d", tick, amp, shake);
        mod.info(b);
        prev_amp = amp;
        prev_ticks = shake;
    }
    static std::uint32_t prev_words[4][8] = {};
    const openrac::gaddr lights = mod.relocate_level(15, 0x180940);
    for (int s = 0; s < 4; ++s) {
        const openrac::gaddr e = lights + 0x20u * static_cast<openrac::gaddr>(s);
        std::uint32_t w[8];
        for (int i = 0; i < 8; ++i) w[i] = mem.read<std::uint32_t>(e + 4u * static_cast<openrac::gaddr>(i));   // the slot's first 0x20 bytes: words at +0x00..+0x1C
        bool changed = false;
        for (int i = 0; i < 8; ++i) if (w[i] != prev_words[s][i]) changed = true;
        if (changed) {
            float f[8];
            std::memcpy(f, w, sizeof f);
            char b[300];
            std::snprintf(b, sizeof b, "CT t=%d LIGHT slot=%d colour=%g,%g,%g intensity=%g pos=%g,%g,%g radius=%g", tick, s, f[0], f[1], f[2], f[3], f[4], f[5], f[6], f[7]);
            mod.info(b);
            for (int i = 0; i < 8; ++i) prev_words[s][i] = w[i];
        }
    }
}
// CIRCLETRACE end

void tick_once(openrac::Mod& mod) {
    ++tick;
    const auto mem = mod.memory();
    const std::uint32_t hero_moby = mem.read<std::uint32_t>(kHero + 0x2080);
    if (!entered) {
        if (gcmod::dev_env("GC_DEBUG_REF")[0] == '2') entered = true;  // 2: only log, Ratchet as he is
        else if (mod.loaded_level() != 15 || tick < 1500 || hero_moby == 0) return;
    }
    if (!entered) {
        // the placed Giant Clank moby of the level (class 419): its slot's address
        const std::uint32_t base = hero_moby;  // the hero is slot 0
        int stride = 0;
        for (int s : {0x100}) {
            bool ok = true;
            for (const openrac_moby& m : mod.moby_list()) if (m.slot > 0 && mod.moby_slot_of(base + m.slot * s) != m.slot) { ok = false; break; }
            if (ok) { stride = s; break; }
        }
        for (int s : {0x100, 0x110, 0x120, 0x140, 0x80})
            mod.info("ref: slot_of(base+1*" + std::to_string(s) + ")=" + std::to_string(mod.moby_slot_of(base + s)) + " slot_of(base)=" + std::to_string(mod.moby_slot_of(base)));
        { int n = 0; for (const openrac_moby& m : mod.moby_list()) if (n++ < 4) mod.info("ref: list slot " + std::to_string(m.slot) + " class " + std::to_string(m.oclass)); }
        mod.info("ref: moby stride " + std::to_string(stride));
        std::uint32_t gc = 0;
        for (const openrac_moby& m : mod.moby_list()) if (m.oclass == 419) gc = base + m.slot * stride;
        mod.info("ref: gc moby at " + std::to_string(gc));
        if (!stride) stride = 0x100;
        gc = 0; for (const openrac_moby& m : mod.moby_list()) if (m.oclass == 419) gc = base + m.slot * stride;
        if (!gc) { entered = true; return; }
        auto enter = mod.function<void (*)(int, int, std::uint32_t)>(gcmod::fname("func_L00_002110C0"));
        mod.info(enter ? "ref: entering Giant Clank mode" : "ref: enter function missing");
        if (enter) enter(2, 0x5A, gc);
        entered = true;
        return;
    }
    if (entered && tick >= 1520 && tick <= 2400) {  // Ratchet on Giant Clank's back, tick by tick, against Giant Clank's animation clock
        const std::uint32_t base = mem.read<std::uint32_t>(kHero + 0x2080);   // Giant Clank's moby now
        const std::uint32_t rat = mem.read<std::uint32_t>(kHero + 0xA88);     // Ratchet's own moby (Hero.unkA88)
        if (base && rat) {
            auto f = [&](std::uint32_t m, int off) { return mem.read<float>(m + off); };
            char b7[700];
            std::snprintf(b7, sizeof b7,
                "refrider t=%d gc pos %.4f %.4f %.4f rotz %.4f scale %.4f seq %d frame %d prev %d anim_time %.4f anim_speed %.3f | rat pos %.4f %.4f %.4f rot %.4f %.4f %.4f rows %.4f %.4f %.4f / %.4f %.4f %.4f / %.4f %.4f %.4f rseq %d rframe %d flags %04X mf %02X %02X %02X",
                tick, f(base, 0x10), f(base, 0x14), f(base, 0x18), f(base, 0x48), f(base, 0x2C),
                int(mem.read<std::uint8_t>(base + 0x52)), int(mem.read<std::uint8_t>(base + 0x50)), int(mem.read<std::uint8_t>(base + 0x51)), f(base, 0x54), f(base, 0x58),
                f(rat, 0x10), f(rat, 0x14), f(rat, 0x18), f(rat, 0x40), f(rat, 0x44), f(rat, 0x48),
                f(rat, 0xC0), f(rat, 0xC4), f(rat, 0xC8), f(rat, 0xD0), f(rat, 0xD4), f(rat, 0xD8), f(rat, 0xE0), f(rat, 0xE4), f(rat, 0xE8),
                int(mem.read<std::uint8_t>(rat + 0x52)), int(mem.read<std::uint8_t>(rat + 0x50)), int(mem.read<std::uint16_t>(rat + 0x34)), int(mem.read<std::uint8_t>(rat + 0x7F)), int(mem.read<std::uint8_t>(rat + 0x36)), int(mem.read<std::uint8_t>(rat + 0x37)));
            mod.info(b7);
        }
    }
    static const int ab_tick = gcmod::dev_env("GC_AB_TICK") ? std::atoi(gcmod::dev_env("GC_AB_TICK")) : 1700;   // developers: the tick of this comparison (findings/86 round 8)
    if (tick == ab_tick && assets.ready) {   // numeric parity: the game's own joint world positions of Giant Clank against the mod's pose of the same joints
        const std::uint32_t gcm = mem.read<std::uint32_t>(kHero + 0x2080);
        auto joint_pos = mod.function<void (*)(std::uint32_t, std::int32_t, std::uint32_t)>(gcmod::fname("func_L00_00250800"));   // Moby_GetJointWorldPos(moby, joint, out)
        if (gcm && joint_pos) {
            const int seq = mem.read<std::uint8_t>(gcm + 0x52), frame = mem.read<std::uint8_t>(gcm + 0x50);
            const float at = mem.read<float>(gcm + 0x54);
            const float gx = mem.read<float>(gcm + 0x10), gy = mem.read<float>(gcm + 0x14), gz = mem.read<float>(gcm + 0x18), gyaw = mem.read<float>(gcm + 0x48), gs = mem.read<float>(gcm + 0x2C);
            static const int nk[13] = {11, 29, 24, 24, 78, 10, 12, 12, 10, 14, 14, 16, 8};
            const float dur = assets.model.clip_duration(std::min(12, seq));
            const float tm = (static_cast<float>(frame) + at) / static_cast<float>(nk[std::min(12, seq)] - 1) * dur;
            std::vector<gc::Mat4> w;
            assets.model.evaluate(std::min(12, seq), tm, w);
            char hb[220];
            std::snprintf(hb, sizeof hb, "ab: native moby seq %d frame %d anim_time %.3f pos %.3f %.3f %.3f yaw %.4f scale %.4f ; model clip time %.3f", seq, frame, at, gx, gy, gz, gyaw, gs, tm);
            mod.info(hb);
            const std::uint32_t scratch = gcm + 0xF0;   // 16 bytes of the moby's own matrix area: the output of the call, put back afterwards
            const std::uint32_t keep[4] = {mem.read<std::uint32_t>(scratch), mem.read<std::uint32_t>(scratch + 4), mem.read<std::uint32_t>(scratch + 8), mem.read<std::uint32_t>(scratch + 12)};
            const std::uint32_t pcls = mem.read<std::uint32_t>(gcm + 0x24);
            const int njoints = pcls ? mem.read<std::uint8_t>(pcls + 8) : 0;   // the class header's joint count
            const float c = std::cos(gyaw), s = std::sin(gyaw);
            float nlo[3] = {1e9f, 1e9f, 1e9f}, nhi[3] = {-1e9f, -1e9f, -1e9f}, olo[3] = {1e9f, 1e9f, 1e9f}, ohi[3] = {-1e9f, -1e9f, -1e9f};
            for (int j = 0; j < 7; ++j) {   // the game's joints 0..6 are the moby's attachment points (3 and 4 the rocket muzzles, 5 the rider's seat, 6 the glow)
                joint_pos(gcm, j, scratch);
                const float n3[3] = {mem.read<float>(scratch) - gx, mem.read<float>(scratch + 4) - gy, mem.read<float>(scratch + 8) - gz};
                for (int k = 0; k < 3; ++k) { nlo[k] = std::min(nlo[k], n3[k]); nhi[k] = std::max(nhi[k], n3[k]); }
                if (true) { char jb[160]; std::snprintf(jb, sizeof jb, "ab: native joint %d rel %.3f %.3f %.3f", j, n3[0], n3[1], n3[2]); mod.info(jb); }
            }
            for (int j = 0; j < assets.model.joint_count(); ++j) {
                const gc::Mat4& m = w[static_cast<std::size_t>(j)];
                const float o3[3] = {(c * m[12] - s * m[13]) * 0.75f, (s * m[12] + c * m[13]) * 0.75f, m[14] * 0.75f};
                for (int k = 0; k < 3; ++k) { olo[k] = std::min(olo[k], o3[k]); ohi[k] = std::max(ohi[k], o3[k]); }
            }
            (void)njoints; (void)nlo; (void)nhi; (void)olo; (void)ohi;
            const bool ab_all = gcmod::dev_env("GC_AB_ALL") != nullptr;   // developers: every model joint, not the five candidates
            const int ab_n = ab_all ? assets.model.joint_count() : 5;
            static const int ab_cand[5] = {73, 64, 44, 11, 15};
            for (int q = 0; q < ab_n; ++q) {
                const int j = ab_all ? q : ab_cand[q];   // the mod's candidates for those points, posed by the same clip and time
                const gc::Mat4& m = w[static_cast<std::size_t>(j)];
                char sb[160];
                std::snprintf(sb, sizeof sb, "ab: mine joint %d rel %.3f %.3f %.3f", j, (c * m[12] - s * m[13]) * 0.75f, (s * m[12] + c * m[13]) * 0.75f, m[14] * 0.75f);
                mod.info(sb);
            }
            for (int i = 0; i < 4; ++i) mem.write<std::uint32_t>(scratch + 4 * i, keep[i]);
        } else mod.info("ab: Moby_GetJointWorldPos not available");
    }
    if (tick == 1600) {  // the vendor price table (level-0 data): every item's weapon price, ammo prices and max ammo
        const openrac::gaddr tbl = mod.api().relocate_level_data(0, 0x1C43B0);
        for (int i = 0; i < 37; ++i) {
            char b8[220];
            std::snprintf(b8, sizeof b8, "ref price: item 0x%02X weapon %d discount %d ammo %u alt %u max %u  (owned %d ammo %d)", i, mem.read<std::int32_t>(tbl + i * 0x18), mem.read<std::int32_t>(tbl + i * 0x18 + 4),
                          unsigned(mem.read<std::uint16_t>(tbl + i * 0x18 + 8)), unsigned(mem.read<std::uint16_t>(tbl + i * 0x18 + 10)), unsigned(mem.read<std::uint16_t>(tbl + i * 0x18 + 14)),
                          int(mem.read<std::uint8_t>(0x13D5C8 + i)), mem.read<std::int32_t>(0x13D530 + i * 4));
            mod.info(b8);
        }
    }
    if (tick >= 1650 && tick <= 1750 && tick % 25 == 0) {  // the game's own camera around Giant Clank
        openrac_camera cv{};
        cv.size = sizeof cv;
        if (mod.api().camera_view(&cv) == OPENRAC_HOOK_OK) {
            const float* hp = &mem.ref<float>(kHero + 0x80);
            char b4[300];
            std::snprintf(b4, sizeof b4, "ref camview: hero %.2f,%.2f,%.2f eye-hero %.2f,%.2f,%.2f fwd %.3f,%.3f,%.3f", hp[0], hp[1], hp[2], cv.eye[0] - hp[0], cv.eye[1] - hp[1], cv.eye[2] - hp[2], cv.forward[0], cv.forward[1], cv.forward[2]);
            mod.info(b4);
            if (tick == 1700) {   // the whole view, to be replayed by GC_DEBUG_CAMSET in a run of the mod
                char b5[400];
                std::snprintf(b5, sizeof b5, "ref camset: %.4f,%.4f,%.4f,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f,%.5f", cv.eye[0] - hp[0], cv.eye[1] - hp[1], cv.eye[2] - hp[2],
                              cv.forward[0], cv.forward[1], cv.forward[2], cv.left[0], cv.left[1], cv.left[2], cv.up[0], cv.up[1], cv.up[2]);
                mod.info(b5);
            }
        }
    }
    if (tick == 1700) {  // the follow camera's Giant Clank presets (level-0 data), as the game holds them
        for (openrac::gaddr a : {0x161E68u, 0x161E6Cu, 0x161E70u, 0x161E60u, 0x161E64u, 0x161E74u, 0x161E78u}) {
            const openrac::gaddr g = mod.api().relocate_level_data(0, a);
            char b3[120];
            std::snprintf(b3, sizeof b3, "ref cam: L00 0x%X -> 0x%X = %.4f (raw 0x%08X)", a, g, mem.read<float>(g), mem.read<std::uint32_t>(g));
            mod.info(b3);
        }
    }
    if (tick >= 1640 && tick <= 1900) {   // the attack mobys the game itself spawns (missile 256, landing sphere 1427, charged blast 1523), tick by tick
        const std::uint32_t gcm = mem.read<std::uint32_t>(kHero + 0x2080);
        const float gx = gcm ? mem.read<float>(gcm + 0x10) : 0, gy = gcm ? mem.read<float>(gcm + 0x14) : 0, gz = gcm ? mem.read<float>(gcm + 0x18) : 0, gyaw = gcm ? mem.read<float>(gcm + 0x48) : 0;
        for (const openrac_moby& m : mod.moby_list()) {
            if (m.oclass != 1523 && m.oclass != 256 && m.oclass != 1427) continue;
            char b2[300];
            std::snprintf(b2, sizeof b2, "ref attack t=%d class %d slot %d state %u rel %.2f,%.2f,%.2f (gc yaw %.3f) scale %.6f rot %.3f,%.3f,%.3f seq %u frame %u", tick, m.oclass, m.slot, m.state,
                          m.position[0] - gx, m.position[1] - gy, m.position[2] - gz, gyaw, m.scale, m.rotation[0], m.rotation[1], m.rotation[2], m.seq, m.frame);
            mod.info(b2);
        }
    }
    if (tick == 1700) {  // what is drawn around Giant Clank in the game's own mode
        const float* hp = &mem.ref<float>(kHero + 0x80);
        for (const openrac_moby& m : mod.moby_list()) {
            const float dx = m.position[0] - hp[0], dy = m.position[1] - hp[1], dz = m.position[2] - hp[2];
            const float d = std::sqrt(dx * dx + dy * dy + dz * dz);
            if (d < 14.0f) {
                char b2[260];
                std::snprintf(b2, sizeof b2, "ref near: slot %d class %d flags 0x%x state %u pos %.2f,%.2f,%.2f rot %.3f,%.3f,%.3f d=%.2f scale %.3f seq %u frame %u anim %.2f/%.2f", m.slot, m.oclass, m.flags, m.state, m.position[0], m.position[1], m.position[2], m.rotation[0], m.rotation[1], m.rotation[2], d, m.scale, m.seq, m.frame, m.anim_time, m.anim_speed);
                mod.info(b2);
            }
        }
    }
    if (tick % 2 == 0) {
        const float* p = &mem.ref<float>(kHero + 0x80);
        const float* v = &mem.ref<float>(kHero + 0xE0);
        const float spd = mem.read<float>(kHero + 0x160);
        const std::int32_t state = mem.read<std::int32_t>(kHero + 0x2084);
        const std::uint32_t mb = mem.read<std::uint32_t>(kHero + 0x2080);
        const std::uint8_t mode = mem.read<std::uint8_t>(kHero + 0x20A4);
        char buf[400];
        std::snprintf(buf, sizeof buf, "ref t=%d mode=%d state=0x%x pos=%.3f,%.3f,%.3f vel=%.3f,%.3f,%.3f spd=%.3f moby=%x seq=%d frame=%d aspd=%.2f cap=%.2f/%.2f/%.2f",
                      tick, mode, state, p[0], p[1], p[2], v[0], v[1], v[2], spd, mb,
                      mb ? mem.read<std::uint8_t>(mb + 0x52) : -1, mb ? mem.read<std::uint8_t>(mb + 0x50) : -1, mb ? mem.read<float>(mb + 0x58) : 0.0f,
                      mem.read<float>(kHero + 0x220), mem.read<float>(kHero + 0x224), mem.read<float>(kHero + 0x234));
        mod.info(buf);
    }
    // TRITRACE begin
    tritrace_frame(mod, tick);
    mobydump_frame(mod, tick);   // MOBYDUMP (findings/97, developers)
    // TRITRACE end
    // CIRCLETRACE begin (findings/46)
    circletrace_frame(mod, tick);
    // CIRCLETRACE end
}
}  // namespace ref

void load(openrac::Mod& mod) {
    if (mod.game() != "rac1") throw openrac::Error("Giant Clank is a Ratchet & Clank mod");
    // Every address table in the mod is the PAL 2.00 or the NTSC-U 1.00 disc's. The PAL 1.00 ("pal1") and Japanese ("jp") builds have their
    // own layouts: refuse them cleanly instead of reading or writing the wrong places in the game's memory.
    if (mod.version() != "pal" && mod.version() != "ntsc")
        throw openrac::Error("Giant Clank supports Ratchet & Clank PAL 2.00 and NTSC-U 1.00; this disc (" + std::string(mod.version()) + ") has other addresses");
    {   // Giant Clank's pictures (the ability's and both ammunitions' icons, the HUD ammo box) are Ratchet & Clank 2's own art, decoded from its HUD.WAD at run time:
        // the mod needs RAC2 installed, and without it does not start (by design) instead of showing a wrong icon.
        const fs::path pdir = resolve_plugin_dir(mod);
        fs::path data = pdir.empty() ? fs::path() : pdir.parent_path().parent_path();   // <data>/plugins/<id>
        if (const std::string own = gcmod::game_data_folder(mod, "rac1", data.string()); !own.empty()) data = own;
        const std::string rac2 = gcmod::game_data_folder(mod, "rac2", data.string());
        if (!gcmod::dev_env("GC_NO_RAC2_OK") && !gcassets::HudHasRac2Wad(rac2))
            throw openrac::Error("Giant Clank needs Ratchet & Clank 2 (Going Commando) installed: its icons and ammunition pictures are made from that game's own art. Install it in the launcher, then turn the mod on again");
    }
    if (mod.api().rac1_reserve_item_ids != nullptr) {
        constexpr std::uint32_t ids[] = {0, 1, gcmod::kItemGiantClank};
        if (mod.api().rac1_reserve_item_ids(mod.handle(), ids, 3) != OPENRAC_HOOK_OK)
            throw openrac::Error("Giant Clank needs native item IDs 0, 1 and 36");
    }
    gcmod::names_init(mod);   // the per-disc game symbols (gcnames.cpp)
    gcmod::D = gcmod::disc_for(mod.version());   // PAL v2.00 or NTSC-U 1.00 (gcnames.cpp)
    gcmod::g_scene_ticks_per_second = gcmod::D.scene_ticks_per_second;   // the transformation scene's clock (scene_clip.hpp)
    gcmod::g_scene_ticks_per_chunk = gcmod::D.scene_ticks_per_chunk;
    gcmod::g_scene_ntsc_list = mod.version() == "ntsc";
    if (gcmod::dev_env("GC_DEBUG_DISCTABLE")) gcmod::disc_dump(mod);
    if (mod.version() == "ntsc") {   // what stays off on the NTSC-U disc until a disc can verify it (research/findings/123)
        mod.info("ntsc: NTSC-U 1.00 address table in use (60 ticks a second)");
        if (!gcmod::D.vendor_tables) mod.info("ntsc: the vendor row stays off (its level-0 tables have no verified NTSC-U address)");
        if (!gcmod::D.sounds) mod.info("ntsc: Giant Clank's own sounds stay off (the NTSC-U sound layout is unverified)");
    }
    kHeroBase = gcmod::D.hero;
    g.ticks_per_second = gcmod::D.ticks_per_second;
    gcmod::S.price = mod.setting<std::int64_t>("price");
    gcmod::S.infinite_ammo = mod.setting<bool>("infinite_ammo");
    gcmod::S.vendor_row = mod.setting<bool>("vendor_row");
    g.price = gcmod::S.price;
    g.infinite_ammo = gcmod::S.infinite_ammo;
    const float seconds = mod.setting<float>("hold_seconds");
    g.hold_ticks_needed = std::max(1, static_cast<int>(seconds * g.ticks_per_second + 0.5f));
    g.giant_limit_ticks = std::max(0, mod.setting<int>("giant_seconds")) * static_cast<int>(g.ticks_per_second + 0.5f);
    if (const char* gs = gcmod::dev_env("GC_DEBUG_GIANTSECONDS")) g.giant_limit_ticks = std::atoi(gs) * static_cast<int>(g.ticks_per_second + 0.5f);   // developers: a short limit to test the revert
    {   // The tuning settings (openrac-mod.json): read once here and clamped to the ranges the game's own tables and HUD can hold; the initial values of gcmod::S are the mod's own
        auto geti = [&mod](const char* key, int lo, int hi) { return std::clamp(mod.setting<int>(key), lo, hi); };
        auto getf = [&mod](const char* key, float lo, float hi) { return std::clamp(mod.setting<float>(key), lo, hi); };
        gcmod::Settings& st = gcmod::S;
        st.max_charges = geti("max_charges", 1, 9);                 // the HUD draws one digit, the weapon's capacity
        st.charge_cost = geti("charge_cost", 1, st.max_charges);    // a cost of 0 would leave the weapon with nothing to fire; more than the maximum could never be paid
        st.start_charges = geti("start_charges", 0, st.max_charges);
        st.charge_price = geti("charge_price", 1, 6000);            // prices are 16-bit in the game's table (the PDA's is the price times pda_markup, at most 60000); a price of 0 breaks the amount chooser
        st.rocket_price = geti("rocket_price", 1, 6000);
        st.cannon_price = geti("cannon_price", 1, 6000);
        st.pda_markup = geti("pda_markup", 1, 10);
        st.max_rockets = geti("max_rockets", 50, 999);              // the HUD draws three digits
        st.max_cannon = geti("max_cannon", 1, 999);
        st.start_rockets = geti("start_rockets", 0, st.max_rockets);
        st.start_cannon = geti("start_cannon", 0, st.max_cannon);
        st.crate_every = geti("crate_every", 0, 50);
        st.crate_rockets = geti("crate_rockets", 1, 50);
        st.crate_cannon = geti("crate_cannon", 1, 50);
        st.rocket_damage = getf("rocket_damage", 0.5f, 1000.0f);
        st.rocket_radius = getf("rocket_radius", 0.5f, 15.0f);
        st.rockets_per_volley = geti("rockets_per_volley", 1, 2);   // Giant Clank has two rocket pods
        const int cone = geti("aim_cone_degrees", 5, 120);
        st.aim_cone = cone == 60 ? 1.0471976f : static_cast<float>(cone) * 3.14159265f / 180.0f;   // 60 is the game's own limit, kept exact
        st.punch_damage = getf("punch_damage", 0.5f, 1000.0f);
        st.landing_damage = getf("landing_damage", 0.5f, 1000.0f);
        st.blast_damage = getf("blast_damage", 0.5f, 1000.0f);
        st.blast_size = static_cast<float>(geti("blast_size_percent", 25, 300)) / 100.0f;
        st.blast_cooldown_ticks = (301 * geti("blast_cooldown_percent", 0, 500) + 50) / 100;
        st.damage_taken = static_cast<float>(geti("damage_taken_percent", 0, 1000)) / 100.0f;
        char sb[480];
        std::snprintf(sb, sizeof sb, "settings: charge %d bolts x%d max %d cost %d start %d | rocket %d bolts max %d start %d dmg %.2f radius %.2f per volley %d cone %.4f | cannon %d bolts max %d start %d | "
                      "punch %.1f landing %.1f blast dmg %.1f size %.2f cooldown %d ticks | taken x%.2f | pda x%d crates every %d (%d rockets, %d cannon)",
                      st.charge_price, 1, st.max_charges, st.charge_cost, st.start_charges, st.rocket_price, st.max_rockets, st.start_rockets, st.rocket_damage, st.rocket_radius, st.rockets_per_volley, st.aim_cone,
                      st.cannon_price, st.max_cannon, st.start_cannon, st.punch_damage, st.landing_damage, st.blast_damage, st.blast_size, st.blast_cooldown_ticks, st.damage_taken, st.pda_markup,
                      st.crate_every, st.crate_rockets, st.crate_cannon);
        mod.info(sb);
    }

    // After the game's own hero update (which draws him), hide him while Giant Clank is on.
    // The game's own Giant Clank mode (Hero.vehicle_mode == 2) drives the camera, the vehicle health gauge, the damage rules and the
    // HUD from shared code that is in every level, but the hero's update in vehicle mode expects Giant Clank's moby. So the byte is
    // 0 while Ratchet's own update runs and 2 for everything else in the frame.
    // The Giant Clank camera, native route (research/findings/109): after the game's follow camera applies its overrides, request the preset's
    // distance and height (follow_cam_vehicle2 12 and 15) through the game's own setters; its solver owns the placement, the wall pull-in and the
    // pan. The mod does not set the camera. GC_DEBUG_MODCAM=1 falls back to the mod's own camera (giant_camera).
    mod.hook<openrac::rac1::FollowCamera_ApplyOverrides>([&mod](auto original, std::uint32_t moby) {
        original(moby);
        if (gcmod::dev_env("GC_DEBUG_MODCAM") || !g.giant || g_dying || g_ss.active) return;
        using SetDistPal = void (*)(float, float, int);   // PAL func_L00_002E9900(distance, ease, copy_slot)
        using SetDistNtsc = void (*)(int, float, float);  // NTSC FUN_L00_002e8450(copy_slot, distance, ease)
        using SetHeight = void (*)(float, float);
        static void* set_dist_raw = mod.api().function(gcmod::fname("func_L00_002E9900"));
        static auto set_height = reinterpret_cast<SetHeight>(mod.api().function(gcmod::fname("func_L00_002E9968")));
        if (!set_dist_raw || !set_height) return;
        // Playtest 8 (Batalia): the preset's 12 / 15 looked down too steeply (51 degrees) to see ahead; 14 / 10 looks along about 31 degrees (the focus is his feet + 1.5). GC_DEBUG_CAMDH=dist,height.
        static float cam_dist = 14.0f, cam_height = 10.0f;
        static bool cam_read = false;
        if (!cam_read) { cam_read = true; if (const char* e = gcmod::dev_env("GC_DEBUG_CAMDH")) std::sscanf(e, "%f,%f", &cam_dist, &cam_height); }
        // Playtest 9: with the camera in front of him and him walking toward it, the camera came close (the native preset's 0.003 ease gives the distance back
        // slowly): the distance returns faster (GC_DEBUG_CAMEASE overrides; the height keeps the preset's ease).
        static float cam_ease = gcmod::dev_env("GC_DEBUG_CAMEASE") ? static_cast<float>(std::atof(gcmod::dev_env("GC_DEBUG_CAMEASE"))) : 0.02f;
        if (mod.version() == "ntsc") reinterpret_cast<SetDistNtsc>(set_dist_raw)(0, cam_dist, cam_ease);
        else reinterpret_cast<SetDistPal>(set_dist_raw)(cam_dist, cam_ease, 0);
        set_height(cam_height, 0.003f);
        if (gcmod::dev_env("GC_DEBUG_CAMLOG")) {   // CAMNAT (dev): the game's own camera after the requests, against the hero
            static int nk = 0;
            if (++nk % 10 == 0) {
                const auto mem = mod.memory();
                openrac_camera cv{};
                cv.size = sizeof cv;
                if (mod.api().camera_view(&cv) == OPENRAC_HOOK_OK) {
                    const float hx = mem.read<float>(kHeroBase + 0x80), hy = mem.read<float>(kHeroBase + 0x84), hz = mem.read<float>(kHeroBase + 0x88);
                    char bn[260];
                    std::snprintf(bn, sizeof bn, "CAMNAT t%d hero %.2f %.2f %.2f eye-hero %.2f %.2f %.2f fwd %.4f %.4f %.4f yaw %.4f", nk, hx, hy, hz, cv.eye[0] - hx, cv.eye[1] - hy, cv.eye[2] - hz, cv.forward[0], cv.forward[1], cv.forward[2],
                                  mem.read<float>(mod.relocate_level(0, kCameraYaw)));
                    mod.info(bn);
                }
            }
        }
    });
    mod.hook<openrac::rac1::Hero_Update>([&mod](auto original) {
        gcmod::lag::Scope lag_hero("Hero_Update");   // LAGFIX (research/findings/52): the game's own update, timed
        disarm_for_native_giant(mod);
        const bool native_giant = native_giant_active(mod);
        if (!g.giant && !native_giant) restore_ratchet_capsule(mod);
        const auto status = mod.play_status();
        const auto mem = mod.memory();
        // The native equip path reads item_defs.f18 to choose a held-arm blend.
        // Item 36 borrows Blaster records for the menus, but has no model in Ratchet's hand.
        const auto item_defs = gcmod::W.owned &&
                               status.phase == OPENRAC_PLAY_PLAYING && !native_giant && !gcmod::dev_env("GC_DEBUG_HELDMODEL")
            ? mod.api().relocate_level_data(0, gcmod::D.defs_l0) : 0u;
        const auto arm_pose = item_defs + gcmod::kItemGiantClank * 0x4C + 0x18;
        const auto borrowed_pose = item_defs != 0 ? mem.read<std::int32_t>(arm_pose) : 0;
        if (borrowed_pose != 0) mem.write<std::int32_t>(arm_pose, 0);
        original();
        if (borrowed_pose != 0 && mod.play_status().loads == status.loads &&
            mem.read<std::int32_t>(arm_pose) == 0)
            mem.write<std::int32_t>(arm_pose, borrowed_pose);
        if (body.loads != ~0u && body.loads != mod.play_status().loads) return;
        const auto hero_memory = mod.memory();
        if (hero_memory.read<std::int32_t>(kHeroBase + 0x22A8) <= 0 ||
            hero_memory.read<std::uint8_t>(kHeroBase + 0x20B1) != 0)
            gcmod::hud_icons_suspend(mod, "native death or fall fade");
        if (g.giant) gcmod::sounds_suppress_ratchet_hurt(mod);
        if (g.giant) {   // playtest 16: the borrowed Blaster record of item 36 let the game's weapon lock-on draw its green target mark on enemies while Giant Clank: no lock (items[6].locked_on 0x12B0, lock_target 0x12B8; the mod's rockets pick their own target)
            hero_memory.write<std::int32_t>(kHeroBase + 0x12B0, 0);
            hero_memory.write<std::uint32_t>(kHeroBase + 0x12B8, 0);
        }
        if (gcmod::dev_env("GC_DEBUG_ORDER") && g.giant) { ++g_order_log; if (g_order_log < 14) mod.info("order: hero_update end"); }
        {   // Ratchet on his back. The cling animation (0x81) is in Ratchet's data only in the two Giant Clank levels, so only there the game's own
            // animation of him is used (any other level crashes on a sequence it does not have); elsewhere his moby is hidden (his model follows below)
            const int lv = mod.play_status().level;
            const bool native_cling = (lv == 15 || lv == 18) && gcmod::dev_env("GC_DEBUG_NATIVE_RIDER") != nullptr;   // developers: the game's own bone attachment, for A/B checks only
            // The mod only owns Ratchet's visibility while it hides him (Giant Clank, the transform scene): it hides each tick and shows him once when that
            // ends. Calling moby_hide(false) every tick cleared the game's own hide (flag bit 0: the vendor menu, cutscenes), which showed him in the vendor view.
            if (body.hero_slot >= 0) {
                const bool hide = (g.giant || g_ss.active) && !native_cling;
                if (hide) { mod.moby_hide(body.hero_slot, true); g_hero_hidden_by_mod = true; }
                else if (g_hero_hidden_by_mod) { mod.moby_hide(body.hero_slot, false); g_hero_hidden_by_mod = false; }
            }
            // Showing the rider is done in on_frame, from the joints of THIS frame's body evaluation (natively the rider is posed from the current pose,
            // hero_idle_and_animation.c:802-820, findings sol/native-rider.md). Here only the hide: this hook runs before on_frame, so the joints it
            // would use are the previous frame's (a one-frame lag against the body, an audit point).
            if (!(g.giant && !g_dying && !native_cling && !g_ss.active)) pose_rider_props(mod, body.jw, mod.memory().read<float>(kHeroBase + 0x98), false);
            if (g.giant && !g_dying && native_cling) attach_rider(mod, body.jw, mod.memory().read<float>(kHeroBase + 0x98));
        }
        if (g.giant) { hide_hero_items(mod, true); body.hidden_hero = true; }
        else if (g_board_after_shrink == mod.play_status().loads) { hide_hero_items(mod, true); body.hidden_hero = true; }   // playtest 16: the boarding shrink shows Clank, not Ratchet: the gear (g.giant is already off here) stays hidden through the scene and until the entry is requested (hidden_hero: the normal path shows it again if he walks off)
        else if (g_boarded_loads == mod.play_status().loads) hide_hero_items(mod, true);   // playtest 15: the shrink before boarding ended with Ratchet's gear shown (the scene end puts it back) while the game's own ship entry hides Ratchet himself: his gadgets hung there; they stay hidden until the level changes
        if (g.giant && !gcmod::dev_env("GC_DEBUG_NO_PUNCH_MOVE")) {   // the Square's lunge (findings 106): the native per-tick step along his yaw, after the game's update
            int prec = 0;
            float paf = 0.0f;
            if (gcmod::combat_punch_frame(prec, paf)) {
                const auto mem = mod.memory();
                if (prec == 0 && paf < 8.6f && gcmod::dev_env("GC_DEBUG_LUNGE_AT")) {   // developers: place him once at the punch's start (x,y,z,yaw), for the wall test
                    static bool s_placed = false;
                    float at[4] = {0.0f, 0.0f, 0.0f, 0.0f};
                    if (!s_placed && std::sscanf(gcmod::dev_env("GC_DEBUG_LUNGE_AT"), "%f,%f,%f,%f", &at[0], &at[1], &at[2], &at[3]) == 4) {
                        for (int i = 0; i < 3; ++i) mem.write<float>(kHeroBase + 0x80 + 4 * i, at[i]);
                        mem.write<float>(kHeroBase + 0x98, at[3]);
                        s_placed = true;
                    }
                }
                const float pz = mem.read<float>(kHeroBase + 0x88);
                const float step = gcmod::combat_punch_advance(prec, paf, pz);
                if (gcmod::dev_env("GC_DEBUG_LUNGE")) {   // developers: every punch tick (rec, anim frame, step, feet z, yaw, the place's x,y)
                    char lb[220];
                    const float yw = mem.read<float>(kHeroBase + 0x98);
                    const float cq[3] = {mem.read<float>(kHeroBase + 0x80) + step * std::cos(yw), mem.read<float>(kHeroBase + 0x84) + step * std::sin(yw), pz};
                    std::snprintf(lb, sizeof lb, "lunge tick rec %d af %.2f step %.4f z %.3f yaw %.4f at %.3f %.3f cand_squeezed %d", prec, paf, step, pz, yw, mem.read<float>(kHeroBase + 0x80), mem.read<float>(kHeroBase + 0x84), step > 0.0f && giant_squeezed(mod, cq) ? 1 : 0);
                    mod.info(lb);
                }
                if (step > 0.0f) {
                    const float yaw = mem.read<float>(kHeroBase + 0x98);
                    const float cand[3] = {mem.read<float>(kHeroBase + 0x80) + step * std::cos(yaw), mem.read<float>(kHeroBase + 0x84) + step * std::sin(yaw), pz};
                    if (giant_squeezed(mod, cand)) {   // a wall or ceiling would be inside his capsule: he stops here
                        gcmod::combat_punch_stop();
                        if (gcmod::dev_env("GC_DEBUG_LUNGE")) mod.info("lunge: stopped at " + std::to_string(cand[0]) + "," + std::to_string(cand[1]));
                    } else {
                        mem.write<float>(kHeroBase + 0x80, cand[0]);
                        mem.write<float>(kHeroBase + 0x84, cand[1]);
                    }
                }
            }
        }
        {   // movement: Giant Clank's speed and jump
            const auto mem = mod.memory();
            if (g.giant && !g_speed_applied) {
                g_saved_speed_scale = mem.read<float>(kHeroBase + kSpeedScaleField);
                g_speed_applied = true;
            }
            if (g.giant) {
                mem.write<float>(kHeroBase + kSpeedScaleField, g_saved_speed_scale * kSpeedScale);
                const float vz = mem.read<float>(kHeroBase + 0xE8);
                if (!g_cross_launch && g_prev_vz < 0.03f && vz > 0.1f) mem.write<float>(kHeroBase + 0xE8, vz * kJumpBoost);  // take-off
                g_prev_vz = mem.read<float>(kHeroBase + 0xE8);
            } else if (g_speed_applied) {
                mem.write<float>(kHeroBase + kSpeedScaleField, g_saved_speed_scale);
                g_speed_applied = false;
            }
        }
        if (g.giant && !g_dying && mod.play_status().phase == OPENRAC_PLAY_PLAYING) {   // the ledge step: pushing against a step he cannot walk over, he is lifted onto it
            static float px = 0.0f, py = 0.0f;
            const auto mem = mod.memory();
            const float x = mem.read<float>(kHeroBase + 0x80), y = mem.read<float>(kHeroBase + 0x84);
            const float lx = static_cast<float>(g_dbg_stick[2]) - 128.0f, ly = static_cast<float>(g_dbg_stick[3]) - 128.0f;
            const float yaw = mem.read<float>(kHeroBase + 0x98);
            const float forward = (x - px) * std::cos(yaw) + (y - py) * std::sin(yaw);
            if (!gcmod::dev_env("GC_DEBUG_NOLIFT")) giant_step_up(mod, lx * lx + ly * ly > 40.0f * 40.0f, forward);
            px = x; py = y;
        }
        if (g.giant) {  // Giant Clank's collision capsule (the game's own, measured in Quartu)
            const auto mem = mod.memory();
            if (!g_capsule.owned) {
                g_capsule.owned = true;
                g_capsule.loads = mod.play_status().loads;
                g_capsule.hero_moby = mem.read<openrac::gaddr>(kHeroBase + 0x2080);
                for (unsigned i = 0; i < 6; ++i)
                    g_capsule.original[i] = mem.read<float>(kHeroBase + kCapsuleFields[i]);
            }
            if (const char* e = gcmod::dev_env("GC_DEBUG_CAPBOT")) kGiantCapsule[1] = kGiantCapsule[3] = static_cast<float>(std::atof(e));   // dev: the capsule's lower sphere centre (findings/120)
            if (const char* e = gcmod::dev_env("GC_DEBUG_CAPTOP")) kGiantCapsule[0] = kGiantCapsule[2] = static_cast<float>(std::atof(e));
            for (unsigned i = 0; i < 5; ++i) mem.write<float>(kHeroBase + kCapsuleFields[i], kGiantCapsule[i]);
            // What Ratchet can do and Giant Clank cannot (the original mode's states never run these): no heli-pack hover or pack jumps
            // (pack_disabled), no double or high jump, no ledge grab (its probe is skipped while the cooldown is set), no wall jump.
            mem.write<std::int16_t>(kHeroBase + 0x22D8, 1);
            mem.write<std::uint8_t>(kHeroBase + 0x4AF, 0);
            mem.write<std::uint8_t>(kHeroBase + 0x4AE, 0);
            mem.write<std::int16_t>(kHeroBase + 0x1B0, 1);
            mem.write<std::int32_t>(kHeroBase + 0x1B4, 0);
            // How enemies see him: they aim at body_center (feet + 4 in his mode, 0.7 for Ratchet) and test his moby's collision blob, which scales
            // with the moby (the class-419 moby is 0.75, Ratchet's 0.1458). His moby is hidden here (his model is the props), so it carries the size.
            mem.write<float>(kHeroBase + 0xD0, mem.read<float>(kHeroBase + 0x80));
            mem.write<float>(kHeroBase + 0xD4, mem.read<float>(kHeroBase + 0x84));
            mem.write<float>(kHeroBase + 0xD8, mem.read<float>(kHeroBase + 0x88) + 4.0f);
            mem.write<float>(kHeroBase + 0x2288, 15.0f);
            mem.write<float>(kHeroBase + 0x228C, 3.0f);
            if (const std::uint32_t hm = mem.read<std::uint32_t>(kHeroBase + 0x2080)) if (mod.moby_slot_of(hm) >= 0) {
                const float s = mem.read<float>(hm + 0x2C);
                if (s > 0.01f && s < 0.5f) g_ratchet_scale = s;   // Ratchet's own scale, kept for the model and for the way back
                constexpr float giant_scale = 0.75f;
                mem.write<float>(hm + 0x2C, giant_scale);

                // Keep Ratchet's horizontal clearance for other mobys' movement probes.
                // Primitive 1 handles damage queries. The hero's own terrain capsule uses +0x234.
                const auto blob = mem.read<openrac::gaddr>(hm + 0x94);
                if (blob && mem.read<std::uint16_t>(hm + 0xA6) == 0 &&
                    mem.read<std::int32_t>(kHeroBase + 0x1CC) == 0) {
                    constexpr float ratchet_radius = 0.45f;
                    mem.write<float>(blob + 0x2C, ratchet_radius * 1024.0f / giant_scale);
                }
            }
            g_mechanics_off = true;
        } else if (g_mechanics_off) {   // Ratchet again: his abilities back
            const auto mem = mod.memory();
            mem.write<std::int16_t>(kHeroBase + 0x22D8, 0);
            mem.write<std::int16_t>(kHeroBase + 0x1B0, 0);
            if (const std::uint32_t hm = mem.read<std::uint32_t>(kHeroBase + 0x2080)) if (mod.moby_slot_of(hm) >= 0) mem.write<float>(hm + 0x2C, g_ratchet_scale);
            g_mechanics_off = false;
        }
    });

    mod.hook<openrac::rac1::Ship_InitTransition>([&mod](auto original, std::int32_t mode) {
        // Flight swaps the render and HUD banks during the native call itself.
        gcmod::hud_icons_suspend(mod, "ship transition");
        g_board_after_shrink = ~0u;
        g_vendor_open_req = false;
        g_vendor_resume = false;
        g_vendor_near = 0;
        restore_ratchet_capsule(mod);
        gcmod::sounds_transform_stop(mod);
        if (body.loads == mod.play_status().loads && (g.giant || g_ss.active)) {
            const auto mem = mod.memory();
            g.giant = false;
            g_dying = false;
            g_gc_hp = kGiantHp;
            g_squeeze = 0;
            g.hold_ticks = 0;
            g.combo_latched = true;
            gcmod::In = {};
            body.grow = 0.0f;

            reset_giant_action(mod);
            blob_patch(mod, false);
            draw_distance_tick(mod, false);
            gcmod::hudgfx_draw(mod, 0, 0, gcmod::S.max_rockets, 0, gcmod::S.max_cannon, false, false, nullptr, nullptr);
            pose_rider_props(mod, body.jw, 0.0f, false);
            skinned::hide(mod, skinned::s.giant_play, true);
            for (int id : body.props) if (id >= 0) mod.prop_hide(id, true);
            if (g_ss.active) {
                g_ss.active = false;
                scene_hide_props(mod);
                for (int id : g_ss.clank_props) if (id >= 0) mod.prop_remove(id);
                g_ss.clank_props.clear();
                baked::release(mod);
                assets.scene.end();
                scene_fov_restore(mod);
                skinned::hide(mod, skinned::s.giant_scene, true);
                skinned::hide(mod, skinned::s.clank, true);
            }
            mod.api().camera_set(mod.handle(), nullptr);
            g_cam_set_valid = false;

            if (body.hidden_hero) {
                hide_hero_items(mod, false);
                body.hidden_hero = false;
            }
            if (g_hero_hidden_by_mod && body.hero_slot >= 0) mod.moby_hide(body.hero_slot, false);
            g_hero_hidden_by_mod = false;
            mem.write<std::uint8_t>(kHeroBase + 0x20A4, 0);
            if (g_speed_applied) {
                mem.write<float>(kHeroBase + kSpeedScaleField, g_saved_speed_scale);
                g_speed_applied = false;
            }
            if (g_mechanics_off) {
                mem.write<std::int16_t>(kHeroBase + 0x22D8, 0);
                mem.write<std::int16_t>(kHeroBase + 0x1B0, 0);
                const auto hero = mem.read<openrac::gaddr>(kHeroBase + 0x2080);
                if (hero && mod.moby_slot_of(hero) >= 0) mem.write<float>(hero + 0x2C, g_ratchet_scale);
                g_mechanics_off = false;
            }
            mod.info("ship transition: Giant Clank state released before flight");
        }
        original(mode);
    });

    mod.hook<openrac::rac1::Moby_Class751_Update>([&mod](auto original, std::uint32_t pool) {
        // Novalis activates the water tiles from clip volumes around Ratchet's eye.
        // The larger follow camera can enter a different volume from the player.
        if (mod.loaded_level() != 1 || !g.giant) {
            original(pool);
            return;
        }
        const auto mem = mod.memory();
        const auto volumes = mem.read<openrac::gaddr>(pool + 0x78);
        const auto contains = mod.function<int (*)(openrac::gaddr, int)>(gcmod::fname("func_00215570"));
        if (!volumes || !contains || mem.read<std::uint8_t>(pool + 0x20) != 1) {
            original(pool);
            return;
        }

        // PAL level 1's water update reads this camera position for activation.
        // It queues the draw callback, which still uses the real view later.
        const openrac::gaddr camera = gcmod::D.l01_camera;
        constexpr unsigned groups = 7;
        openrac::StackFrame scratch(mod, 64);
        const auto eye = scratch.address();
        const auto feet = eye + 16;
        const auto active_volumes = feet + 16;
        for (unsigned i = 0; i < 3; ++i) {
            const float p = mem.read<float>(kHeroBase + 0x80 + i * 4);
            mem.write<float>(feet + i * 4, p);
            mem.write<float>(eye + i * 4, p + (i == 2 ? 1.5f : 0.0f));
        }
        mem.write<float>(feet + 12, 1.0f);
        mem.write<float>(eye + 12, 1.0f);
        const auto table = mem.read<openrac::gaddr>(mod.relocate(gcmod::D.clip_table));   // clip_volume_table
        const auto sample = active_volumes;   // temporary Vec4, replaced by the volume list before the native call
        const float px = mem.read<float>(feet), py = mem.read<float>(feet + 4), pz = mem.read<float>(feet + 8);
        openrac_camera view{};
        view.size = sizeof view;
        const bool looking_down = mod.api().camera_view(&view) == OPENRAC_HOOK_OK && view.forward[2] < -0.1f;
        const float cam_x = mem.read<float>(camera), cam_y = mem.read<float>(camera + 4), cam_z = mem.read<float>(camera + 8);
        unsigned camera_mask = 0, eye_mask = 0, feet_mask = 0, projected_mask = 0;
        std::int32_t camera_volume = -1, eye_volume = -1, feet_volume = -1, projected_volume = -1;
        float projected[3] = {};
        for (unsigned i = 0; i < groups; ++i) {
            const auto id = mem.read<std::int32_t>(volumes + i * 4);
            if (id < 0) continue;
            if (contains(camera, id)) { camera_mask |= 1u << i; camera_volume = id; }
            if (contains(eye, id)) { eye_mask |= 1u << i; eye_volume = id; }
            if (contains(feet, id)) { feet_mask |= 1u << i; feet_volume = id; }
            if (!table || ((camera_mask | eye_mask | feet_mask) & (1u << i))) continue;

            // The ship and the higher follow camera can both sit above a shallow volume.
            // Test the point below the player and the downhill sightline at the native box centre height.
            const float z = mem.read<float>(table + static_cast<openrac::gaddr>(id) * 0x80 + 0x38);
            const auto test_point = [&](float x, float y) {
                mem.write<float>(sample, x);
                mem.write<float>(sample + 4, y);
                mem.write<float>(sample + 8, z);
                mem.write<float>(sample + 12, 1.0f);
                if (!contains(sample, id)) return false;
                projected_mask |= 1u << i;
                projected_volume = id;
                projected[0] = x; projected[1] = y; projected[2] = z;
                return true;
            };
            constexpr float reach = 32.0f;
            if (pz > z && pz - z <= reach && test_point(px, py)) continue;
            if (looking_down) {
                const float distance = (z - cam_z) / view.forward[2];
                if (distance > 0.0f && distance <= reach)
                    test_point(cam_x + view.forward[0] * distance, cam_y + view.forward[1] * distance);
            }
        }
        const unsigned active = camera_mask | eye_mask | feet_mask | projected_mask;
        if (gcmod::dev_env("GC_DEBUG_WATER")) {
            static unsigned previous = ~0u;
            const unsigned masks = camera_mask | (eye_mask << 7) | (feet_mask << 14) | (projected_mask << 21);
            if (masks != previous) {
                mod.info("Novalis water masks camera " + std::to_string(camera_mask) + " eye " + std::to_string(eye_mask) +
                         " feet " + std::to_string(feet_mask) + " projected " + std::to_string(projected_mask) + " active " + std::to_string(active));
                previous = masks;
            }
        }
        if (active == camera_mask) {
            original(pool);
            return;
        }

        // Give the native update the union of eligible groups for this call.
        // Test each eligible group against the same passing clip volume.
        const auto reference = camera_mask ? camera_volume : eye_mask ? eye_volume : feet_mask ? feet_volume : projected_volume;
        for (unsigned i = 0; i < groups; ++i)
            mem.write<std::int32_t>(active_volumes + i * 4, (active & (1u << i)) ? reference : -1);
        float saved[3];
        if (!camera_mask) {
            const auto point = eye_mask ? eye : feet;
            for (unsigned i = 0; i < 3; ++i) {
                saved[i] = mem.read<float>(camera + i * 4);
                mem.write<float>(camera + i * 4, (eye_mask || feet_mask) ? mem.read<float>(point + i * 4) : projected[i]);
            }
        }
        mem.write<openrac::gaddr>(pool + 0x78, active_volumes);
        original(pool);
        mem.write<openrac::gaddr>(pool + 0x78, volumes);
        if (!camera_mask) {
            for (unsigned i = 0; i < 3; ++i) mem.write<float>(camera + i * 4, saved[i]);
        }
    });

    gcmod::shop_init(mod);   // Options -> Giant Clank: buy the ability and ammunition

    // The vendor: Giant Clank is one more row of the game's own vendor menu (item id 0x24, which the game never uses), bought with
    // the game's own purchase flow at the price this mod writes into the game's price table.
    mod.hook<openrac::rac1::Vendor_BuildItemList>([&mod](auto original, std::int32_t skip_unflagged) {
        const bool force = gcmod::dev_env("GC_DEBUG_VENDOR") != nullptr;
        const std::int32_t arg = force ? 0 : skip_unflagged;
        original(arg);
        if (gcmod::dev_env("GC_DEBUG_VROWS")) {   // developers: the rows the game's own build made (item/kind/model class)
            const auto mem = mod.memory();
            const openrac::gaddr dlg = mod.api().relocate_level_data(0, gcmod::D.dialog_l0);
            const openrac::gaddr defs = mod.api().relocate_level_data(0, gcmod::D.defs_l0);
            std::string rows = "VROWS build skip " + std::to_string(skip_unflagged) + ":";
            for (int i = 0; i < mem.read<std::int32_t>(dlg + 0x210) && i < 16; ++i) {
                const auto id = mem.read<std::int32_t>(dlg + 0xD0 + i * 0x14);
                rows += " [" + std::to_string(id) + "/" + std::to_string(mem.read<std::int32_t>(dlg + 0xD0 + i * 0x14 + 4)) + " cls " + std::to_string(mem.read<std::int32_t>(defs + id * 0x4C + 0x10)) + "]";
            }
            mod.info(rows);
        }
        if (gcmod::vendor_list_ammo_begin(mod)) original(arg);   // the ammunition ids' flags are set: the game lists their rows in its own build (the PDA's too: its ammunition at twice the price)
        if (skip_unflagged && !force) { gcmod::vendor_list_finish(mod); gcmod::vendor_select_purchased_charge(mod); return; }   // the PDA lists ammunition rows only: an item row (the ability) crashes its menu (a floating model it does not build)
        gcmod::vendor_add_row(mod);
        gcmod::vendor_list_finish(mod);
        gcmod::vendor_select_purchased_charge(mod);
        if (gcmod::dev_env("GC_DEBUG_VENDOR")) {
            const auto mem = mod.memory();
            const openrac::gaddr dlg = mod.api().relocate_level_data(0, gcmod::D.dialog_l0);
            std::string rows;
            for (int i = 0; i < mem.read<std::int32_t>(dlg + 0x210) && i < 16; ++i)
                rows += " [" + std::to_string(mem.read<std::int32_t>(dlg + 0xD0 + i * 0x14)) + "/" + std::to_string(mem.read<std::int32_t>(dlg + 0xD0 + i * 0x14 + 4)) + "]";
            mod.info("vendor rows:" + rows);
        }
        if (gcmod::dev_env("GC_DEBUG_VENDOR")) mod.info("vendor rows built (skip_unflagged " + std::to_string(skip_unflagged) + "), count now " + std::to_string(mod.memory().read<std::int32_t>(mod.api().relocate_level_data(0, gcmod::D.dialog_l0) + 0x210)));
    });

    // The game opens the vendor menu (and the PDA) here: the first list it builds is turned so the cursor starts on the row a stock list picks (findings/119).
    mod.hook<openrac::rac1::Vendor_OpenMenu>([&mod](auto original, std::uint32_t moby) {
        gcmod::vendor_open_begin();
        original(moby);
        gcmod::vendor_open_end();
    });

    {   // the game's own functions for the rider (PAL / NTSC-U symbols of the port's function tables)
        const bool ntsc = mod.version() == "ntsc";
        rider_fns.blend = mod.function<void (*)(std::uint32_t, std::int32_t, std::int32_t, std::int32_t)>(ntsc ? "FUN_00212f90" : "func_00213DE0");
        rider_fns.advance = mod.function<void (*)(std::uint32_t)>(ntsc ? "FUN_0020d580" : "func_L00_002514B8");   // NTSC: moby_anim_advance's entry is verified in the port tables
        rider_fns.build = mod.function<void (*)(std::uint32_t)>(ntsc ? "FUN_L00_00250df8" : "func_L00_00251E30");
        rider_fns.euler = mod.function<void (*)(std::uint32_t, std::uint32_t)>(ntsc ? "FUN_00214598" : "func_002153E8");
        rider_fns.ticks = mod.function<std::int32_t (*)(std::int32_t)>(ntsc ? "FUN_001f96f8" : "func_001F9850");
        if (!rider_fns.ok()) mod.warn("the game's moby functions were not found: Ratchet will not ride on Giant Clank's back");
    }

    // Damage to him is damage to Giant Clank's own health, not to Ratchet's; at 0 he dies, and then so does Ratchet (the game's death).
    mod.hook<openrac::rac1::Hero_TakeDamage>([&mod](auto original, std::int32_t amount) {
        if (!g.giant || g_killing_hero) {
            const auto hp = mod.memory().read<std::int32_t>(kHeroBase + 0x22A8);
            if (amount > 0 && hp == 1)
                gcmod::hud_icons_suspend(mod, "potential lethal hit");
            original(amount);
            return;
        }
        if (g_dying || amount <= 0) return;
        if (gcmod::dev_env("GC_DEBUG_HITS")) mod.info("hit on Giant Clank: raw damage " + std::to_string(amount) + " hp now " + std::to_string(g_gc_hp));
        g_gc_hp -= static_cast<float>(amount) * kHpPerDamage * gcmod::S.damage_taken;
        mod.memory().write<std::int32_t>(kHeroBase + 0x1630, static_cast<std::int32_t>(std::max(0.0f, g_gc_hp)));   // vehicle_hp, as the game keeps it
        if (g_gc_hp <= 0.0f) {
            g_dying = true; g_death_fired = false; gcmod::combat_reset(mod); mod.info("Giant Clank destroyed");
        } else if (!gcmod::combat_busy() && !assets.model.clip_name(kClipHurt).empty()) {
            // Native state 0x5D plays sequence 6 (hero_idle_animation.c:1590-1604); sounds_clip_tick fires banks 225 (f 3.5) and 228 (f 4.0) (sounds.cpp:71).
            body.action_clip = kClipHurt;
            body.action_ticks = std::max(1, static_cast<int>(std::round(assets.model.clip_duration(kClipHurt) * g.ticks_per_second)));
            body.anim_time = 0.0f;
            body.prev_anim_key = -1.0f;
        } else {
            // Mid-attack hit: keep the attack clip playing, still trigger Giant Clank's native hurt vocal (bank 225, sounds.cpp:71).
            static std::int64_t last_hurt_snd = -1000;
            const std::int64_t now = gcmod::fx_clock_now();
            if (now - last_hurt_snd >= 20) { gcmod::sounds_play(mod, 225); last_hurt_snd = now; }
        }
    });

    // The row's mobys and text are set up when the selection changes: the borrowed tables must be in place right before that.
    mod.hook<openrac::rac1::Vendor_InitializeSelected>([&mod](auto original) {
        gcmod::vendor_selected_prepare(mod);
        original();
    });

    // The vendor menu's own update runs every frame it is open: that is how the mod knows a vendor is open.
    mod.hook<openrac::rac1::Vendor_MenuUpdate>([&mod](auto original) {
        gcmod::vendor_menu_tick();
        original();
        gcmod::vendor_purchase_preview(mod);
    });

    // Start an extended-reach visit inside the native vendor update, during
    // gameplay. Opening from on_frame leaves the vendor camera and panels clipped.
    mod.hook<openrac::rac1::Moby_Vendor_Update>([&mod](auto original, std::uint32_t vendor) {
        original(vendor);
        if (!g_vendor_open_req || !g.giant || vendor != g_vendor_near || g_dying || g_ss.active) return;
        const auto status = mod.play_status();
        const auto mem = mod.memory();
        if (status.phase != OPENRAC_PLAY_PLAYING || mem.read<std::uint8_t>(vendor + 0x20) != 2) return;
        static const auto open = mod.function<openrac::rac1::Vendor_OpenMenu::fn>(gcmod::fname("func_L00_0029BA20"));
        if (!open) return;

        g_vendor_open_req = false;
        g.giant = false;
        g.hold_ticks = 0;
        g_squeeze = 0;
        reset_giant_action(mod);
        mem.write<std::uint8_t>(kHeroBase + 0x20A4, 0);
        body.grow = 0.0f;
        restore_ratchet_capsule(mod);
        open(vendor);
        if (mod.play_status().loads == status.loads) {
            mem.write<std::uint8_t>(vendor + 0x20, 3);   // native vendor_update's post-open state
            g_vendor_loads = status.loads;
            g_vendor_resume = true;
            mod.info("vendor opened in native update");
        }
    });

    // The game's own purchase of our row gives item 0x24: that is Giant Clank, not an item.
    mod.hook<openrac::rac1::Item_Give>([&mod](auto original, std::int32_t item, std::int32_t flag) {
        if (item == gcmod::kItemGiantClank) { gcmod::giant_clank_bought(mod, true); return; }
        if (gcmod::dev_env("GC_DEBUG_VLOG") && (item == 0 || item == 1)) mod.info("Item_Give " + std::to_string(item) + " flag " + std::to_string(flag));
        original(item, flag);
    });

    // The pad, before the game reads it: the hold-combo, Giant Clank's attack buttons, the vendor overlay's buttons.
    mod.on_pad([&mod](int port, std::uint8_t* report, std::size_t size) {
        if (port != 0 || size < 2) return;
        static std::uint32_t before = 0;
        const std::uint32_t down = buttons_down(report, size);
        const std::uint32_t edge = down & ~before;
        before = down;
        g_dbg_report_down = down;   // CPADLOG (dev only)
        const auto play = mod.play_status();
        const auto phase = play.phase;
        if (phase == OPENRAC_PLAY_LOADING || phase == OPENRAC_PLAY_SCENE) {
            gcmod::In = {};
            gcmod::g_circle_held = false;
            gcmod::g_cross_edge = false;
            g.hold_ticks = 0;
            return;
        }
        const bool triangle = (edge & OPENRAC_PAD_TRIANGLE) != 0;
        const bool playable = phase == OPENRAC_PLAY_PLAYING && !g_dying &&
            mod.memory().read<std::int32_t>(kHeroBase + 0x22A8) > 0;
        if (g_board_after_shrink != ~0u && (g_board_after_shrink != play.loads || g_dying))
            g_board_after_shrink = ~0u;
        if (playable && !g.giant && !g_ss.active && g_board_after_shrink == play.loads) {
            const auto mem = mod.memory();
            const float dx = mem.read<float>(kHeroBase + 0x80) - g_ship_board_position[0];
            const float dy = mem.read<float>(kHeroBase + 0x84) - g_ship_board_position[1];
            const float dz = mem.read<float>(kHeroBase + 0x88) - g_ship_board_position[2];
            const auto request = mod.relocate_level(0, gcmod::D.ship_request_l0);
            if (!(dx * dx + dy * dy + dz * dz < 9.0f) ||
                mem.read<std::uint8_t>(kHeroBase + 0x20B1) != 0) {
                g_board_after_shrink = ~0u;
            } else if (request) {
                g_board_after_shrink = ~0u;
                g_boarded_loads = play.loads;
                // Resume the boarding request accepted before the animation.
                // The normal level loop still owns help teardown and ship entry.
                gcmod::hud_icons_suspend(mod, "ship boarding");
                mem.write<std::int16_t>(mod.relocate(gcmod::D.ship_index) + 2, 0);
                mem.write<std::int32_t>(request, 1);
                mod.info("ship boarding: requested native entry after shrink");
                log_mobys_near_hero(mod, "at the entry request");
                return;
            }
        }
        if (playable && triangle && boarding_prompt(mod)) {
            // No HUD release here: the shrink scene keeps the charge key like every transformation scene (released, the weapon's native charge box drew a
            // crossed-out chicken tile during the shrink); it is released when the native boarding request is issued below.
            if (g.giant && !g_ss.active && start_transform(mod, false)) {
                g_board_after_shrink = play.loads;
                // The shrink scene owns the visible model. Give native movement
                // back its normal capsule before it can push us off the ship pad.
                g.giant = false;
                restore_ratchet_capsule(mod);
                const auto mem = mod.memory();
                for (int i = 0; i < 3; ++i)
                    g_ship_board_position[i] = mem.read<float>(kHeroBase + 0x80 + 4 * i);
                mem.write<float>(kHeroBase + 0xE0, 0.0f);
                mem.write<float>(kHeroBase + 0xE4, 0.0f);
                gcmod::In = {};
                gcmod::g_circle_held = false;
                gcmod::g_cross_edge = false;
                g.hold_ticks = 0;
                g.combo_latched = true;
                mod.info("ship boarding: shrinking before entry");
                log_mobys_near_hero(mod, "at the shrink");
            }
        }
        if (g.giant && phase == OPENRAC_PLAY_PLAYING && (edge & OPENRAC_PAD_START)) {
            gcmod::hud_icons_suspend(mod, "pause input");
        }
        if (g_vendor_resume || (g.giant && phase == OPENRAC_PLAY_MENU)) {
            gcmod::In = {};
            gcmod::g_circle_held = false;
            gcmod::g_cross_edge = false;
            g.hold_ticks = 0;
            if (down == 0) g.combo_latched = false;
            return;   // Pause, vendor and dialogue menus consume the original buttons themselves.
        }
        for (int i = 0; i < 6 && static_cast<std::size_t>(i + 2) < size; ++i) g_dbg_stick[i] = report[i + 2];   // CAMLOG (dev only)
        // Circle on the equipped Giant Clank item transforms; holding R3 turns him back (playtest 12).
        const std::uint32_t combo = g.giant ? static_cast<std::uint32_t>(OPENRAC_PAD_R3) : 0u;
        if (combo != 0 && (down & combo) == combo) {
            // findings/110: no hold while he falls or dies (fall_fade_pending, the death): the hold then waits for a release and a new press
            const bool fading = g_dying || mod.memory().read<std::uint8_t>(kHeroBase + 0x20B1) != 0;
            if (fading) { g.hold_ticks = 0; g.combo_latched = true; }
            else if (!g.combo_latched) ++g.hold_ticks;
        } else {
            g.hold_ticks = 0;
            if ((down & combo) == 0) g.combo_latched = false;
        }
        std::uint32_t take = g_overlay_buttons;   // the vendor overlay's buttons while a vendor menu is open
        gcmod::g_circle_held = g.giant && (down & OPENRAC_PAD_CIRCLE) != 0;
        gcmod::g_cross_edge = g.giant && (edge & OPENRAC_PAD_CROSS) != 0;
        if (g.giant) {  // his attacks are his own: the game must not see them (the wrench, the weapon, the quick select)
            gcmod::In.circle |= (edge & OPENRAC_PAD_CIRCLE) != 0;
            // CPADLOG begin (findings/80 section 13, dev only): the Circle edge on the same counter as ACT and PART (fx_clock_now)
            if ((edge & OPENRAC_PAD_CIRCLE) != 0 && gcmod::dev_env("GC_DEBUG_CIRCLETRACE")) mod.info("CT pad circle edge at fx clock " + std::to_string(gcmod::fx_clock_now()));
            // CPADLOG end
            gcmod::In.square |= (edge & OPENRAC_PAD_SQUARE) != 0;
            // The native item selector is blocked by the timed HUD's active interaction.
            const auto mem = mod.memory();
            const auto selector = mem.read<std::int32_t>(mod.relocate_level(0, gcmod::D.selector_l0));
            const bool prompt = selector != 0;
            if (gcmod::dev_env("GC_DEBUG_PROMPTLOG")) {   // developers: the timed HUD's selector word and the phase while Triangle is pressed or the prompt changes
                static std::int32_t last = -1;
                if (selector != last || (edge & OPENRAC_PAD_TRIANGLE)) { mod.info("PROMPT selector 0x" + std::to_string(static_cast<std::uint32_t>(selector)) + " phase " + std::to_string(static_cast<int>(phase)) + " triangle_edge " + std::to_string((edge & OPENRAC_PAD_TRIANGLE) != 0) + " vmode " + std::to_string(mem.read<std::uint8_t>(kHeroBase + 0x20A4))); last = selector; }
            }
            if (g_vendor_near != 0 && phase == OPENRAC_PLAY_PLAYING && (edge & OPENRAC_PAD_TRIANGLE) != 0) {
                g_vendor_open_req = true;
                gcmod::In.triangle = false;
                take |= OPENRAC_PAD_TRIANGLE;
            } else if (prompt || phase != OPENRAC_PLAY_PLAYING) {
                gcmod::In.triangle = false;
                take &= ~OPENRAC_PAD_TRIANGLE;
            } else {
                gcmod::In.triangle |= (edge & OPENRAC_PAD_TRIANGLE) != 0;
                take |= OPENRAC_PAD_TRIANGLE;
            }
            take |= OPENRAC_PAD_CIRCLE | OPENRAC_PAD_SQUARE | OPENRAC_PAD_R1 | OPENRAC_PAD_R2 | OPENRAC_PAD_L1 | OPENRAC_PAD_L2 | OPENRAC_PAD_R3 | OPENRAC_PAD_L3;   // (R3 and L3 switch the game's camera into its own modes, which would not agree with the sprites placed in front of the mod's camera)
        }
        gcmod::In.l1 |= (edge & OPENRAC_PAD_L1) != 0;
        gcmod::In.r1 |= (edge & OPENRAC_PAD_R1) != 0;
        if (g.hold_ticks == 0 && !g.combo_latched) {}   // (a hold in progress keeps its buttons; see below)
        if (g.hold_ticks > 0 && !g.giant) take &= ~(OPENRAC_PAD_L1 | OPENRAC_PAD_R1);   // the combo is not a vendor purchase (as Giant Clank the game must not see L1+R1 either: it is its first-person view, playtest 8)
        if (g.giant && size >= 6 && gcmod::combat_busy()) { report[4] = report[5] = 0x80; }   // the original's attack states (0x5F 0x60 0x61) stand still: target speed 0, a slow turn at most (hero_movement.c:2282-2403)
        if ((g_dying || g_ss.active) && size >= 6) { take = 0xFFFF; report[2] = report[3] = report[4] = report[5] = 0x80; }   // no control while he falls apart
        if (g.giant && size >= 6 && gcmod::dev_env("GC_DEBUG_STICK")) {   // developers: the right stick held to one side for a while (a camera pan)
            static int st = 0;
            if (++st > 100 && st < 220) report[2] = 0xFF;
        }
        report[0] |= static_cast<std::uint8_t>(take & 0xFF);
        report[1] |= static_cast<std::uint8_t>((take >> 8) & 0xFF);
    });

    // Once a tick: the countdown on screen, and the change when the hold is long enough.
    if (gcmod::dev_env("GC_PROBE_LAND")) gcmod::probe_native::register_hits(mod);   // LANDPROBE (findings/77)
    // Ammo crates drop the Giant Clank ammunitions (ammo_crates.cpp): the game's own chooser runs first, then the crate's item is set.
    mod.hook<openrac::rac1::Ammo_ChooseDrop>([&mod](auto original, std::uint32_t moby, std::uint32_t out_item) {
        const int count = original(moby, out_item);
        if (!native_giant_active(mod)) gcmod::crates::choose_drop(mod, moby, out_item, count);   // the game's own Giant Clank sections keep the game's drops
        return count;
    });

    // The ticker sentence of the mod's vendor rows (shop.cpp, findings 129).
    mod.hook<openrac::rac1::msg_string>([&mod](auto original, std::int32_t id) { return original(gcmod::ticker_before(mod, id)); });

    // The in-play Quick Select keeps to what the player put on it (quick_select.cpp).
    mod.hook<openrac::rac1::Hud_QuickSelect_Update>([&mod](auto original, std::uint32_t selector) {
        gcmod::quick_select_update(mod, selector);
        original(selector);
    });
    mod.hook<openrac::rac1::Hud_QuickSelect_Draw>([&mod](auto original, std::uint32_t panel) {
        gcmod::quick_select_draw(mod);
        return original(panel);
    });

    // The slot file follows the game's own save (findings 127): written when the game writes its save, read back when it restores one, emptied at a new game.
    mod.hook<openrac::rac1::Save_Prepare>([&mod](auto original, std::int32_t a, std::int32_t b) {
        const auto held = gcmod::card_scrub(mod);
        original(a, b);
        gcmod::card_unscrub(mod, held);
        gcmod::state_commit(mod);
    });
    mod.hook<openrac::rac1::Save_RequestAutosave>([&mod](auto original, std::int32_t a, std::int32_t b) {
        const auto held = gcmod::card_scrub(mod);
        const std::int32_t r = original(a, b);
        gcmod::card_unscrub(mod, held);
        gcmod::state_commit(mod);
        return r;
    });
    mod.hook<openrac::rac1::Save_Restore>([&mod](auto original, std::uint32_t slot) {
        original(slot);
        gcmod::state_load(mod);
    });
    mod.hook<openrac::rac1::Save_NewGame>([&mod](auto original) {
        original();
        gcmod::state_reset(mod);
    });
    mod.hook<openrac::rac1::Save_NewGamePlus>([&mod](auto original, std::int32_t mode) {
        original(mode);
        gcmod::state_reset(mod);
    });

    mod.on_frame([&mod] {
        static int dev_frame = 0;
        gcmod::circle_fx_dev_check(mod, dev_frame + 1);
            gcmod::parity_tick(mod, ++dev_frame);
        if (const char* ds = gcmod::dev_env("GC_DEV_SAVE")) { static int n = 0; if (++n == std::atoi(ds)) { mod.memory().write<std::uint8_t>(gcmod::D.owned + gcmod::kItemGiantClank, 1); gcmod::ammo_set(mod, gcmod::kItemGiantClank, 4); const auto h = gcmod::card_scrub(mod); mod.info("scrub: during save owned36=" + std::to_string(mod.memory().read<std::uint8_t>(gcmod::D.owned + gcmod::kItemGiantClank)) + " ammo36=" + std::to_string(gcmod::charges(mod)) + " (held " + std::to_string(h.flag) + "/" + std::to_string(h.charges) + ", layout slot " + std::to_string(h.layout_slot) + ", in card " + std::to_string(mod.memory().read<std::int32_t>(gcmod::D.layout + 12)) + ")"); gcmod::card_unscrub(mod, h); mod.info("scrub: after owned36=" + std::to_string(mod.memory().read<std::uint8_t>(gcmod::D.owned + gcmod::kItemGiantClank)) + " ammo36=" + std::to_string(gcmod::charges(mod))); gcmod::state_commit(mod); } }   // test harness: a save event at frame N
        const auto play = mod.play_status();
        const bool field_play = play.phase == OPENRAC_PLAY_PLAYING;
        const bool menu_open = play.phase == OPENRAC_PLAY_MENU;
        if (!field_play && !menu_open)
            gcmod::hud_icons_suspend(mod, "outside gameplay and menus");
        if (play.phase == OPENRAC_PLAY_LOADING) {
            // Flight and level loading use the old level's address space for
            // different data. Do not run normal world callbacks in that window.
            gcmod::In = {};
            mod.hud_text_set({});
            hide_for_loading(mod);
            return;
        }
        const auto& api = mod.api();
        if (api.size >= offsetof(openrac_api, camera_visibility_bypass) + sizeof(api.camera_visibility_bypass) &&
            api.camera_visibility_bypass) {
            const auto mem = mod.memory();
            const float x = mem.read<float>(kHeroBase + 0x80);
            const float y = mem.read<float>(kHeroBase + 0x84);
            const float z = mem.read<float>(kHeroBase + 0x88);
            // The high follow camera can see the lower canyon from the arrival plateau.
            const bool abyss_view = g.giant && !g_ss.active && !g_dying && play.level == 1 &&
                play.phase == OPENRAC_PLAY_PLAYING && x >= 140.0f && x <= 175.0f &&
                y >= 136.0f && y <= 150.0f && z >= 55.0f;
            api.camera_visibility_bypass(mod.handle(), abyss_view);
        }
        gcmod::probe_native::frame(mod);   // LANDPROBE (findings/77): no-op unless GC_PROBE_LAND
        disarm_for_native_giant(mod);
        if (field_play && play.loads == body.loads) {
            if (g.giant && !g_dying && !g_ss.active && gcmod::W.owned)
                gcmod::crates::walk_break(mod, 3.75f, 9.0f);
            if (!native_giant_active(mod)) gcmod::crates::frame(mod);
        }
        // LAGFIX begin (research/findings/52): the tick probe (GC_DEBUG_TICKGAP); a no-op unless the knob is set
        gcmod::lag::frame_begin(mod);
        gcmod::lag::FrameScope lag_own;
        // LAGFIX end
        // TRITRACE begin
        if (!gcmod::dev_env("GC_DEBUG_REF") && gcmod::dev_env("GC_DEBUG_TRITRACE")) { ++g_tt_mod; ref::tritrace_frame(mod, g_tt_mod); }   // (the mod's own run: the same reads of the game)
        if (!gcmod::dev_env("GC_DEBUG_REF") && gcmod::dev_env("GC_DEBUG_MOBYDUMP")) { static int md_mod = 0; ref::mobydump_frame(mod, ++md_mod); }   // MOBYDUMP (findings/97)
        // TRITRACE end
        if (nscene::tick(mod)) return;   // developers (GC_DEBUG_NATIVESCENE): the game's own scene owns the tick
        {
            static int alive = 0;   // developers: become Giant Clank by themselves 200 ticks after the level has a hero
            if (gcmod::dev_env("GC_DEBUG_AUTO") && mod.memory().read<float>(kHeroBase + 0x88) != 0.0f && ++alive == std::max(200, std::atoi(gcmod::dev_env("GC_DEBUG_AUTO"))) && !g.giant) { if (!start_transform(mod, true)) { g.giant = true; reset_giant_action(mod); } }
        }
        if (gcmod::dev_env("GC_DEBUG_CAMCMP") && g.giant && g_cam_set_valid) {   // developers: the camera the game reports against the one the mod set
            static int ct = 0;
            openrac_camera cv{};
            cv.size = sizeof cv;
            if (++ct % 10 == 0 && mod.api().camera_view(&cv) == OPENRAC_HOOK_OK) {
                char b[300];
                std::snprintf(b, sizeof b, "camcmp set eye %.2f %.2f %.2f fwd %.3f %.3f %.3f | view eye %.2f %.2f %.2f fwd %.3f %.3f %.3f", g_cam_set.eye[0], g_cam_set.eye[1], g_cam_set.eye[2], g_cam_set.forward[0], g_cam_set.forward[1], g_cam_set.forward[2], cv.eye[0], cv.eye[1], cv.eye[2], cv.forward[0], cv.forward[1], cv.forward[2]);
                mod.info(b);
            }
        }
        if (gcmod::dev_env("GC_DEBUG_VIEW")) {   // developers: the view context's tangents (the field of view)
            static int vt = 0;
            if (++vt % 300 == 0) { const auto m = mod.memory(); char b[200]; std::snprintf(b, sizeof b, "view +0xB0 %.4f +0xB4 %.4f +0xAC %.4f +0xB8 %.4f", m.read<float>(gcmod::D.view_context[std::max(0, std::min(18, mod.play_status().level))] + 0xB0), m.read<float>(gcmod::D.view_context[std::max(0, std::min(18, mod.play_status().level))] + 0xB4), 0.0f, 0.0f); mod.info(b); }
        }
        if (gcmod::dev_env("GC_DEBUG_JUMP")) {   // developers: the hero's height every 4 ticks
            static int jt = 0;
            if (++jt % 4 == 0 && g.giant) { char b[100]; std::snprintf(b, sizeof b, "jump t=%d z %.2f", jt, mod.memory().read<float>(kHeroBase + 0x88)); mod.info(b); }
        }
        if (const char* cs = gcmod::dev_env("GC_DEBUG_CAMSET")) {   // developers: the native run's own view ("ref camset:" in its log), replayed relative to the hero
            float v[12] = {};
            std::sscanf(cs, "%f,%f,%f,%f,%f,%f,%f,%f,%f,%f,%f,%f", v, v + 1, v + 2, v + 3, v + 4, v + 5, v + 6, v + 7, v + 8, v + 9, v + 10, v + 11);
            const auto mem = mod.memory();
            openrac_camera nc{};
            nc.size = sizeof nc;
            for (int i = 0; i < 3; ++i) { nc.eye[i] = mem.read<float>(kHeroBase + 0x80 + 4 * i) + v[i]; nc.forward[i] = v[3 + i]; nc.left[i] = v[6 + i]; nc.up[i] = v[9 + i]; }
            mod.api().camera_set(mod.handle(), &nc);
        } else
        if (const char* mode = gcmod::dev_env("GC_DEBUG_CAMFIX")) {   // developers: a fixed camera so native and emulated Giant Clank can be compared pixel by pixel
            const auto mem = mod.memory();
            const float hx = mem.read<float>(kHeroBase + 0x80), hy = mem.read<float>(kHeroBase + 0x84), hz = mem.read<float>(kHeroBase + 0x88), yaw0 = mem.read<float>(kHeroBase + 0x98);
            static int cf = 0;
            if (++cf % 100 == 0) { char b[160]; std::snprintf(b, sizeof b, "camfix t=%d hero %.3f %.3f %.3f yaw %.4f giant %d", cf, hx, hy, hz, yaw0, g.giant ? 1 : 0); mod.info(b); }
            const float c = std::cos(yaw0), s = std::sin(yaw0);
            float dist = 11.0f, up = 8.6f, aimz = 8.3f;   // "face": close to his face; "body": all of him
            if (std::string(mode) == "body") { dist = 22.0f; up = 9.0f; aimz = 5.0f; }
            if (std::string(mode) == "back") { dist = -18.0f; up = 12.0f; aimz = 6.0f; }   // behind him, as the game's own camera looks at his back (Ratchet's seat)
            openrac_camera nc{};
            nc.size = sizeof nc;
            nc.eye[0] = hx + c * dist; nc.eye[1] = hy + s * dist; nc.eye[2] = hz + up;
            float f[3] = {hx - nc.eye[0], hy - nc.eye[1], hz + aimz - nc.eye[2]};
            const float fl = std::sqrt(f[0] * f[0] + f[1] * f[1] + f[2] * f[2]);
            for (float& x : f) x /= fl;
            float l[3] = {-f[1], f[0], 0.0f};
            const float ll = std::sqrt(l[0] * l[0] + l[1] * l[1]);
            l[0] /= ll; l[1] /= ll;
            const float u[3] = {f[1] * l[2] - f[2] * l[1], f[2] * l[0] - f[0] * l[2], f[0] * l[1] - f[1] * l[0]};
            std::memcpy(nc.forward, f, sizeof f); std::memcpy(nc.left, l, sizeof l); std::memcpy(nc.up, u, sizeof u);
            mod.api().camera_set(mod.handle(), &nc);
        }
        {   // The time limit (setting giant_seconds): counted while he is on and the game plays; at the end he turns back the way the combo turns him back
            static bool was_giant = false;
            if (g.giant && !was_giant) g.giant_ticks = 0;
            was_giant = g.giant;
            if (g.giant && !g_ss.active && !g_dying && g.giant_limit_ticks > 0 && mod.play_status().phase == OPENRAC_PLAY_PLAYING) {
                ++g.giant_ticks;
                // The last 5 seconds tick as the game's timed pad does (doors_and_bridges.c:139-142): a tick every min(45, 5 + remaining/40) ticks, so it speeds up
                static int tick_cd = 0;
                const int remaining = g.giant_limit_ticks - g.giant_ticks;
                if (remaining > 0 && remaining <= static_cast<int>(5.0f * g.ticks_per_second)) {
                    if (--tick_cd <= 0) { if (gcmod::sounds_pad_tick() >= 0) gcmod::sounds_play(mod, gcmod::sounds_pad_tick()); tick_cd = std::min(45, 5 + remaining / 40); }
                } else tick_cd = 0;
                const bool falling = mod.memory().read<std::uint8_t>(kHeroBase + 0x20B1) != 0 || mod.memory().read<std::int32_t>(kHeroBase + 0x22A8) <= 0;   // as the manual hold: not while he falls or dies
                if (g.giant_ticks >= g.giant_limit_ticks && g.hold_ticks == 0 && !falling) {
                    if (gcmod::sounds_pad_expiry() >= 0) gcmod::sounds_play(mod, gcmod::sounds_pad_expiry());
                    g.hold_ticks = g.hold_ticks_needed; g.combo_latched = false; mod.info("giant time limit: turning back after " + std::to_string(g.giant_ticks) + " ticks (limit " + std::to_string(g.giant_limit_ticks) + ")");
                }
            }
        }
        std::vector<openrac_hud_text> lines;
        if (g.hold_ticks > 0 && !g.combo_latched) {
            if (g.hold_ticks >= g.hold_ticks_needed && !g.giant && !gcmod::W.owned && !gcmod::dev_env("GC_OWNED")) {
                g.combo_latched = true;
                g.hold_ticks = 0;
                say("Buy Giant Clank at a vendor");
            } else if (g.hold_ticks >= g.hold_ticks_needed && !g.giant && !g.infinite_ammo && gcmod::charges(mod) <= 0) {
                g.combo_latched = true;
                g.hold_ticks = 0;
                say("No Giant Clank charge: buy one at a vendor");
            } else if (g.hold_ticks >= g.hold_ticks_needed && !g.giant && [&] { openrac_pose p{}; p.size = sizeof p; return mod.hero_pose(p) && giant_squeezed(mod, p.position); }()) {
                g.combo_latched = true;
                g.hold_ticks = 0;
                say("Not enough room for Giant Clank");
            } else if (g.hold_ticks >= g.hold_ticks_needed) {
                const bool to_giant = !g.giant;
                if (to_giant) gcmod::spend_charge(mod);   // the change into Giant Clank costs a charge (the way back is free)
                if (start_transform(mod, !g.giant)) { g.combo_latched = true; g.hold_ticks = 0; } else {
                g.giant = !g.giant;
                g_squeeze = 0;
                reset_giant_action(mod);
                g.combo_latched = true;
                g.hold_ticks = 0;
                if (g.giant) { g_gc_hp = kGiantHp; g_dying = false; g_death_fired = false; mod.memory().write<std::int32_t>(kHeroBase + 0x1630, 200); }   // vehicle_hp, as enter_hero_vehicle_mode sets it
                else mod.memory().write<std::uint8_t>(kHeroBase + 0x20A4, 0);
                mod.info(g.giant ? "transform: Giant Clank on" : "transform: Giant Clank off");
                }
            } else {
                openrac_hud_text line{};
                const float left = static_cast<float>(g.hold_ticks_needed - g.hold_ticks) / g.ticks_per_second;
                std::snprintf(line.text, sizeof line.text, "%s %.1f", g.giant ? "Back to Clank" : "Giant Clank", left);
                if (!g.giant && !g.infinite_ammo) { char c[24]; std::snprintf(c, sizeof c, " (%d charge%s)", gcmod::charges(mod), gcmod::charges(mod) == 1 ? "" : "s"); std::strncat(line.text, c, sizeof line.text - std::strlen(line.text) - 1); }
                line.x = 0.5f;
                line.y = 0.25f;
                line.scale = 1.0f;
                line.rgba[0] = line.rgba[1] = line.rgba[2] = line.rgba[3] = 255;
                lines.push_back(line);
            }
        }
        if (g_msg_ticks > 0) {
            --g_msg_ticks;
            openrac_hud_text t{};
            std::snprintf(t.text, sizeof t.text, "%s", g_msg);
            t.x = 0.5f; t.y = 0.25f; t.scale = 1.0f; t.rgba[0] = t.rgba[1] = t.rgba[2] = 128; t.rgba[3] = 255; t.flags = OPENRAC_HUD_SHADOW;
            lines.push_back(t);
        }
        // NATIVE89 (findings/89, developers): GC_REF_TICK=1 logs the hero's jump and attack state each tick, on the main path (nothing else changes)
        static int n89 = 0;
        ++n89;
        const auto mem = mod.memory();
        if (gcmod::dev_env("GC_REF_TICK")) {
            const std::int32_t st = mem.read<std::int32_t>(ref::kHero + 0x2084);
            const std::uint32_t mb = mem.read<std::uint32_t>(ref::kHero + 0x2080);
            char b4[700];
            std::snprintf(b4, sizeof b4, "reftick t=%d state=0x%x seq=%d frame=%d anim_frame=%.4f anim_changing=%d anim_flags=%d anim_speed=%.3f state_timer=%d air=%d past_apex=%d rail=%d rec=%d z=%.4f vz=%.5f gz=%.4f unk430=%.3f jh=%.3f jg=%.7f fg=%.7f tk=%d px=%.4f py=%.4f gs=%.5f ts=%.5f vx=%.5f vy=%.5f yaw=%.5f",
                          n89, static_cast<unsigned>(st), mb ? mem.read<std::uint8_t>(mb + 0x53) : -1, mb ? mem.read<std::uint8_t>(mb + 0x51) : -1,
                          mem.read<float>(ref::kHero + 0xAA8), mem.read<std::int32_t>(ref::kHero + 0xA9C), mem.read<std::int32_t>(ref::kHero + 0xA98), mem.read<float>(ref::kHero + 0xA90),
                          mem.read<std::int32_t>(ref::kHero + 0x198), mem.read<std::int32_t>(ref::kHero + 0x30E), mem.read<std::int16_t>(ref::kHero + 0x41E),
                          mem.read<std::int32_t>(ref::kHero + 0x418), mem.read<std::int32_t>(ref::kHero + 0xA60),
                          mem.read<float>(ref::kHero + 0x88), mem.read<float>(ref::kHero + 0xE8), mem.read<float>(ref::kHero + 0x2A8), mem.read<float>(ref::kHero + 0x430),
                          mem.read<float>(ref::kHero + 0x488), mem.read<float>(ref::kHero + 0x4A0), mem.read<float>(ref::kHero + 0x3F8), mem.read<std::int32_t>(ref::kHero + 0x420),
                          mem.read<float>(ref::kHero + 0x80), mem.read<float>(ref::kHero + 0x84), mem.read<float>(ref::kHero + 0x194), mem.read<float>(ref::kHero + 0x190),
                          mem.read<float>(ref::kHero + 0xE0), mem.read<float>(ref::kHero + 0xE4), mem.read<float>(ref::kHero + 0x98));
            mod.info(b4);
        }
        if (gcmod::dev_env("GC_DEBUG_REF")) { mod.hud_text_set(lines); ref::tick_once(mod); return; }
        static int first = 1;
        if (first) { first = 0; gcmod::state_load(mod); }
        if (gcmod::W.owned &&
            mod.play_status().phase == OPENRAC_PLAY_PLAYING &&
            !mod.memory().read<std::uint8_t>(gcmod::D.owned + gcmod::kItemGiantClank)) {
            const int held_charges = gcmod::charges(mod);
            gcmod::parity_note("rac1_weapon_grant", true);
            if (mod.rac1_weapon_grant(gcmod::kItemGiantClank) == OPENRAC_HOOK_OK)
                gcmod::ammo_set(mod, gcmod::kItemGiantClank, held_charges);
        }
        if (gcmod::dev_env("GC_DEBUG_HURT")) { static int ht = 0; ++ht; if (ht == 1400 || ht == 1480 || ht == 1560) mod.api().hero_hurt(mod.handle(), 4); }
        if (const char* kg = gcmod::dev_env("GC_DEBUG_KILLGC")) {   // developers (findings/110): Giant Clank's pool runs out at the Nth tick he is on (the enemies' hit, 9999)
            static int kt = 0;
            if (g.giant && ++kt == std::max(1, std::atoi(kg))) { mod.info("GC_DEBUG_KILLGC: the hit"); mod.api().hero_hurt(mod.handle(), 9999); }
        }
        if (gcmod::dev_env("GC_DEBUG_FX") && g_cam_set_valid) {   // developers: every effect sprite kind in a row in front of the camera
            static int ft = 0;
            if (++ft == 60) { mod.info("debug: effect sprites spawned");
                for (int k = 0; k < static_cast<int>(gcmod::FxKind::Count); ++k) {
                    gcmod::FxSpawn s;
                    s.kind = static_cast<gcmod::FxKind>(k);
                    for (int a = 0; a < 3; ++a) s.p[a] = g_cam_set.eye[a] + g_cam_set.forward[a] * 22.0f - g_cam_set.left[a] * (k - 3) * 4.0f;
                    s.size0 = s.size1 = 3.5f; s.a0 = s.a1 = 1.0f; s.life = 400;
                    gcmod::fx_spawn(s);
                }
            }
        }
        if (gcmod::dev_env("GC_DEBUG_BOLTS")) { static int bt = 0; if (++bt == 1000) mod.bolts(2000000); }
        if (gcmod::dev_env("GC_DEBUG_PERSUADER")) mod.memory().write<std::uint8_t>(gcmod::D.owned + 0x23, 1);   // developers: own the Persuader (the game's gHavePersuader is item 0x23)
        if (gcmod::dev_env("GC_DEBUG_DUMP")) {   // developers: where do the vendor's item names live? find the text "Pyrocitor" everywhere and what points at it
            static int dt = 0;
            if (++dt == 1300) {
                const auto mem = mod.memory();
                const char key[] = "Pyrocitor";
                std::vector<std::uint32_t> hits;
                for (std::uint32_t a2 = 0x100000; a2 < 0x1F00000; ++a2) {
                    if (std::memcmp(&mem.ref<char>(a2), key, sizeof key) == 0) hits.push_back(a2);   // with its terminating NUL
                }
                mod.info("dump: 'Pyrocitor' found " + std::to_string(hits.size()) + " times");
                for (std::uint32_t h : hits) {
                    char b4[160];
                    std::snprintf(b4, sizeof b4, "dump: text at 0x%X (before: %02X %02X %02X %02X)", h, mem.read<std::uint8_t>(h - 4), mem.read<std::uint8_t>(h - 3), mem.read<std::uint8_t>(h - 2), mem.read<std::uint8_t>(h - 1));
                    mod.info(b4);
                    int shown = 0;
                    for (std::uint32_t a2 = 0x100000; a2 < 0x1F00000 && shown < 6; a2 += 4) {
                        const std::uint32_t v = mem.read<std::uint32_t>(a2);
                        if (v >= h - 8 && v <= h) {
                            std::snprintf(b4, sizeof b4, "dump:   pointer 0x%X at 0x%X, next words %X %X %X", v, a2, mem.read<std::uint32_t>(a2 + 4), mem.read<std::uint32_t>(a2 + 8), mem.read<std::uint32_t>(a2 + 12));
                            mod.info(b4);
                            ++shown;
                        }
                    }
                }
                {   // who holds the id 0x4E49 (Pyrocitor's name)? and the help entries around the one that points at the name
                    int shown = 0;
                    for (std::uint32_t a2 = 0x100000; a2 < 0x1F00000 && shown < 10; a2 += 4)
                        if (mem.read<std::uint32_t>(a2) == 0x4E49 && !(a2 >= 0x1D99700 && a2 < 0x1D99800)) { char b6[100]; std::snprintf(b6, sizeof b6, "dump: id 0x4E49 at 0x%X", a2); mod.info(b6); ++shown; }
                    for (std::uint32_t id : {0x4E4Du, 0x4E4Eu, 0x4E48u, 0x4E4Au}) {   // Devastator, R.Y.N.O., Bomb Glove, Suck Cannon
                        for (std::uint32_t a2 = 0x170000; a2 < 0x180000; a2 += 4)
                            if (mem.read<std::uint32_t>(a2) == id) { char b6[100]; std::snprintf(b6, sizeof b6, "dump: id 0x%X at 0x%X", id, a2); mod.info(b6); }
                    }
                    for (std::uint32_t e = 0x1D99700; e < 0x1D99800; e += 16) {
                        const std::uint32_t tp = mem.read<std::uint32_t>(e);
                        std::string s;
                        if (tp > 0x100000 && tp < 0x1F00000) for (int k = 0; k < 26; ++k) { const char ch = mem.read<char>(tp + k); if (!ch) break; s += (ch >= 32 && ch < 127) ? ch : '.'; }
                        char b7[160]; std::snprintf(b7, sizeof b7, "dump: help@0x%X ptr %X id %X '%s'", e, tp, mem.read<std::uint32_t>(e + 4), s.c_str());
                        mod.info(b7);
                    }
                }
                // the pointer that would hold the active help table, and the game's help state
                char b5[200];
                std::snprintf(b5, sizeof b5, "dump: words at 0x15F780 %X %X, at 0x1997FC %X", mem.read<std::uint32_t>(0x15F780), mem.read<std::uint32_t>(0x15F784), mem.read<std::uint32_t>(0x1997FC));
                mod.info(b5);
            }
        }
        if (gcmod::dev_env("GC_DEBUG_DUMP")) {
            static int dt = 0;
            if (++dt == 1200) {
                const auto mem = mod.memory();
                const openrac::gaddr r = mod.api().relocate_level_data(0, gcmod::D.defs_l0);
                char b8[200];
                std::snprintf(b8, sizeof b8, "dump: relocate_level_data(0, 0x%X) = 0x%X; text ids by item at relocated: %X %X %X ; at 0x179FC0: %X %X %X (items 0x0A 0x0B 0x15)", gcmod::D.defs_l0, r,
                              mem.read<std::uint32_t>(r + 0x0A * 0x4C), mem.read<std::uint32_t>(r + 0x0B * 0x4C), mem.read<std::uint32_t>(r + 0x15 * 0x4C),
                              mem.read<std::uint32_t>(0x179FC0 + 0x0A * 0x4C), mem.read<std::uint32_t>(0x179FC0 + 0x0B * 0x4C), mem.read<std::uint32_t>(0x179FC0 + 0x15 * 0x4C));
                mod.info(b8);
                const openrac::gaddr r2 = mod.api().relocate_level_data(0, gcmod::D.price_l0);
                std::snprintf(b8, sizeof b8, "dump: relocate_level_data(0, 0x%X) = 0x%X", gcmod::D.price_l0, r2);
                mod.info(b8);
            }
        }
        if (gcmod::dev_env("GC_DEBUG_GADGETRON")) {   // developers: open the real Gadgetron vendor (class 11) as the game does when Ratchet talks to it
            static int gt = 0;
            ++gt;
            if (gt == 1000) mod.bolts(2000000);
            if (gt == 1050 && gcmod::dev_env("GC_DEBUG_GIVE")) for (int id : {10, 11, 13, 15, 16, 17, 19, 20, 23, 24, 25}) { mod.memory().write<std::uint8_t>(gcmod::D.owned + id, 1); mod.memory().write<std::int32_t>(gcmod::D.ammo + id * 4, 20); }   // developers: own those weapons with ammunition, so the vendor lists ammunition rows
            if (gt == 1100) {
                const std::uint32_t base = mod.memory().read<std::uint32_t>(kHeroBase + 0x2080);
                for (const openrac_moby& m : mod.moby_list()) if (m.oclass == 11) {
                    const std::uint32_t addr = base + static_cast<std::uint32_t>(m.slot) * 0x100u;
                    mod.info("debug: Gadgetron vendor moby slot " + std::to_string(m.slot) + " at " + std::to_string(m.position[0]) + "," + std::to_string(m.position[1]));
                    auto open = mod.function<void (*)(std::uint32_t)>(gcmod::fname("func_L00_0029BA20"));
                    if (open) open(addr);
                    break;
                }
            }
        }
        if (gcmod::dev_env("GC_DEBUG_PDA")) {   // developers: open the PDA vendor (the remote vendor, as the game's own PDA item does)
            static int dbg_tick = 0;
            if (++dbg_tick == 1000) { mod.bolts(2000000); }
            if (dbg_tick == 1100) { auto open = mod.function<void (*)(std::uint32_t)>(gcmod::fname("func_L00_0029BA20")); if (open) open(0); mod.info("debug: PDA vendor opened"); }
        }
        // VENDORSHOT begin (research 41-vendor-headless; developers: GC_DEBUG_VENDORSHOT=1). Every 30 ticks: the vendor menu's own words (state +0x0,
        // f4 +0x4, draw state f8 +0x8, fC +0xC, f40 +0x40, selected row +0x58, f5C +0x5C, count +0x210) and the rows (item, selected, state, sound).
        if (gcmod::dev_env("GC_DEBUG_VENDORSHOT")) {
            static int vs_tick = 0;
            ++vs_tick;
            static const int kGiveOrder[] = {10, 11, 23, 13, 15, 17, 19, 20, 24, 25};   // GC_DEBUG_GIVE=N gives the first N of these (N = 1 or above 10: all eleven)
            if (vs_tick == 1050 && gcmod::dev_env("GC_DEBUG_GIVE")) for (int id : {10, 11, 13, 15, 16, 17, 19, 20, 23, 24, 25}) {
                if (const int only = std::atoi(gcmod::dev_env("GC_DEBUG_GIVE")); only > 1 && only < 11 && std::find(std::begin(kGiveOrder), std::begin(kGiveOrder) + only, id) == std::begin(kGiveOrder) + only) continue;
                /* GC_DEBUG_GIVE=3 gives three weapons only (a short, unscrolled strip: research 62) */ mod.memory().write<std::uint8_t>(gcmod::D.owned + id, 1); mod.memory().write<std::int32_t>(gcmod::D.ammo + id * 4, 20); }   // developers: the weapons of GC_DEBUG_GIVE (the knob's own), so the natural route lists ammunition rows too
            if (vs_tick == 1050 && gcmod::dev_env("GC_DEBUG_OWN")) gcmod::giant_clank_bought(mod);   // developers: own Giant Clank at the give tick, so the vendor lists the ammunition rows (without GC_OWNED's registration)
            if (vs_tick == 2250 && gcmod::dev_env("GC_DEBUG_FLAGS")) { mod.memory().write<std::uint8_t>(gcmod::D.owned + 0, 1); mod.memory().write<std::uint8_t>(gcmod::D.owned + 1, 1); }   // developers: the ammunition flags on while the menu is closed (the pause ring and quick-select read them), at tick 2250
            if (vs_tick == 1100 && gcmod::dev_env("GC_DEBUG_HUDTAB")) {   // developers: the HUD icon tables (research 90 section 13): the arena is relocated for the code now loaded
                const auto mem = mod.memory();
                const auto hex = [](std::uint32_t v) { char b[16]; std::snprintf(b, sizeof b, "%08X", v); return std::string(b); };
                const std::uint32_t arena = mod.relocate(0x19A4E8);
                mod.info("HUDTAB arena relocated " + hex(arena) + " words:" + " +18=" + hex(mem.read<std::uint32_t>(arena + 0x18)) + " +1C=" + hex(mem.read<std::uint32_t>(arena + 0x1C)) + " +20=" + hex(mem.read<std::uint32_t>(arena + 0x20)) + " +24=" + hex(mem.read<std::uint32_t>(arena + 0x24)) + " +28=" + hex(mem.read<std::uint32_t>(arena + 0x28)));
                const std::uint32_t icon = mem.read<std::uint32_t>(arena + 0x1C);
                const std::uint32_t frame = mem.read<std::uint32_t>(arena + 0x20);
                const std::uint32_t tex = mem.read<std::uint32_t>(arena + 0x24);
                const std::uint32_t pal = mem.read<std::uint32_t>(arena + 0x28);
                std::string rows;
                int nrows = 0, max_frame = 0;
                for (; nrows < 160; ++nrows) {
                    const std::uint32_t row = icon + nrows * 8u;
                    const std::uint16_t id = mem.read<std::uint16_t>(row);
                    if (id == 0xFFFF) break;
                    const int count = mem.read<std::uint16_t>(row + 2), start = mem.read<std::uint16_t>(row + 4);
                    max_frame = std::max(max_frame, start + count);
                    rows += " " + std::to_string(id) + ":" + std::to_string(count) + "@" + std::to_string(start) + "/" + std::to_string(mem.read<std::uint8_t>(row + 6));
                }
                mod.info("HUDTAB icon rows " + std::to_string(nrows) + " (id:count@start/flags):" + rows + " | frames referenced < " + std::to_string(max_frame));
                std::string fr;
                for (int i = 0; i < max_frame && i < 160; ++i) fr += " " + std::to_string(i) + "=" + std::to_string(mem.read<std::int16_t>(frame + i * 4u)) + "," + std::to_string(mem.read<std::int16_t>(frame + i * 4u + 2));
                mod.info("HUDTAB frame refs (palette,image):" + fr);
                // HudTexPage {u32 source (bit 31 = not linked), u16 gs_block (TBP or CBP), u8 w_log2, u8 h_log2}, 8 bytes each.
                const std::uint32_t counts = mem.read<std::uint32_t>(arena + 0x18);
                int image_count = 0, palette_count = 0;
                for (int b = 0; b < 16; ++b) image_count = std::max(image_count, mem.read<std::int32_t>(counts + 0x34 + b * 4));
                mod.info("HUDTAB counts ends max (image pages) " + std::to_string(image_count));
                std::string im;
                std::uint32_t image_end = 0;
                for (int i = 0; i < image_count && i < 400; ++i) {
                    const std::uint32_t e = tex + i * 8u;
                    const std::uint32_t src = mem.read<std::uint32_t>(e), gs = mem.read<std::uint16_t>(e + 4);
                    const std::uint32_t w = mem.read<std::uint8_t>(e + 6), h = mem.read<std::uint8_t>(e + 7);
                    const std::uint32_t blocks = std::max<std::uint32_t>(1, ((1u << (w + h)) * 4) >> 8);
                    if (w + h < 30) image_end = std::max(image_end, gs + blocks);
                    if (i < 4 || i + 2 >= image_count) im += " " + std::to_string(i) + ":" + hex(src) + "/" + std::to_string(gs) + "/" + std::to_string(w) + "x" + std::to_string(h);
                }
                mod.info("HUDTAB image pages " + std::to_string(image_count) + " (first 4 and last 2; src/tbp/w_log2 x h_log2):" + im + " | image end block " + std::to_string(image_end));
                std::string pl;
                std::uint32_t pal_end = 0;
                for (int i = 0; i < 64; ++i) {
                    const std::uint32_t e = pal + i * 8u;
                    const std::uint32_t src = mem.read<std::uint32_t>(e), cbp = mem.read<std::uint16_t>(e + 4);
                    pl += " " + std::to_string(i) + ":" + hex(src) + "/" + std::to_string(cbp) + "/" + std::to_string(mem.read<std::uint8_t>(e + 6)) + "x" + std::to_string(mem.read<std::uint8_t>(e + 7));
                    pal_end = std::max(pal_end, cbp + 1u);
                }
                mod.info("HUDTAB palette pages (first 64; src/cbp/w x h):" + pl + " | cbp max+1 " + std::to_string(pal_end));
            }
            if (vs_tick % 30 == 0 && gcmod::dev_env("GC_DEBUG_SLOT0")) {   // developers (PAL only): the vendor's HUD record 0, the one the top-left ammunition box lives in
                const auto mem = mod.memory();
                const openrac::gaddr s0 = mod.relocate(0x199C60);
                std::string w;
                for (int off = 0; off < 0x90; off += 4) {
                    char b[32]; std::snprintf(b, sizeof b, " +%02X=%X", off, mem.read<std::uint32_t>(s0 + off)); w += b;
                }
                const std::uint32_t ptr = mem.read<std::uint32_t>(s0 + 0x0C);
                mod.info("SLOT0 t=" + std::to_string(vs_tick) + w + " *ptr=" + std::to_string(ptr ? mem.read<std::int32_t>(ptr) : -9));
            }
            if (vs_tick % 30 == 0) {
                const auto mem = mod.memory();
                const openrac::gaddr vd = mod.api().relocate_level_data(0, gcmod::D.dialog_l0);
                const std::int32_t count = mem.read<std::int32_t>(vd + 0x210);
                std::string rows;
                for (int i = 0; i < count && i < 16; ++i)
                    rows += " [" + std::to_string(mem.read<std::int32_t>(vd + 0xD0 + i * 0x14)) + "/" + std::to_string(mem.read<std::int32_t>(vd + 0xD0 + i * 0x14 + 4)) + "/" + std::to_string(mem.read<std::int32_t>(vd + 0xD0 + i * 0x14 + 8)) + "/" + std::to_string(mem.read<std::int32_t>(vd + 0xD0 + i * 0x14 + 16)) + "]";
                mod.info("VENDORSHOT t=" + std::to_string(vs_tick) + " dlg=0x" + std::to_string(vd) + " state=" + std::to_string(mem.read<std::int32_t>(vd)) + " f4=" + std::to_string(mem.read<std::int32_t>(vd + 4)) + " f8=" + std::to_string(mem.read<std::int32_t>(vd + 8)) + " fC=" + std::to_string(mem.read<std::int32_t>(vd + 0xC)) + " f40=" + std::to_string(mem.read<std::int32_t>(vd + 0x40)) + " sel=" + std::to_string(mem.read<std::int32_t>(vd + 0x58)) + " f5C=" + std::to_string(mem.read<std::int32_t>(vd + 0x5C)) + " f50=" + std::to_string(mem.read<std::int32_t>(vd + 0x50)) + " count=" + std::to_string(count) + " owned0_1=" + std::to_string(mem.read<std::uint8_t>(gcmod::D.owned)) + "/" + std::to_string(mem.read<std::uint8_t>(gcmod::D.owned + 1)) + " bolts=" + std::to_string(mem.read<std::int32_t>(gcmod::D.bolts)) + " ammo0_1=" + std::to_string(mem.read<std::int32_t>(gcmod::D.ammo)) + "/" + std::to_string(mem.read<std::int32_t>(gcmod::D.ammo + 4)) + " rows:" + rows);
            }
        }
        // VENDORSHOT end
        // CAROUSEL begin (research 47; developers: GC_DEBUG_CAROUSEL=1). Every 30 ticks from tick 1260: the picture key of the listed items, read from item_defs
        // +0x38 (the field the vendor's carousel draws from, research 47), and GetIconFrame(key, 2) for it (0 = the placeholder picture).
        if (gcmod::dev_env("GC_DEBUG_CAROUSEL")) {
            static int cs_tick = 0;
            if (++cs_tick >= 1260 && cs_tick % 30 == 0) {
                const auto mem = mod.memory();
                const openrac::gaddr defs = mod.api().relocate_level_data(0, gcmod::D.defs_l0);
                auto get_icon_frame = mod.function<std::int32_t (*)(std::int32_t, std::int32_t)>(gcmod::fname("func_00200198"));
                std::string s;
                for (int id : {10, 16, 11, 13, 15, 17, 19, 20, 23, 24, 25, 1, 0}) {
                    const std::int32_t key = mem.read<std::uint16_t>(defs + id * 0x4C + 0x38);
                    s += " " + std::to_string(id) + ":" + std::to_string(key) + "/" + std::to_string(get_icon_frame ? get_icon_frame(key, 2) : -1);
                }
                mod.info("CAROUSEL t=" + std::to_string(cs_tick) + " defs at " + std::to_string(defs) + " icon/frame2:" + s + " | theme keys 0xEA6B/0xEA77 frame2: " +
                         std::to_string(get_icon_frame ? get_icon_frame(0xEA6B, 2) : -1) + "/" + std::to_string(get_icon_frame ? get_icon_frame(0xEA77, 2) : -1));
                if (cs_tick == 1260 || cs_tick == 1500) {   // the level's ammunition keys 0xEA60+id with frame 2
                    std::string kk;
                    for (int id = 0; id < 38 && get_icon_frame; ++id) if (get_icon_frame(0xEA60 + id, 2) != 0) kk += " " + std::to_string(id);
                    mod.info("CAROUSEL keys 0xEA60+id with frame 2:" + kk);
                }
            }
        }
        // CAROUSEL end
        if (field_play || menu_open) gcmod::shop_tick(mod, lines);
        if (g.giant && !g_ss.active) {   // (not while a transformation scene plays) his health (a bar made of text until the game's own gauge can be drawn in every level), and the ammo counters
            if (!gcmod::hud_native_ammo_live()) gcmod::combat_hud(mod, lines, gcmod::hudgfx_icons_ready());   // the ammo counts are the game's own boxes while they are queued
            openrac_hud_text hp{};
            const int pills = static_cast<int>(std::max(0.0f, std::min(1.0f, g_gc_hp / kGiantHp)) * 20.0f + 0.5f);
            (void)pills;
            std::snprintf(hp.text, sizeof hp.text, "Giant Clank  %d", static_cast<int>(std::max(0.0f, g_gc_hp) + 0.5f));
            hp.x = 0.22f; hp.y = 0.07f; hp.scale = 0.9f; hp.rgba[0] = 80; hp.rgba[1] = 140; hp.rgba[2] = 70; hp.rgba[3] = 255; hp.flags = OPENRAC_HUD_SHADOW;
            if (!gcmod::hudgfx_gauge_ready()) lines.push_back(hp);   // the real gauge carries his health when it could be made
        }
        mod.hud_text_set(lines);
        // The original Giant Clank never has to turn back: his own collision (the hero's volume, written at transform) keeps him out of walls. The
        // room check therefore runs only when transforming (refusing in a spot too narrow); a periodic revert turned him back wrongly on curbs and slopes.
        if (false && g.giant && ++g_fit_clock % 3 == 0) {   // (kept for reference: no room for him here? turn back into Ratchet)
            openrac_pose p{};
            p.size = sizeof p;
            if ([&] { if (!mod.hero_pose(p)) return false; for (int i = 0; i < 3; ++i) p.position[i] = mod.memory().read<float>(kHeroBase + 0x80 + 4 * i); return true; }()) g_squeeze = giant_squeezed(mod, p.position) ? g_squeeze + 1 : 0;
            if (g_squeeze >= 15) {
                g.giant = false;
                g_squeeze = 0;
                gcmod::combat_reset(mod);
                mod.memory().write<std::uint8_t>(kHeroBase + 0x20A4, 0);
                say("Giant Clank does not fit here");
                mod.info("no room: back to Ratchet");
            }
        }
        {   // playtest 8: the Gadgetron vendor as Giant Clank. The vendor's own test wants the hero within 4 units (and facing it); his body keeps him farther away.
            // Near one (awake, within his reach) the mod shows the game's own prompt (message 0x53E8) and, on Triangle, calls the game's open_vendor_menu.
            g_vendor_near = 0;
            const auto mem = mod.memory();
            const auto status = mod.play_status();
            if (g_vendor_resume && status.loads != g_vendor_loads) g_vendor_resume = false;
            if (g_vendor_resume && status.phase == OPENRAC_PLAY_PLAYING &&
                !gcmod::vendor_menu_open(mod, nullptr) && mem.read<std::int32_t>(kHeroBase + 0x208C) != 24) {
                g_vendor_resume = false;
                g.giant = true;
                body.grow = 1.0f;
                mod.info("vendor closed: Giant Clank restored");
            }

            const std::uint32_t hb = mem.read<std::uint32_t>(kHeroBase + 0x2080);
            if (g.giant && !g_dying && !g_ss.active && hb && mod.moby_slot_of(hb) == 0 && status.phase == OPENRAC_PLAY_PLAYING) {
                const float hx = mem.read<float>(kHeroBase + 0x80), hy = mem.read<float>(kHeroBase + 0x84), hz = mem.read<float>(kHeroBase + 0x88);
                for (const openrac_moby& m : mod.moby_list()) {
                    if (m.oclass != 0xB || (m.flags & OPENRAC_MOBY_DEAD) || m.state != 2) continue;
                    const float dx = m.position[0] - hx, dy = m.position[1] - hy;
                    if (dx * dx + dy * dy <= 11.0f * 11.0f && std::fabs(m.position[2] - hz) <= 8.0f) { g_vendor_near = hb + static_cast<std::uint32_t>(m.slot) * 0x100u; break; }
                }
            }
            if (g_vendor_near != 0) {
                static const auto help = mod.function<int (*)(int, int)>(gcmod::fname("func_00215F80"));   // try_set_help_message
                if (help) help(1, gcmod::D.msg_vendor);
            }
            g_vendor_open_req = false;
        }
        if (!g.giant) restore_ratchet_capsule(mod);
        if (!g.giant || g_dying) g_ledge_climb = LedgeClimb{};
        body_tick(mod);
        gcmod::In = gcmod::Input{};                             // this tick's presses are used
    });

    {   // the model, from the player's own data
        using gcmod::lag::Clock;   // LAGFIX (research/findings/52): each load step is timed (the mod's load is not a tick)
        auto tl = Clock::now();
        const std::string why = prepare_assets(mod, std::string(mod.version()));
        gcmod::lag::load_step(mod, "prepare_assets (model, parts, rider, transformation scenes)", tl);
        if (!why.empty()) mod.warn(why);
        if (!assets.scene_error.empty()) mod.warn("the transformation scene could not be loaded: " + assets.scene_error);
        tl = Clock::now();
        gcmod::combat_init(mod, assets.plugin_dir.string());
        gcmod::sounds_init(mod, assets.plugin_dir.string(), assets.data.string());
        gcmod::lag::load_step(mod, "sounds_init", tl);
        tl = Clock::now();
        gcmod::fx_init(mod, assets.plugin_dir.string(), assets.data.string());
        gcmod::blast_native_init(mod, assets.data.string());   // the level-15 owner life and texture byte from the disc (blast_native.cpp)
        gcmod::lag::load_step(mod, "fx_init", tl);
        gcmod::circle_fx_init(mod, assets.data.string());
        tl = Clock::now();
        gcmod::hudgfx_init(mod, assets.data.string(), (assets.plugin_dir / "gc" / "hud").string());
        gcmod::lag::load_step(mod, "hudgfx_init", tl);
        int scene_bake = static_cast<int>(mod.setting<std::int64_t>("baked_scenes"));
#ifdef __ANDROID__
        if (scene_bake == 3) scene_bake = 0;
#else
        if (scene_bake == 3) scene_bake = 1;
#endif
        if (assets.ready && !(skinned::giant_on(mod) && (skinned::clank_on(mod) || !assets.scene.clank_ready())))
            baked::start(assets.data / "port" / std::string(mod.version()) / "level_15", scene_bake);
    }
    {   // the weapon is required on both discs: no registration, no mod
        openrac_rac1_weapon weapon{};
        weapon.size = sizeof weapon;
        weapon.item_id = gcmod::kItemGiantClank;
        weapon.presentation = 15;  // stock item records borrowed from the Blaster
        if (const char* pr = gcmod::dev_env("GC_DEBUG_PRESENT")) weapon.presentation = static_cast<std::uint32_t>(std::atoi(pr));
        weapon.icon = 0xEA84;      // menus (Weapons, Quick Select): the symbolic weapon tile the vendor row shows
        weapon.hud_icon = 0xEAB2;  // the in-play ammunition box: the charge's own model (the head render)
        weapon.capacity = gcmod::S.max_charges;
        weapon.ammo_price = gcmod::S.charge_price;
        weapon.cooldown_ticks = 1;
        weapon.flags = OPENRAC_RAC1_WEAPON_EXTERNAL_SHOP | OPENRAC_RAC1_WEAPON_EXTERNAL_AMMO | OPENRAC_RAC1_WEAPON_NO_HELD_MODEL;   // Ratchet holds nothing
        if (gcmod::dev_env("GC_DEBUG_HELDMODEL")) weapon.flags &= ~static_cast<std::uint32_t>(OPENRAC_RAC1_WEAPON_NO_HELD_MODEL);
        weapon.weapon_mesh = kWeaponsPreviewPose;   // the Weapons screen (its own centred copy); the vendor draws kVendorPose
        weapon.weapon_mesh_scale = 0.2f;   // Ratchet holds a visible figure (playtest 12: looked empty-handed at 0.11)
        weapon.weapon_preview_scale = 0.42f;
        weapon.weapon_preview_z = -0.05f;
        if (const char* e = gcmod::dev_env("GC_DEBUG_PVZ")) weapon.weapon_preview_z = static_cast<float>(std::atof(e));   // developers: the preview shift
        // The Weapons screen shows the model on its side without a turn: stand him up (radians about local X, Y, Z).
        // The model is z-up and the Weapons preview frame is x-up: Ry(+90) * Rz(-90 about the model's own vertical) stands him up seen from the front.
        weapon.weapon_preview_rotation[0] = -1.5707964f;
        weapon.weapon_preview_rotation[2] = -1.5707964f;
        if (const char* e = gcmod::dev_env("GC_DEBUG_PVROT")) {   // developers: "x,y,z" in radians, to find the pose
            float v[3] = {weapon.weapon_preview_rotation[0], weapon.weapon_preview_rotation[1], weapon.weapon_preview_rotation[2]};
            std::sscanf(e, "%f,%f,%f", &v[0], &v[1], &v[2]);
            for (int k = 0; k < 3; ++k) weapon.weapon_preview_rotation[k] = v[k];
        }
        if (const char* e = gcmod::dev_env("GC_DEBUG_HELDS")) weapon.weapon_mesh_scale = static_cast<float>(std::atof(e));
        weapon.ammo_mesh = gcmod::kAmmoChargeGlb;
        weapon.display_name = "Giant Clank";
        weapon.fire = fire_clank_weapon;
        weapon.user = &mod;
        const bool registered = mod.api().rac1_weapon_register != nullptr && mod.rac1_weapon_register(weapon) == OPENRAC_HOOK_OK;
        gcmod::parity_note("rac1_weapon_register", registered);
        if (!registered) throw openrac::Error("Could not register the Giant Clank weapon");
        gcmod::hud_icons_enable_weapon_grid(true);
        mod.info("Giant Clank registered as a weapon");
    }

    mod.info("giant-clank loaded: price " + std::to_string(g.price) + ", hold " +
             std::to_string(g.hold_ticks_needed) + " ticks, infinite ammo " +
             (g.infinite_ammo ? "on" : "off"));
}

}  // namespace

OPENRAC_MOD_CPP("giant-clank", "0.1.1", load)

extern "C" OPENRAC_MOD_EXPORT void openrac_mod_unload(void) {
    baked::stop();
}
