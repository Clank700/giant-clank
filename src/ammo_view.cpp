// Giant Clank's ammunition models: placement in the world and in the vendor. MIT licensed. See ammo_view.hpp.
#include "ammo_view.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <set>
#include <string>
#include <vector>

#include "ammo_models.hpp"
#include "gcmod.hpp"
#include "hud_icons.hpp"
#include "hud_icons.hpp"

namespace gcmod {
namespace fs = std::filesystem;

namespace {

constexpr std::int32_t kClassCannon = 1438, kClassRockets = 204;   // the pickup classes of items 0 and 1 (ammo_crates.cpp)

struct State {
    bool ready = false;
    std::string plugin_dir;
    int model[3] = {-1, -1, -1};   // item 0 / 1 (the ammunitions) and 2 (the transformation charge: Giant Clank's head), this level
    std::set<int> ours;        // moby slots drawn with a model (the pickups of the crates' drops)
    std::set<int> seen;        // moby slots of the pickup classes already told apart
    struct Expect { float at[3]; int ticks; };
    std::vector<Expect> expect;
} g;

}  // namespace

void ammo_view_init(openrac::Mod& mod, const std::string& plugin_dir, const std::string& data_dir) {
    g = State();
    AmmoPictogram ball, rocket;
    if (!hud_pictogram_rgba(mod, 0, ball.rgba, ball.w, ball.h)) { ball.w = ball.h = 0; ball.rgba.clear(); mod.warn("ammo models: the RAC2 ring ball could not be read: the old printing is only erased"); }
    if (!hud_pictogram_rgba(mod, 1, rocket.rgba, rocket.w, rocket.h)) { rocket.w = rocket.h = 0; rocket.rgba.clear(); mod.warn("ammo models: the RAC2 rocket could not be read"); }
    std::string why;
    g.plugin_dir = plugin_dir;
    g.ready = ammo_models_derive(plugin_dir, data_dir, std::string(mod.version()), ball, rocket, why);
    mod.info(std::string("ammo models: ") + (g.ready ? "ready (" + why + ")" : "missing (" + why + ")"));
    if (g.ready) {   // the HUD boxes' pictures: renders of the two models
        HudPicture pc, pr, ph;
        std::vector<std::uint8_t> head_rgba;
        const bool ok = ammo_hud_pictures(plugin_dir, pc, pr);
        const bool head_ok = ammo_charge_pictures(plugin_dir, head_rgba, ph);
        mod.info(std::string("ammo HUD pictures: ") + (ok ? "rendered" : "not rendered") + ", charge head " + (head_ok ? "rendered" : "not rendered"));
        if (ok) hud_set_box_pictures(pc, pr, head_ok ? ph : HudPicture(), head_ok ? head_rgba : std::vector<std::uint8_t>());
    }
}

bool ammo_view_ready() { return g.ready; }

void ammo_view_forget() {
    g.model[0] = g.model[1] = g.model[2] = -1;
    g.ours.clear();
    g.seen.clear();
    g.expect.clear();
}

int ammo_view_model([[maybe_unused]] openrac::Mod& mod, [[maybe_unused]] int item) {
    if (!g.ready || item < 0 || item > 2) return -1;
    if (item == 2 && !fs::exists(fs::path(g.plugin_dir) / kAmmoChargeGlb)) return -1;
    if (g.model[item] < 0) g.model[item] = mod.model_create(item == 0 ? kAmmoCannonGlb : item == 1 ? kAmmoRocketsGlb : kAmmoChargeGlb);
    return g.model[item];
}

void ammo_view_matrix(int item, int where, float out[16]) {
    // the vendor's canister is smaller than the Bomb Glove ammo model, and the game's pickup of the cannon (R.Y.N.O. ammo) is smaller too
    float s = item == 0 ? (where == 1 ? 0.85f : 0.8f) : 1.0f, dz = 0.0f;   // the charge's head is built about as high as the canisters (mod.cpp derive_charge_head)
    if (where == 0) {
        if (const char* e = dev_env("GC_DEBUG_AMMOPICK")) std::sscanf(e, "%f,%f", &s, &dz);
    } else {
        if (const char* e = dev_env("GC_DEBUG_AMMOPAD")) std::sscanf(e, "%f,%f", &s, &dz);
    }
    (void)item;
    for (int i = 0; i < 16; ++i) out[i] = 0.0f;
    out[0] = out[5] = out[10] = s;
    out[14] = dz;
    out[15] = 1.0f;
}

void ammo_view_expect_drop(const float crate_at[3]) {
    State::Expect e;
    for (int i = 0; i < 3; ++i) e.at[i] = crate_at[i];
    e.ticks = 90;   // the pickups of a break appear within a few ticks of it
    g.expect.push_back(e);
}

void ammo_view_tick([[maybe_unused]] openrac::Mod& mod, [[maybe_unused]] bool owned) {
    if (!g.ready || !owned || !mod.has_moby_models() || dev_env("GC_DEBUG_AMMONOPICK")) return;   // GC_DEBUG_AMMONOPICK (developers): the game's own pickup models
    for (auto it = g.expect.begin(); it != g.expect.end();) it = (--it->ticks <= 0) ? g.expect.erase(it) : it + 1;
    std::set<int> alive;
    for (const openrac_moby& m : mod.moby_list()) {
        if (m.oclass != kClassCannon && m.oclass != kClassRockets) continue;
        if ((m.flags & OPENRAC_MOBY_DEAD) || m.state >= 0x80) continue;
        alive.insert(m.slot);
        if (g.seen.insert(m.slot).second) {   // first seen: ours when a drop of the crates is happening where it is
            for (const State::Expect& e : g.expect) {
                const float dx = m.position[0] - e.at[0], dy = m.position[1] - e.at[1], dz = m.position[2] - e.at[2];
                if (dx * dx + dy * dy + dz * dz < 40.0f * 40.0f) { g.ours.insert(m.slot); break; }
            }
        }
        if (!g.ours.count(m.slot)) continue;
        const int item = m.oclass == kClassCannon ? 0 : 1;
        const int model = ammo_view_model(mod, item);
        if (model < 0) continue;
        float mat[16];
        ammo_view_matrix(item, 0, mat);
        const int r = mod.moby_model_slot(m.slot, model, mat);
        parity_note("moby_model_slot ammo view", r == OPENRAC_HOOK_OK);
        if (r == OPENRAC_HOOK_UNKNOWN) g.model[item] = -1;   // the model went with its level: made again next tick
    }
    for (auto it = g.seen.begin(); it != g.seen.end();) {   // a pickup gone: its slot is forgotten, its override taken off
        if (alive.count(*it)) { ++it; continue; }
        if (g.ours.erase(*it)) mod.moby_model_clear(*it);
        it = g.seen.erase(it);
    }
}

}  // namespace gcmod
