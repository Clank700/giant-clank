// Per-disc game symbols. The mod names game functions by their PAL v2.00 symbols (func_XXXXXXXX boot, func_Lnn_XXXXXXXX level overlay);
// api().function() matches the disc's own symbol exactly, so on the NTSC-U disc every lookup goes through fname(): PAL names pass
// through unchanged (the PAL build is bit-identical), NTSC-U gets the counterpart symbol (FUN_XXXXXXXX / FUN_Lnn_XXXXXXXX) from the table
// below, and a name with no verified NTSC-U counterpart resolves to nothing (the caller's null check turns the feature off) with one
// info line. Evidence per row: research/findings/123-ntsc-static-port.md. Boot-exe rows are byte-paired by tools/ntsc_check.py; level
// rows come from the decomp's own PAL->NTSC function map (games/rac1/decomp/config/overlays/us_map.tsv, fingerprint 1.00).
#include "gcmod.hpp"

#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <string>

namespace gcmod {
namespace {

struct Row { const char* pal; const char* ntsc; };   // ntsc == nullptr: no verified counterpart (UNKNOWN)

const Row kNames[] = {
    {"func_00113B70", "_free_r"},
    {"func_00114920", "_malloc_r"},
    {"func_0012E060", "FUN_0012df20"},
    {"func_001F9850", "FUN_001f96f8"},  // port fastfunc.c + bytes (twins)
    {"func_001F9878", "func_001F96B0"},
    {"func_001F9908", "FUN_001f9740"},
    {"func_001F9B50", "FUN_001f9988"},
    {"func_001F9BD8", "FUN_001f9a10"},
    {"func_001F9BF0", "FUN_001f9a28"},
    {"func_001F9C30", "FUN_001f9a68"},
    {"func_001F9CE8", "FUN_001f9b20"},
    {"func_001F9F90", "FUN_001f9dc8"},
    {"func_001F9FA8", "FUN_001f9de0"},
    {"func_001FA898", "FUN_001fa6d0"},
    {"func_001FFB38", "FUN_001ff308"},
    {"func_001FFC48", "FUN_001ff418"},
    {"func_001FFCB0", "FUN_001ff480"},
    {"func_00200198", "FUN_001ff960"},
    {"func_0020D348", "FUN_0020c4f8"},
    {"func_0020D678", "FUN_0020c828"},
    {"func_00213D28", "FUN_00212ed8"},
    {"func_00213DE0", "FUN_00212f90"},
    {"func_002140B0", "FUN_00213260"},
    {"func_002140F8", "FUN_002132a8"},
    {"func_00214158", "FUN_00213308"},
    {"func_002141A8", "FUN_00213358"},
    {"func_002153E8", "FUN_00214598"},
    {"func_00215570", "FUN_00214720"},
    {"func_002156E0", "FUN_00214890"},
    {"func_00215C00", "FUN_00214db0"},
    {"func_00215F80", "FUN_00215130"},
    {"func_00218928", "FUN_00217a30"},
    {"func_00218930", nullptr},  // only probed (dev)
    {"func_0022EB08", "FUN_0022d7f0"},
    {"func_L00_001EFFF0", "func_L00_001EFC70"},
    {"func_L00_001F2BE8", "FUN_L00_001f2868"},
    {"func_L00_001FF240", "FUN_L00_001ff290"},
    {"func_L00_001FF3E0", "FUN_L00_001ff430"},
    {"func_L00_001FF4B0", "FUN_001f9bf8"},
    {"func_L00_001FF860", "FUN_001f9e90"},
    {"func_L00_002110C0", "FUN_L00_00210a08"},
    {"func_L00_00217718", nullptr},  // us_map method aligned 0.98, not a fingerprint match
    {"func_L00_0023EF78", "FUN_L00_0023e5e0"},
    {"func_L00_0023F1D0", "FUN_L00_0023e838"},
    {"func_L00_00250800", "FUN_L00_0024f7c8"},
    {"func_L00_002514B8", nullptr},  // handled by the rider's own NTSC branch (boot FUN_0020d580)
    {"func_L00_00251E30", "FUN_L00_00250df8"},
    {"func_L00_00258BC8", "FUN_L00_00257b90"},
    {"func_L00_00259148", "FUN_L00_00258110"},
    {"func_L00_0025A8C0", "FUN_L00_00259888"},
    {"func_L00_0025A8E8", "FUN_L00_002598b0"},
    {"func_L00_0025BA50", "FUN_L00_0025a9f8"},
    {"func_L00_0025D390", "FUN_002141f8"},  // 12-word leaf, unique masked match at NTSC 0x25C338 (level 0); the port calls it FUN_002141f8
    {"func_L00_002618D8", "FUN_L00_00260860"},
    {"func_L00_00264140", "FUN_L00_002630c8"},
    {"func_L00_0026AA10", "FUN_L00_00269b70"},
    {"func_L00_0026B368", "FUN_L00_0026a4c8"},
    {"func_L00_0026B890", "FUN_L00_0026a9f0"},
    {"func_L00_0026CA10", "FUN_L00_0026bb70"},
    {"func_L00_0026DA50", "FUN_L00_0026cbb0"},
    {"func_L00_0026E940", "FUN_L00_0026daa0"},
    {"func_L00_00272158", "FUN_L00_002712b8"},
    {"func_L00_002757E8", "FUN_L00_00274948"},
    {"func_L00_00299B68", nullptr},  // us_map method aligned 0.85, not a fingerprint match
    {"func_L00_0029BA20", "FUN_L00_0029a6b0"},  // us_map aligned 1.00
    {"func_L00_0029C9E8", "FUN_L00_0029b680"},
    {"func_L00_002AAE20", "FUN_L00_002a9b80"},
    {"func_L00_002ADBB0", "FUN_L00_002ac910"},
    {"func_L00_002B0738", "FUN_L00_002af450"},
    {"func_L00_002D4CE8", "FUN_L00_002d3838"},
    {"func_L00_002E9900", "FUN_L00_002e8450"},
    {"func_L00_002E9968", "FUN_L00_002e84b8"},
    {"func_L15_002092E0", "FUN_L15_00208ca8"},
    {"func_L15_0029FF90", "FUN_L15_0029edb0"},
};

bool g_ntsc = false;
openrac::Mod* g_mod = nullptr;
std::set<std::string> g_reported;
constexpr const char* kNone = "gc_no_ntsc_counterpart";   // never a game symbol: api().function() answers null

}  // namespace

void names_init(openrac::Mod& mod) {
    g_mod = &mod;
    g_ntsc = mod.version() == "ntsc";
    g_reported.clear();
}

const char* fname_raw(const char* pal);
const char* fname(const char* pal) {
    const char* r = fname_raw(pal);
    if (pal != nullptr && g_mod != nullptr && dev_env("GC_PARITY") != nullptr) parity_resolved(pal, g_mod->api().function(r) != nullptr);
    return r;
}

const char* fname_raw(const char* pal) {
    if (!g_ntsc || pal == nullptr) return pal;   // PAL (and any name that is not a PAL symbol, e.g. a descriptive alias): unchanged
    for (const Row& r : kNames) {
        if (std::strcmp(r.pal, pal) != 0) continue;
        if (r.ntsc != nullptr) return r.ntsc;
        break;
    }
    if (std::strncmp(pal, "func_", 5) != 0) return pal;   // not a symbol of the PAL table
    if (g_mod != nullptr && g_reported.insert(pal).second)
        g_mod->info(std::string("ntsc: no verified NTSC-U counterpart of ") + pal + ": the feature that needs it stays off");
    return kNone;
}

// The address table of each disc. PAL v2.00: the values the mod always used (Disc's own initialisers). NTSC-U 1.00: see findings/123.
Disc disc_for(std::string_view version) {
    Disc d;   // PAL v2.00
    if (version != "ntsc") return d;
    d.layout = 0x141EA0; d.wheel_table = 0x15FAC0; d.hero = 0x13F350; d.bolts = 0x15ED98; d.ammo = 0x13D428; d.owned = 0x13D4C0;   // boot exe, byte-paired (tools/ntsc_check.py) and in the port's table
    d.price_l0 = 0x1C40B0; d.dialog_l0 = 0x1CA4C0;
    d.ticks_per_second = 60.0f;
    d.hud_tan_ratio = 0.775f;      // update_view_context.c:82-86: pal_mode ? 0.756 : 0.775; the NTSC-U disc runs the non-PAL branch
    d.vendor_pose_l0 = 0x1C8900; d.vendor_part_l0 = 0x1C8FF0; d.vendor_slot30_l0 = 0x1C9930;   // all three -0x300 (NTSC decomp vendor_menu.c; the port pairs them per level overlay)
    d.class_count = 0x15FF48; d.class_ids_l0 = 0x1CBAC0;
    d.info_table = 0x1863D0; d.prices_exe = 0x1DFFB0; d.fallback_text = 0x199968;
    d.vendor_info_l0 = 0x1C2108; d.defs_l0 = 0x179AC0;
    d.impure_ptr = 0x12F76C; d.hud_arena = 0x19A3E8;
    d.gs_cursor = 0x15EE74; d.gs_base = 0x15EE8C; d.gs_start = 0x15EE78;
    d.chan_records = 0x199B60; d.pause_menu = 0x1D5BF0; d.weapon_cells = 0x1CF120;
    d.help_owner = 0x15F5D4; d.help_message = 0x161288; d.ship_index = 0x13E056;
    d.msg_ship = 0x53E4; d.msg_vendor = 0x53E3;   // the NTSC-U decomp: update_moby_proximity_interaction.c:88, vendor.c:411
    d.clip_table = 0x160034; d.tint_block = 0x15F330; d.hurt_pool = 0x13E550; d.camera_pos = 0x187080; d.language = 0x15ED88;
    d.l15_camera = 0x167280; d.l01_camera = 0x167240; d.ship_request_l0 = 0x15F630; d.selector_l0 = 0x15F594;
    const std::uint32_t views[19] = {0x16CA40, 0x16CEC0, 0x16D040, 0x16CB40, 0x16CBC0, 0x16CE40, 0x16D1C0, 0x16CAC0, 0x16D240, 0x16CBC0,
                                     0x16CEC0, 0x16D440, 0x16CEC0, 0x16CD40, 0x16D140, 0x16D040, 0x16CE40, 0x16D340, 0x16D440};   // port kRac1NtscLevels, third column
    for (int i = 0; i < 19; ++i) d.view_context[i] = views[i];
    d.scene_ticks_per_second = 60; d.scene_ticks_per_chunk = 96;   // update_cutscene_playback.c:770: pal_mode ? 0x50 : 0x60 audio-chunk ticks (1.6 s either way)
    // The native blast / Circle effects: every address below is paired by bytes (ntsc_check.py: exe items; ntsc_check_overlay.py: level 0 and 15 data,
    // 9 to 221 sites each) and matches the NTSC-U decomp's rows; the level-15 image base is the PAL one minus 0x100 (the overlay's blob shifts by 0x200
    // where the addresses shift by 0x300; every palette copy matches).
    d.frame_scale = 0x15ED60; d.frame_scale_sq = 0x15ED64; d.frame_time = 0x15ED6C; d.frame_time_sq = 0x15ED70;
    d.zero_vec = 0x15F580; d.hero_moby = 0x1413D0; d.class_slot_by_id = 0x1B3AC0; d.class_id_by_slot = 0x1B3900;
    d.tracked = 0x1613C8; d.hit_list = 0x177F00; d.lights = 0x1802C0; d.coll_hit = 0x173E40;
    d.l15_image_base = 0x15EF40; d.l15_primary = 0x1E2660; d.l15_secondary = 0x1E2678; d.l15_template = 0x1E2610;
    d.l15_owner_life = 0x1601FC; d.l15_texture_word = 0x1B26AC; d.l15_smoke_ptr = 0x1B26DC; d.l15_glow_gate = 0x15F5D0;
    d.sounds = true;
    return d;
}

void disc_dump(openrac::Mod& mod) {
    for (const char* v : {"pal", "ntsc"}) {
        const Disc d = disc_for(v);
        char b[512];
        std::snprintf(b, sizeof b, "DISCTABLE %s: hero %X bolts %X ammo %X owned %X price_l0 %X dialog_l0 %X info_table %X prices_exe %X fallback %X vinfo_l0 %X defs_l0 %X",
                      v, d.hero, d.bolts, d.ammo, d.owned, d.price_l0, d.dialog_l0, d.info_table, d.prices_exe, d.fallback_text, d.vendor_info_l0, d.defs_l0);
        mod.info(b);
        std::snprintf(b, sizeof b, "DISCTABLE %s: impure %X arena %X gs %X/%X/%X chan %X pause %X cells %X help %X/%X ship_index %X msg ship %X vendor %X clip %X tint %X hurt %X cam %X lang %X",
                      v, d.impure_ptr, d.hud_arena, d.gs_cursor, d.gs_base, d.gs_start, d.chan_records, d.pause_menu, d.weapon_cells, d.help_owner, d.help_message,
                      d.ship_index, d.msg_ship, d.msg_vendor, d.clip_table, d.tint_block, d.hurt_pool, d.camera_pos, d.language);
        mod.info(b);
        std::snprintf(b, sizeof b, "DISCTABLE %s: l15_camera %X l01_camera %X ship_request %X selector %X ticks %.0f scene %d/%d tan %.3f vendor_tables %d native_fx %d sounds %d hud_icons %d view[0] %X view[18] %X",
                      v, d.l15_camera, d.l01_camera, d.ship_request_l0, d.selector_l0, d.ticks_per_second, d.scene_ticks_per_second, d.scene_ticks_per_chunk, d.hud_tan_ratio, d.vendor_tables, d.native_fx, d.sounds, d.hud_icons,
                      d.view_context[0], d.view_context[18]);
        mod.info(b);
    }
    for (const Row& r : kNames) {
        const bool on_ntsc = mod.version() == "ntsc";
        const char* here = on_ntsc ? r.ntsc : r.pal;
        std::string line = std::string("DISCTABLE sym ") + r.pal + " -> " + (r.ntsc ? r.ntsc : "UNKNOWN");
        if (here) line += mod.api().function(here) ? "  [resolves in this port]" : "  [NOT FOUND in this port]";
        mod.info(line);
    }
}


// ---- parity trace (developers, GC_PARITY) ----
namespace {
std::map<std::string, bool> g_resolved;
std::map<std::string, std::pair<int, int>> g_events;
}  // namespace

void parity_resolved(const char* name, bool resolved) { auto& r = g_resolved[name]; r = r || resolved; }
void parity_note(const char* name, bool ok) {
    if (dev_env("GC_PARITY") == nullptr) return;
    auto& e = g_events[name];
    (ok ? e.first : e.second)++;
}
void parity_tick(openrac::Mod& mod, int tick) {
    if (dev_env("GC_PARITY") == nullptr || (tick != 1200 && tick != 3000)) return;
    for (const auto& r : g_resolved) mod.info(std::string("PARITY resolve ") + r.first + (r.second ? " ok" : " NULL"));
    for (const auto& e : g_events) mod.info("PARITY event " + e.first + " ok=" + std::to_string(e.second.first) + " refused=" + std::to_string(e.second.second));
    mod.info(std::string("PARITY flag vendor_tables ") + (D.vendor_tables ? "on" : "off") + ", native_fx " + (D.native_fx ? "on" : "off") + ", sounds " + (D.sounds ? "on" : "off") + ", hud_icons " + (D.hud_icons ? "on" : "off"));
    mod.info("PARITY end " + std::to_string(tick));
}

}  // namespace gcmod
