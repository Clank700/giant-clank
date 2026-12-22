// Shared declarations of the Giant Clank mod (MIT licensed). One namespace, a few globals, three source files:
//   mod.cpp     entry point, pad combo, Giant Clank's body (model parts, Ratchet on his back, camera by mode byte)
//   combat.cpp  rockets, punch, cannon blast, their effects and damage
//   shop.cpp    ammo purchase, the Giant Clank ability's purchase, saved state, the vendor overlay
#pragma once
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>
#include <vector>
// LAGFIX begin (research/findings/52-first-use-lag.md): the probe's includes
#include <chrono>
#include <cstdio>
#include <set>
// LAGFIX end

#include "openrac/mod.hpp"

// SDKFEAT: what the SDK this is built against has. The mod REQUIRES the new SDK (the interfaces of research/findings/62-mod-sdk-features.md: the overlay over
// the game's menus, RGBA images, subtract blends); the code below that uses them is compiled in only when the header has them (the pinned 1.14 build is a
// transitional fallback) and used only when the port reports them at run time (has_* of mod.hpp, overlay_has_* of the frame's overlay).
#if defined(OPENRAC_OVERLAY_MENU)
#define GC_HAVE_OVERLAY_PHASES 1   // on_overlay_phases, openrac_overlay.phase
#endif
#if defined(OPENRAC_TEXTURE_SIDE_MAX)
#define GC_HAVE_TEXTURES 1         // texture_create, openrac_overlay.image
#endif
#if defined(OPENRAC_OVERLAY_BLEND_SUBTRACT)
#define GC_HAVE_BLEND 1            // openrac_overlay.set_blend, the subtract blend
#endif
// VENDORPV (research/findings/72-vendor-preview-model.md): moby_model_class (interface 1.33, menu scope) draws the vendor's preview of Giant
// Clank's row with the game's own Giant Clank mesh; the code that uses it is compiled in only with an SDK that has it.
#if defined(OPENRAC_MODEL_MENU)
#define GC_HAVE_MOBY_CLASS 1       // moby_model_class, model_create: the vendor preview of Giant Clank's row
#endif
#ifdef GC_HAVE_MOBY_CLASS
constexpr const char* kVendorPose = "gc/vendor/giant_pose.glb";   // written by mod.cpp at load (the mod's folder), drawn by shop.cpp
constexpr const char* kWeaponsPreviewPose = "gc/vendor/giant_pose_weapons.glb";   // the idle pose centred on the origin (the Weapons screen turntable; mod.cpp derive_vendor_pose)
constexpr const char* kVendorPoseRocket = "gc/vendor/giant_pose_rocket.glb";   // the Circle volley's pose (the rockets row)
constexpr const char* kVendorPoseBlast = "gc/vendor/giant_pose_blast.glb";     // the Triangle charge's pose (the cannon row)
#endif

namespace gcmod {

// Developer knobs (environment variables GC_*) exist only in a build made with -DGC_DEV=ON (tools/run.cjs and the reference mode use
// them); a release build ignores the environment completely.
inline const char* dev_env([[maybe_unused]] const char* name) {
#ifdef GC_DEV
    return std::getenv(name);
#else
    return nullptr;
#endif
}

// Parity trace (developers, GC_PARITY): every game symbol the mod asks for by name (resolved or not) and how often each feature really ran or was refused.
// tools/parity.py runs one scenario on PAL and on NTSC-U and fails on any difference in what resolved or ran (research/findings: "parity harness").
void parity_note(const char* name, bool ok);                 // a feature's call: ok = it ran, !ok = it was refused/unavailable
void parity_resolved(const char* name, bool resolved);       // a game symbol asked for by name
void parity_tick(openrac::Mod& mod, int tick);               // prints the table at 1200 and 3000 ticks

// Addresses that differ between the PAL and the NTSC-U disc (hero fields are relative to `hero` and the same on both).
struct Disc {
    openrac::gaddr hero = 0x13F450;      // g_hero
    openrac::gaddr bolts = 0x15EE98;     // s32
    openrac::gaddr ammo = 0x13D530;      // s32[37], by item id
    openrac::gaddr owned = 0x13D5C8;     // u8[0x25], by item id
    openrac::gaddr layout = 0x141FA0;    // s32[8]: the player's quick-select layout (item ids, 0 = empty), part of the game's save
    openrac::gaddr wheel_table = 0x15FB78;   // the in-play Quick Select's table pointer (level-0 data): the ring's eight slots, 0x1C each
    openrac::gaddr price_l0 = 0x1C43B0;  // vendor price records (level-0 data), 0x18 each, by item id
    openrac::gaddr dialog_l0 = 0x1CA7C0; // the vendor menu's state (level-0 data)
    float ticks_per_second = 60.0f;   // the port ticks at 60 a second (measured), PAL and NTSC alike
    // the vendor's tables that make Giant Clank's row (PAL; the NTSC-U addresses are filled in when verified)
    float hud_tan_ratio = 0.756f;       // PAL vertical/horizontal projection tangent ratio
    bool vendor_tables = true;
    openrac::gaddr info_table = 0x1864D0;    // item_info_table (exe address, relocate before access), 0x4C each: +0 message id, +0x10 class, +0x38 icon
    openrac::gaddr prices_exe = 0x1E02B0;    // vendor_item_prices (exe), 0x18 each, the copy the monitor reads
    openrac::gaddr fallback_text = 0x199A68; // the text of a message the game does not have (exe)
    openrac::gaddr vendor_info_l0 = 0x1C2488; // vendor_item_info (level-0 data), 0x14 each: +0 sound, +0x10 help text id
    openrac::gaddr vendor_pose_l0 = 0x1C8C00, vendor_part_l0 = 0x1C92F0, vendor_slot30_l0 = 0x1C9C30;   // the vendor's placement tables, 37 entries of 0x30 / 0x40 / 0x30 (level-0 data)
    openrac::gaddr class_count = 0x160048, class_ids_l0 = 0x1CBE40;   // class_resource_count (exe data) and class_resource_ids (level-0 data)
    openrac::gaddr defs_l0 = 0x179BC0;       // item_defs (level-0 data), 0x4C each: +0x10 class of the model shown
    // Everything else the mod addresses by number (PAL v2.00 here; NTSC-U in disc_for, evidence in research/findings/123-ntsc-static-port.md).
    // 0 means "no verified address on this disc": the code that needs it checks and stays off.
    openrac::gaddr impure_ptr = 0x12F86C;    // _impure_ptr: the newlib reent that _malloc_r and _free_r take (exe)
    openrac::gaddr hud_arena = 0x19A4E8;     // hud_state: the HUD arena (exe)
    openrac::gaddr gs_cursor = 0x15EF74, gs_base = 0x15EF8C, gs_start = 0x15EF78;   // the GS texture allocation cursor, base and start (exe)
    openrac::gaddr chan_records = 0x199C60;  // the HUD channel records, 0x90 each (exe)
    openrac::gaddr pause_menu = 0x1D5F70, weapon_cells = 0x1CF4A0;   // menu_system and the Weapons grid's cells (exe)
    openrac::gaddr help_owner = 0x15F6B4, help_message = 0x161388;   // try_set_help_message's current owner and message id (exe)
    openrac::gaddr ship_index = 0x13E156;    // ship_index (exe): +2 is cleared when boarding resumes
    std::int32_t msg_ship = 0x53E9;          // the ship pad's prompt (help message, owner 2): the text ids differ between the two discs
    std::int32_t msg_vendor = 0x53E8;        // the Gadgetron vendor's prompt (help message, owner 1)
    openrac::gaddr clip_table = 0x160134;    // clip_volume_table (exe)
    openrac::gaddr tint_block = 0x15F430;    // screen_tint_quad (exe): +0 on, +4 rgba, +8 GS register word
    openrac::gaddr hurt_pool = 0x13E650;     // the voice pool (exe): Ratchet's pending hurt voices
    openrac::gaddr camera_pos = 0x187180;    // camera_position (exe)
    openrac::gaddr language = 0x15EE88;      // game_language (exe; the NTSC-U disc has one language, the mod forces 1)
    openrac::gaddr l15_camera = 0x167300;    // l15_camera (level-15 data)
    openrac::gaddr l01_camera = 0x1672C0;    // level 1's camera position (level-1 data)
    openrac::gaddr ship_request_l0 = 0x15F710;   // ship_level_exit_requested (level-0 data): set when the hero boards the ship
    openrac::gaddr selector_l0 = 0x15F674;   // item_selector_hud_inhibit (level-0 data)
    std::uint32_t view_context[19] = {0x16CB40, 0x16CF40, 0x16D0C0, 0x16CBC0, 0x16CC40, 0x16CF40, 0x16D2C0, 0x16CB40, 0x16D2C0, 0x16CC40,
                                      0x16CF40, 0x16D4C0, 0x16CF40, 0x16CDC0, 0x16D240, 0x16D0C0, 0x16CEC0, 0x16D3C0, 0x16D4C0};   // UpdateViewContext's block per level
    // The native blast and Circle effects (blast_native.cpp, circle_fx.cpp): PAL v2.00 values here, NTSC-U 1.00 in disc_for (each byte-paired with
    // tools/ntsc_check.py / ntsc_check_overlay.py and read in the NTSC-U decomp; research/findings/123).
    openrac::gaddr frame_scale = 0x15EE60, frame_scale_sq = 0x15EE64, frame_time = 0x15EE6C, frame_time_sq = 0x15EE70;   // the game's frame globals (exe)
    openrac::gaddr zero_vec = 0x15F660;                                // quartu_zero_vec: the native's zero vector argument
    openrac::gaddr hero_moby = 0x1414D0;                               // g_hero_moby (exe): the hero's moby pointer
    openrac::gaddr class_slot_by_id = 0x1B3E40, class_id_by_slot = 0x1B3C80;   // the resident class tables (exe)
    openrac::gaddr tracked = 0x161490, hit_list = 0x178000, lights = 0x1803C0, coll_hit = 0x173F40;   // level-0 data: the blast's tracked moby, the hit list, the point lights, CollisionHit
    openrac::gaddr l15_image_base = 0x15F040;                          // level-15 overlay on the disc: file offset = game address - this (the load address + 0x40; the whole 4 KB around the template matches)
    openrac::gaddr l15_primary = 0x1E2960, l15_secondary = 0x1E2978, l15_template = 0x1E2910;   // the missile burst palettes and the camera blast template
    openrac::gaddr l15_owner_life = 0x16027C, l15_texture_word = 0x1B29AC, l15_smoke_ptr = 0x1B29DC, l15_glow_gate = 0x15F6B4;   // level-15 data
    // Features whose NTSC-U inputs are not all verified stay off there (one info line at load): the native blast and Circle effects need level
    // data addresses with no NTSC-U pair (kTracked, the hit list, the level-15 image), the sounds read the disc's sound layout.
    int scene_ticks_per_second = 50, scene_ticks_per_chunk = 80;   // the transformation scene's clock (scene_clip.hpp); PAL 50 / 80, NTSC-U 60 / 96
    bool native_fx = true;
    bool sounds = true;
    bool hud_icons = true;
};
extern Disc D;
// quick_select.cpp: the in-play ring keeps to the items the player put on it.
void quick_select_update(openrac::Mod& mod, std::uint32_t selector);
void quick_select_draw(openrac::Mod& mod);

Disc disc_for(std::string_view version);   // the table of "pal" or "ntsc" (gcnames.cpp)
void disc_dump(openrac::Mod& mod);          // GC_DEBUG_DISCTABLE: the resolved Disc and symbol tables of both discs, logged

// Game symbols per disc (gcnames.cpp): the PAL symbol in, this disc's symbol out (PAL: unchanged). A name without a verified NTSC-U
// counterpart resolves to nothing, so the caller's null check keeps the feature off. names_init picks the table once at load.
void names_init(openrac::Mod& mod);
const char* fname(const char* pal);

constexpr int kItemDevastator = 0x0B;
constexpr int kItemRyno = 0x17;
constexpr int kItemGiantClank = 0x24;   // an item id the game never uses: Giant Clank's row in the vendor

// The mod's settings (openrac-mod.json), read once at load by mod.cpp (read_settings) and clamped there. The initial values are the ones the mod
// always had, so a player who changes nothing plays what the mod played before the settings existed.
struct Settings {
    std::int64_t price = 180000;
    bool infinite_ammo = false;
    bool vendor_row = false;   // experimental: Giant Clank as a row of the vendor menu
    // the economy (shop.cpp, ammo_crates.cpp, hud_icons.cpp): charges are the ammunition of item 0x24 itself, rockets item 1, cannon balls item 0
    int charge_price = 125, max_charges = 5, charge_cost = 1, start_charges = 1;   // charge_cost: charges one transformation takes
    int rocket_price = 12, cannon_price = 320, pda_markup = 2;                       // bolts per piece; the PDA sells at pda_markup times
    int max_rockets = 200, max_cannon = 8;
    int start_rockets = 100, start_cannon = 4;                                     // what buying the ability gives (never lowers what is held)
    int crate_every = 4;                                                            // every Nth ammo-crate break drops Giant Clank ammunition (0: never)
    int crate_rockets = 2, crate_cannon = 1;                                        // pieces in one crate pickup
    // combat (combat.cpp, circle_fx.cpp, mod.cpp)
    float rocket_damage = 3.0f, rocket_radius = 3.0f;
    int rockets_per_volley = 2;                // 1 or 2 pods fire; each rocket takes one piece of ammunition
    float aim_cone = 0.34906584f;              // radians: Circle's auto-aim cone (native 20 deg = 0.34906584; the setting is in degrees)
    float punch_damage = 40.0f, landing_damage = 40.0f, blast_damage = 20.0f;
    float blast_size = 1.0f;                   // factor on the Triangle blast's damage sphere (3 growing to 23)
    int blast_cooldown_ticks = 301;            // the Triangle cooldown at 60 ticks a second (scaled to the port's tick rate where it is used)
    float damage_taken = 1.0f;                 // factor on the damage Giant Clank takes
};
extern Settings S;

// What the player has bought (saved per memory-card slot in the mod's own data folder).
struct Wallet {
    bool owned = false;  // the Giant Clank ability (the ammunition itself is the game's own counters, D.ammo[0/1])
};
extern Wallet W;
// The ammunition maxima and the charge price are S.max_rockets, S.max_cannon, S.max_charges and S.charge_price (the charges are bought at a vendor, never dropped).

// Button presses of this tick (edges), filled by the pad callback; the buttons are taken away from the game while they count.
struct Input {
    bool circle = false, square = false, triangle = false;  // Giant Clank's attacks
    bool l1 = false, r1 = false;                            // the vendor overlay's buy buttons
};
extern Input In;
extern bool g_circle_held;   // Circle is down: the game keeps the missile state while it is held (hero_hud_and_actions.c:1918)

// What combat needs of Giant Clank this tick.
struct Frame {
    float pos[3] = {};     // the hero's place (Giant Clank's feet)
    float yaw = 0;
    int hero_slot = -1;
    bool have_arm_points = false;
    float arm_points[2][3] = {};  // world places of the two rocket pods
    float scale = 0.75f;      // Giant Clank's size
};

// combat.cpp
void combat_init(openrac::Mod& mod, const std::string& plugin_dir);  // writes the effect mesh
void combat_reset(openrac::Mod& mod);                                 // level change or transform off: drop everything
// Runs one tick; returns the clip Giant Clank should play for an attack he starts (-1 none) and how long it lasts in ticks.
int combat_tick(openrac::Mod& mod, const Frame& f, int* ticks);
void combat_hud(openrac::Mod& mod, std::vector<openrac_hud_text>& lines, bool icons);   // icons: the counts only, beside the icon sprites
bool combat_busy();
bool combat_punch_frame(int& rec, float& af);      // the Square's clip runs (not blending in): its combo step and anim frame
float combat_punch_advance(int rec, float af, float z);   // this tick's lunge step (world units along his yaw), findings 106
void combat_punch_stop();                          // a wall or a drop: no more lunge in this punch
int combat_blast_age();
bool combat_cooling();                                  // the Triangle attack is cooling down (the gauge shows its ball)
void combat_screen_tint(float out[4]);                  // the veil the charge puts over the picture (alpha 0: none)
void combat_landing(openrac::Mod& mod, const float at[3]);
void combat_descent(openrac::Mod& mod, const float feet[3]);   // Cross descent: hurts what stands at his feet, each tick (findings/77)
extern bool g_cross_edge;   // Cross was pressed this tick while he is Giant Clank
// LANDPROBE (findings/77, developers GC_PROBE_LAND): the native-probe hooks and the per-tick placement and sphere log
namespace probe_native { void register_hits(openrac::Mod& mod); void frame(openrac::Mod& mod); }   // Giant Clank lands from a jump: the game's landing sphere (class 0x593)
void combat_test_glow(openrac::Mod& mod, const float at[3]);   // developers: a lasting glow sphere 8 above `at`, to see whether effects render  // an attack is playing

// shop.cpp
void state_load(openrac::Mod& mod);
void state_save(openrac::Mod& mod);    // a no-op: purchases and shots call it; the file is written by state_commit
// What the mod put in the game's own memory for item 0x24 (its flag and charges), taken out while the game writes its save and put back after,
// so the memory card never holds anything of the mod's: a card saved with the mod loads in the stock game exactly as a stock card (findings 127).
struct CardScrub { std::uint8_t flag; std::int32_t charges; std::int32_t layout_slot; };   // layout_slot: where item 0x24 sat in the quick-select layout (-1: nowhere)
// The vendor's ticker sentence for the mod's rows (findings 129): the hook asks ticker_before for the id to hand to the game's msg_string.
// The crate pickups' messages of the mod's two ammunitions: ids no text bank of the game holds (the highest it has is 21505), answered by the same hook
// (item 0 blast: base = many, base+1 = one; item 1 rockets: base+2, base+3).
constexpr std::int32_t kPickupMsgBase = 30001;
std::int32_t ticker_before(openrac::Mod& mod, std::int32_t id);
void ticker_restore(openrac::Mod& mod);
CardScrub card_scrub(openrac::Mod& mod);
void card_unscrub(openrac::Mod& mod, const CardScrub& held);
void state_commit(openrac::Mod& mod);  // the slot file, when the game writes its own save
void state_reset(openrac::Mod& mod);   // a new game
// Vendor overlay and purchases; adds HUD lines. Returns the PAD_* buttons the overlay takes this tick.
void shop_tick(openrac::Mod& mod, std::vector<openrac_hud_text>& lines);
void shop_init(openrac::Mod& mod);   // during load: the Options page where Giant Clank and its ammunition are bought
bool vendor_menu_open(openrac::Mod& mod, bool* pda);
// ammo_crates.cpp: ammo crates drop the Giant Clank ammunitions while owned (item 0 cannon, 1 rockets); the records are written per tick
namespace crates { void choose_drop(openrac::Mod& mod, std::uint32_t moby, std::uint32_t out_item, int count); void frame(openrac::Mod& mod); void walk_break(openrac::Mod& mod, float body_radius, float body_height);
void detonate_explosive_in_sphere(openrac::Mod& mod, const float c[3], float radius, bool send_hit = false); }
void vendor_add_row(openrac::Mod& mod);
void vendor_open_begin();                 // the game opens a vendor menu (Vendor_OpenMenu): its first build turns the list so the cursor lands on the stock row
void vendor_open_end();
void vendor_list_finish(openrac::Mod& mod);   // the end of the build hook: the turn of the list (findings/119)
bool vendor_list_ammo_begin(openrac::Mod& mod);
void vendor_select_purchased_charge(openrac::Mod& mod);
void vendor_purchase_preview(openrac::Mod& mod);
void vendor_menu_tick();
void vendor_selected_prepare(openrac::Mod& mod);   // right before the game sets up the selected row's model and text   // called every time the game runs the vendor menu's own update
void giant_clank_bought(openrac::Mod& mod, bool by_vendor = false);   // the game's own purchase gave item 0x24   // called after the game builds the vendor's rows
// The ammunition of Giant Clank is the game's own counter of item 0 (cannon) and 1 (rockets): D.ammo. The mod's slot file keeps a mirror of it.
int ammo_count(openrac::Mod& mod, int item);
void ammo_set(openrac::Mod& mod, int item, int value);   // clamped to the item's maximum
int charges(openrac::Mod& mod);          // the transformation charges the player holds (item 0x24's ammunition counter)
bool spend_charge(openrac::Mod& mod);    // one charge for a transformation into Giant Clank; false when there is none (always true with infinite ammo)
bool spend_rocket(openrac::Mod& mod), spend_cannon(openrac::Mod& mod);  // false when out of ammo (always true with infinite ammo)

// LAGFIX begin (research/findings/52-first-use-lag.md) ---------------------------------------------------------------------------------
// Developer probe, on with GC_DEBUG_TICKGAP=1 (a GC_DEV build, tools/run.cjs --env): where the time of a long tick goes. The notes are
// what the mod did since the last tick: each mesh path made for the first time (the port reads the whole level again in the gap after
// the tick that made it: api_prop_create, mod_play.cpp), the attacks, the scene's start, a sound's first play, the load's steps. A tick that
// took over 25 ms is logged with its notes; events are logged always. Nothing here changes what the mod does.
namespace lag {
using Clock = std::chrono::steady_clock;
inline double ms_since(Clock::time_point t) { return std::chrono::duration<double, std::milli>(Clock::now() - t).count(); }
inline bool on() {
    static const bool v = dev_env("GC_DEBUG_TICKGAP") != nullptr;
    return v;
}
struct Note {
    std::string what;
    double ms;      // < 0: an event (no time)
    bool event;
};
struct State {
    bool have = false;
    Clock::time_point start{};
    long tick = 0;                 // on_frame calls so far
    double own_ms = 0.0;           // the last tick's own time (on_frame's body)
    std::vector<Note> notes;       // since the last tick began
    std::set<std::string> seen;    // the mesh paths made so far
};
inline State& st() {
    static State s;
    return s;
}
inline void note(const std::string& what, double ms) {
    if (on() && ms >= 0.5) st().notes.push_back({what, ms, false});
}
inline void event(const std::string& what) {
    if (on()) st().notes.push_back({what, -1.0, true});
}
// A mesh path is registered with the port (no prop kept): its later props are not a new read.
inline void seen(const std::string& path) {
    if (on()) st().seen.insert(path);
}
// A prop of `path` was just made (id: its prop id, or -1). The first time a path is made, the port reads the level again.
inline int created(const std::string& path, int id) {
    if (on() && st().seen.insert(path).second) st().notes.push_back({std::string("new mesh ") + path + (id < 0 ? " (no prop)" : ""), 0.0, false});
    return id;
}
// Times a step; its time is noted when the scope ends.
struct Scope {
    std::string what;
    Clock::time_point t0 = Clock::now();
    explicit Scope(std::string w) : what(std::move(w)) {}
    ~Scope() { if (on()) note(what, ms_since(t0)); }
};
// A load step, printed at once (the mod's load is not a tick).
inline void load_step(openrac::Mod& mod, const char* what, Clock::time_point t0) {
    if (!on()) return;
    char b[160];
    std::snprintf(b, sizeof b, "LAG load: %s %.1f ms", what, ms_since(t0));
    mod.info(b);
}
// The start of a tick (on_frame): logs the tick before when it took over 25 ms, with its notes, and logs its events.
inline void frame_begin(openrac::Mod& mod) {
    if (!on()) return;
    State& s = st();
    const Clock::time_point now = Clock::now();
    if (s.have) {
        const double gap = std::chrono::duration<double, std::milli>(now - s.start).count();
        if (gap > 25.0) {
            char b[120];
            std::snprintf(b, sizeof b, "LAG tick %ld gap %.1f ms (own %.1f ms):", s.tick, gap, s.own_ms);
            std::string line = b;
            for (const Note& n : s.notes) if (!n.event) {
                char nb[200];
                std::snprintf(nb, sizeof nb, " [%s %.1f ms]", n.what.c_str(), n.ms);
                line += nb;
            }
            mod.info(line);
        }
        for (const Note& n : s.notes) if (n.event) mod.info("LAG event after tick " + std::to_string(s.tick) + ": " + n.what);
    }
    s.notes.clear();
    s.have = true;
    s.start = now;
    ++s.tick;
}
// The tick's own time: set when on_frame's body ends.
struct FrameScope {
    Clock::time_point t0 = Clock::now();
    ~FrameScope() { if (on()) st().own_ms = ms_since(t0); }
};
}  // namespace lag
// LAGFIX end

}  // namespace gcmod
