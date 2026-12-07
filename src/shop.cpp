// Giant Clank mod: what the player has bought, and the vendor overlay where it is bought. MIT licensed.
//
// Prices come from the game's own vendor table (level-0 data, one 0x18-byte record per item id: +8 ammo price, +0xA the price of
// the same ammo from the PDA, the remote vendor). Rockets cost 80% of the Devastator's ammo, the cannon 80% of the R.Y.N.O.'s,
// in the PDA the same share of the game's PDA price. The Giant Clank ability costs the "price" setting.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>

#include "gcmod.hpp"
#include "hudgfx.hpp"
#include "hud_icons.hpp"
#include "ammo_view.hpp"

namespace gcmod {

Disc D;
Settings S;
Wallet W;
Input In;
bool g_circle_held = false;

namespace {

constexpr float kShare = 0.8f;
bool g_select_charge_after_purchase = false;
int g_select_charge_ticks = 0;   // how long the purchase's "select the charge row" request stays armed if the game's rebuild of the rows is late (the menu's update may pause for the purchase)
bool g_refresh_charge_preview = false;
int g_menu_quiet = 0;   // counts down from the last Vendor_MenuUpdate, longer than g_menu_ticks: the vendor's exit still shows its panels for a while, the hint waits for that too
int g_menu_ticks = 0;   // counts down from the last Vendor_MenuUpdate: a vendor menu is open while it is above 0
constexpr int kNameDonor = 0x15;   // the Morph-o-ray: no vendor sells it, so its name text is free while a vendor is open
constexpr int kIconDonor = 0x0B;   // the picture of the row (a donor's)
bool vendor_menu_open_impl(openrac::Mod& mod, bool* pda);
constexpr int kChargeNameDonor = 7;   // the Pilot's Helmet: no vendor sells it and its name text (14 characters) holds "Giant Clank" while a vendor is open

int g_message_ticks = 0;
char g_message[64] = {};
int g_last_slot = -2;

std::string state_path(openrac::Mod& mod) {
    const std::string dir = mod.data_dir();
    if (dir.empty()) return "";
    int slot = mod.save_slot_current();
    if (slot < 0) slot = 0;
    return dir + "/slot" + std::to_string(slot) + ".txt";
}

int price_field(openrac::Mod& mod, int item, int off) {
    const openrac::gaddr rec = mod.api().relocate_level_data(0, D.price_l0) + static_cast<openrac::gaddr>(item) * 0x18;
    return mod.memory().read<std::uint16_t>(rec + off);
}

// Playtest 8: fixed prices per piece of ammunition (the game's own ammunition prices grow with the level: over 23 000 bolts late in the game): 70 for a
// GC Blast, 30 for a GC Rocket, at the vendor and at the PDA.
// The PDA (the remote vendor) sells the same ammunition at twice the price (playtest 13).
int unit_price(openrac::Mod&, int item, bool pda) { return (item == kItemDevastator ? S.rocket_price : S.cannon_price) * (pda ? S.pda_markup : 1); }

void say(const char* text) {
    std::snprintf(g_message, sizeof g_message, "%s", text);
    g_message_ticks = static_cast<int>(D.ticks_per_second * 2.5f);
}

openrac_hud_text line(const char* text, float y, float scale = 0.8f) {
    openrac_hud_text t{};
    std::snprintf(t.text, sizeof t.text, "%s", text);
    t.x = 0.5f;
    t.y = y;
    t.scale = scale;
    t.rgba[0] = t.rgba[1] = t.rgba[2] = 128;
    t.rgba[3] = 255;
    t.flags = OPENRAC_HUD_SHADOW;
    return t;
}

}  // namespace

// The ammunition is the game's own counters (D.ammo[0] cannon, D.ammo[1] rockets): a pickup's add_ammo, a purchase and the shots all read and
// write them. The slot file keeps a mirror (owned, rockets, cannon) so a restart gets them back.
// g_mirror: the intended values (owned, rockets, cannon): the shots and the purchases set them, a pickup raises them, and the game's own zeroing
// of items 0 and 1 (it happens at a level load and at the transformation: its save has no such counters) is undone. g_filed: what the slot file holds.
int g_mirror[4] = {0, 0, 0, 0};   // owned, rockets, cannon, charges
int g_layout_slot = -1;           // the quick-select slot Giant Clank was placed in (the slot file keeps it: the card must not hold item 0x24, see card_scrub)

// The quick-select layout (8 item ids in the game's save). Item 0x24 in it would show as a Devastator duplicate in the stock game (findings 127).
int layout_find(openrac::Mod& mod) {
    for (int i = 0; i < 8; ++i)
        if (mod.memory().read<std::int32_t>(D.layout + static_cast<openrac::gaddr>(i) * 4) == kItemGiantClank) return i;
    return -1;
}
int g_filed[4] = {-1, -1, -1, -1};

int ammo_count(openrac::Mod& mod, int item) { return mod.memory().read<std::int32_t>(D.ammo + static_cast<openrac::gaddr>(item) * 4); }

void ammo_set(openrac::Mod& mod, int item, int value) {
    const int cap = item == kItemGiantClank ? S.max_charges : item == 1 ? S.max_rockets : S.max_cannon;
    mod.memory().write<std::int32_t>(D.ammo + static_cast<openrac::gaddr>(item) * 4, std::max(0, std::min(value, cap)));
}

void state_load(openrac::Mod& mod) {
    W = Wallet{};
    int owned = 0, rockets = 0, cannon = 0, charge = 0, layout_slot = -1;
    const std::string path = state_path(mod);
    if (!path.empty()) {
        std::ifstream in(path);
        if (in >> owned >> rockets >> cannon) {   // a file from before the charges has three numbers, one from before the layout slot four
            W.owned = owned != 0;
            if (!(in >> charge) && W.owned) charge = S.start_charges;
            if (!(in >> layout_slot)) layout_slot = -1;
        }
    }
    if (const char* go = gcmod::dev_env("GC_OWNED")) { W.owned = true; rockets = go[0] == '2' ? 40 : S.max_rockets; cannon = go[0] == '2' ? 10 : S.max_cannon; charge = S.max_charges; }   // test harness (GC_OWNED=2: 40 rockets, 10 cannon, below the caps so pickups collect)
    if (const char* gc = gcmod::dev_env("GC_DEBUG_CHARGES")) charge = std::atoi(gc);   // developers: the charges to start with
    ammo_set(mod, 1, rockets);
    ammo_set(mod, 0, cannon);
    ammo_set(mod, kItemGiantClank, W.owned ? charge : 0);
    g_mirror[0] = W.owned ? 1 : 0; g_mirror[1] = ammo_count(mod, 1); g_mirror[2] = ammo_count(mod, 0); g_mirror[3] = ammo_count(mod, kItemGiantClank);
    for (int i = 0; i < 4; ++i) g_filed[i] = g_mirror[i];
    // The card holds no item 0x24 (card_scrub): put Giant Clank back in the quick-select slot it was in, if that slot is still empty.
    g_layout_slot = -1;
    if (W.owned && layout_slot >= 0 && layout_slot < 8 && layout_find(mod) < 0) {
        const openrac::gaddr at = D.layout + static_cast<openrac::gaddr>(layout_slot) * 4;
        if (mod.memory().read<std::int32_t>(at) == 0) mod.memory().write<std::int32_t>(at, kItemGiantClank);
    }
    if (!W.owned) while (layout_find(mod) >= 0) mod.memory().write<std::int32_t>(D.layout + static_cast<openrac::gaddr>(layout_find(mod)) * 4, 0);
    g_layout_slot = layout_find(mod);
    g_last_slot = mod.save_slot_current();
    mod.info("save: slot " + std::to_string(g_last_slot) + " read: owned " + std::to_string(W.owned ? 1 : 0) + ", rockets " + std::to_string(g_mirror[1]) + ", cannon " + std::to_string(g_mirror[2]) + ", charges " + std::to_string(g_mirror[3]));
}

// Playtest 15 (findings 127): the slot file is the mod's half of the game's save. It is written only when the game writes its own save (state_commit,
// from the save hooks), so the two always describe the same moment: before, a purchase was filed at once while the game's memory card (bolts, wheel) kept
// the older state until the next game save, and a restart gave Giant Clank for free. state_save is what the purchases and shots call: it changes nothing on disk.
void state_save(openrac::Mod&) {}

CardScrub card_scrub(openrac::Mod& mod) {
    CardScrub held{mod.memory().read<std::uint8_t>(D.owned + kItemGiantClank), ammo_count(mod, kItemGiantClank), layout_find(mod)};
    for (int s; (s = layout_find(mod)) >= 0;) mod.memory().write<std::int32_t>(D.layout + static_cast<openrac::gaddr>(s) * 4, 0);   // an empty slot: the stock game shows item 0x24 as a Devastator
    mod.memory().write<std::uint8_t>(D.owned + kItemGiantClank, 0);
    mod.memory().write<std::int32_t>(D.ammo + static_cast<openrac::gaddr>(kItemGiantClank) * 4, 0);
    return held;
}

void card_unscrub(openrac::Mod& mod, const CardScrub& held) {
    mod.memory().write<std::uint8_t>(D.owned + kItemGiantClank, held.flag);
    mod.memory().write<std::int32_t>(D.ammo + static_cast<openrac::gaddr>(kItemGiantClank) * 4, held.charges);
    if (held.layout_slot >= 0) mod.memory().write<std::int32_t>(D.layout + static_cast<openrac::gaddr>(held.layout_slot) * 4, kItemGiantClank);
    g_layout_slot = held.layout_slot;
}

void state_commit(openrac::Mod& mod) {
    const std::string path = state_path(mod);
    if (path.empty()) return;
    std::ofstream out(path, std::ios::trunc);
    out << (W.owned ? 1 : 0) << ' ' << g_mirror[1] << ' ' << g_mirror[2] << ' ' << g_mirror[3] << ' ' << g_layout_slot << '\n';
    for (int i = 0; i < 4; ++i) g_filed[i] = g_mirror[i];
    mod.info("save: slot file written: owned " + std::to_string(W.owned ? 1 : 0) + ", rockets " + std::to_string(g_mirror[1]) + ", cannon " + std::to_string(g_mirror[2]) + ", charges " + std::to_string(g_mirror[3]));
}

// A new game (or challenge mode's start): nothing is bought, whatever an earlier game left in the slot's file (the file is replaced at the first save).
void state_reset(openrac::Mod& mod) {
    if (dev_env("GC_OWNED")) { state_load(mod); return; }   // test harness: the harness's own new game keeps what GC_OWNED gave
    W = Wallet{};
    ammo_set(mod, 1, 0);
    ammo_set(mod, 0, 0);
    ammo_set(mod, kItemGiantClank, 0);
    g_mirror[0] = g_mirror[1] = g_mirror[2] = g_mirror[3] = 0;
    g_layout_slot = -1;
    g_last_slot = mod.save_slot_current();
    mod.info("save: new game, nothing bought");
}

int charges(openrac::Mod& mod) { return ammo_count(mod, kItemGiantClank); }

bool spend_charge(openrac::Mod& mod) {
    if (S.infinite_ammo) return true;
    const int n = ammo_count(mod, kItemGiantClank);
    if (n < S.charge_cost) return false;
    ammo_set(mod, kItemGiantClank, n - S.charge_cost);
    g_mirror[3] = n - S.charge_cost;
    mod.info("charge spent: " + std::to_string(n) + " -> " + std::to_string(n - S.charge_cost));
    return true;
}

bool spend_rocket(openrac::Mod& mod) {
    if (S.infinite_ammo) return true;
    const int n = ammo_count(mod, 1);
    if (n <= 0) return false;
    ammo_set(mod, 1, n - 1);
    g_mirror[1] = n - 1;
    return true;
}

bool spend_cannon(openrac::Mod& mod) {
    if (S.infinite_ammo) return true;
    const int n = ammo_count(mod, 0);
    if (n <= 0) return false;
    ammo_set(mod, 0, n - 1);
    g_mirror[2] = n - 1;
    return true;
}

// ---- The vendor -----------------------------------------------------------------------------------------------------------------------
// Three rows of the game's own vendor menu, built from the game's own machinery (research/findings/14-vendor-design.md):
//   Giant Clank  item id 0x24 (kind 0, the ability: the game "sells" it, Item_Give catches it)           until it is bought
//   Rockets      item id 1    (kind 1, ammunition: the amount chooser, price, maximum, PDA price)       after it is bought
//   Cannon       item id 0    (kind 1, ammunition)
// Ids 0 and 1 have no item of their own in the game (no name, no price), so their tables are filled only while a vendor menu is open and put
// back when it closes; the game's ammunition counters of those two ids carry the mod's counts only while it is open (the mod keeps its own).
namespace {

struct Row {
    int id, kind;            // item id; 0 item, 1 ammunition
    int name_donor;          // an item nobody sells, whose message text is swapped for the row's name while a vendor is open
    int icon_donor;          // the item whose picture the row shows
    const char* name;
};
constexpr Row kRows[4] = {{kItemGiantClank, 0, 0x15, kIconDonor, "Giant Clank"}, {1, 1, 0x15, kItemDevastator, "GC Rockets"}, {0, 1, 0x16, kItemRyno, "GC Blast"},
                          {kItemGiantClank, 1, kChargeNameDonor, kIconDonor, "Giant Clank"}};   // row 3: the charges, item 0x24 again but as an ammunition row once he is bought
// The panel's preview entry of Giant Clank's row (0x1C8C00, floats 5,6,7 its rotation, 8,9,10 its offsets). The weapons' entries lay a gun on its side
// (-1.57, -3, 0); Giant Clank's mesh is a standing figure, so the pose is upright and facing the player (his FRONT: the green-eyed head) (measured, findings/101b:
// the donor's copy showed it lying sideways in the panel; here it is upright and clear of the name and the price). playtest 4: the -3.0 yaw showed his back;
// +0.1416 (= -3.0 + pi) shows his face, centred. The two ammunition rows (findings 107) take the same entry, so the three read alike in the panel.
constexpr float kPanelRot[3] = {0.0f, 0.1416f, 0.0f}, kPanelPos[3] = {-4.6f, -2.15f, 0.1f};
constexpr bool kAmmoRowsWanted = true;   // listed only where the level's vendor has an ammunition row of its own to borrow the picture, model and message from (pick_donor)   // the ammunition rows, listed only where the level can show them (see ammo_rows_ok)

// The vendor shows a floating model for every row it lists, through select_world_object_resource_tables, which accepts only the classes the level
// has in its class list (a miss reads past the table and crashes), and draws a row's picture from an icon id (frame 2 for ammunition: the game's
// placeholder chicken when the icon is missing). So the ammunition rows exist only where the donors' classes are in the level and their icons
// have a third frame (research/findings/18).
// The level's class list (class_resource_count D_00160048, class_resource_ids D_001CBE40). NOT PROVEN: at vendor open the ids read as zeros both
// raw and relocated, and the count reads 240 raw and a non-count relocated (research/findings/90 section 5). So this reports no class resident
// until the game's own residency table is located; the loader walks the same list and reads past it on a miss (loaders.c:1865).
bool class_resident(openrac::Mod& mod, std::int32_t cls) {
    const auto mem = mod.memory();
    const std::int32_t count = mem.read<std::int32_t>(D.class_count);
    const openrac::gaddr ids = mod.api().relocate_level_data(0, D.class_ids_l0);
    for (int i = 0; i < count && i < 24; ++i) if (mem.read<std::int32_t>(ids + i * 4) == cls) return true;
    return false;
}

std::uint8_t g_saved36_1[0x30] = {}, g_saved36_2[0x40] = {};
bool g_placed = false;
int g_donor_ammo2 = -1;   // a second, different ammunition row for the cannon (so the two new rows show two pictures)
int g_donor_ammo = -1;   // an ammunition row (kind 1) the game lists itself: its picture (frame 2), model and message are what the new ammunition rows may use
int g_donor = -1;   // an item the vendor of THIS level lists: its info record (picture) and model class are filled and loaded, so the new rows borrow them

// Picks the donor from the rows the game just built: the first whose picture has its frames (ammunition rows show frame 2) and whose model is loaded.
void pick_donor(openrac::Mod& mod) {
    g_donor = -1;
    g_donor_ammo = -1;
    g_donor_ammo2 = -1;
    int icon_a = 0;
    const auto mem = mod.memory();
    const openrac::gaddr item_info = mod.relocate(D.info_table);
    const openrac::gaddr dlg = mod.api().relocate_level_data(0, D.dialog_l0);
    const openrac::gaddr defs = mod.api().relocate_level_data(0, D.defs_l0);
    auto get_icon_frame = mod.function<std::int32_t (*)(std::int32_t, std::int32_t)>(gcmod::fname("func_00200198"));
    const std::int32_t count = mem.read<std::int32_t>(dlg + 0x210);
    for (int i = 0; i < count && i < 16; ++i) {
        const std::int32_t item = mem.read<std::int32_t>(dlg + 0xD0 + i * 0x14);
        const std::int32_t kind = mem.read<std::int32_t>(dlg + 0xD0 + i * 0x14 + 4);
        if (item < 2 || item > 35) continue;
        const std::int32_t icon = mem.read<std::uint16_t>(item_info + item * 0x4C + 0x38);
        const std::int32_t cls = mem.read<std::int32_t>(defs + item * 0x4C + 0x10);
        const bool res = class_resident(mod, cls);
        const std::int32_t fr2 = get_icon_frame ? get_icon_frame(icon, 2) : 0;
        if (dev_env("GC_DEBUG_VLOG")) mod.info("donor candidate item " + std::to_string(item) + ": icon " + std::to_string(icon) + " frame2 " + std::to_string(fr2) + ", class " + std::to_string(cls) + (res ? " resident" : " not resident"));
        if (icon != 0 && kind == 0 && g_donor < 0) g_donor = item;   // the game lists this row itself, so its picture and model are fine in this menu
        if (icon != 0 && kind == 1 && g_donor_ammo < 0) { g_donor_ammo = item; icon_a = icon; }
        else if (icon != 0 && kind == 1 && g_donor_ammo2 < 0 && icon != icon_a) g_donor_ammo2 = item;
    }
    if (g_donor < 0) g_donor = g_donor_ammo;                    // a vendor that lists only ammunition: the ability borrows an ammunition row's record
    if (g_donor_ammo2 < 0) g_donor_ammo2 = g_donor_ammo;        // only one kind of ammunition listed: both new rows share it
    if (dev_env("GC_DEBUG_VLOG")) mod.info("donor: " + std::to_string(g_donor));
}

bool ammo_rows_ok(openrac::Mod&) { return kAmmoRowsWanted && g_donor_ammo >= 0; }

// VENDORFIX begin
// The level's HUD table has `key` with frame `sub` (GetIconFrame returns 0 for a missing key, a short one and a flagged frame).
bool icon_valid(openrac::Mod& mod, std::int32_t key, std::int32_t sub) {
    static auto get_icon_frame = mod.function<std::int32_t (*)(std::int32_t, std::int32_t)>(gcmod::fname("func_00200198"));
    return get_icon_frame && get_icon_frame(key, sub) != 0;
}

// The carousel draws a row's tile from item_info_table[item].iconId, +0x38 of the info record (vendor.c 178-220): frame 2 for an ammunition row (kind 1),
// frame 0 for the ability (kind 0). A row's tile is the key 0xEA60 + its item: our injected Giant Clank face (hud_icons.cpp) for the ability (item 0x24)
// and both ammunition rows (ids 1 and 0), when the level's HUD has the key with frame 2. -1: nothing is written, and the row keeps what it copied.
std::int32_t theme_picture(openrac::Mod& mod, int row) {
    const std::int32_t key = 0xEA60 + kRows[row].id;
    return icon_valid(mod, key, 2) ? key : -1;
}

// The model of an ammunition row: the Devastator's (rockets) or the R.Y.N.O.'s (cannon) when that class is loaded in this level, else the donor's.
int row_model(openrac::Mod& mod, int row, int donor) {
    const openrac::gaddr defs = mod.api().relocate_level_data(0, D.defs_l0);
    const int theme = row == 1 ? kItemDevastator : kItemRyno;
    return class_resident(mod, mod.memory().read<std::int32_t>(defs + theme * 0x4C + 0x10)) ? theme : donor;
}

// VENDORFIX end

// Playtest 7: the rockets row's pose turned to the right and the ammunition poses slightly larger (dev knob GC_DEBUG_PVAMMO=yaw,scale,dz).
// Playtest 8: the buy row's Giant Clank a bit larger (`buy_scale`); the rockets row larger and turned further to the right (yaw 0.45 -> 0.85, scale 1.1 -> 1.3); the
// Blast row as it was but moved to the right (`blast_dx`, in the mesh's units) because his head was inside the name text.
struct AmmoPoseTune { float yaw = 0.85f, scale = 1.25f, dz = 0.3f, buy_scale = 1.2f, buy_dz = -0.3f, blast_dx = 0.0f, blast_dy = 1.8f; };
AmmoPoseTune& ammo_pose_tune() {
    static AmmoPoseTune t = [] {
        AmmoPoseTune v;
        if (const char* e = dev_env("GC_DEBUG_PVAMMO")) std::sscanf(e, "%f,%f,%f", &v.yaw, &v.scale, &v.dz);
        if (const char* e = dev_env("GC_DEBUG_PVBUY")) std::sscanf(e, "%f,%f", &v.buy_scale, &v.buy_dz);
        if (const char* e = dev_env("GC_DEBUG_PVBLAST")) std::sscanf(e, "%f,%f", &v.blast_dx, &v.blast_dy);
        return v;
    }();
    return t;
}

struct Saved {              // what the game had in the fields the rows borrow, from the moment the menu opens
    bool open = false;
    std::uint8_t info[2][0x4C] = {};
    std::uint8_t defs[2][0x4C] = {};
    std::uint8_t price0[2][0x18] = {};
    std::uint8_t price_exe[2][0x18] = {};
    std::uint8_t vinfo[2][0x14] = {};
    std::uint8_t slot1[2][0x30] = {}, slot2[2][0x40] = {};
    bool ammo_set = false;   // the ammunition rows were set up this time
} g_saved;

// The ability's records (item 0x24: the info record, then the definition), copied from the donor each tick the menu is open; put back when it closes.
std::uint8_t g_ability_rec[2][0x4C] = {};
bool g_ability_saved = false;

// The ammunition ids 0 and 1 are listed by the game's own build (every id with item_available set and a non-zero h8 price, as a selected row).
// Their flag and price record are set once per visit, before the list is built (vendor_list_ammo_begin), and put back when the menu closes: the
// game rebuilds the list after each purchase while the menu is open, so they must stay set until then.
bool g_list_set = false;
std::uint8_t g_list_flag[2] = {};         // item_available[id] before the visit, by id (0 cannon, 1 rockets)
std::uint8_t g_list_price[2][0x18] = {};  // the price record of that id before the visit
std::uint8_t g_list_vinfo[2][0x14] = {};  // the sound record before the list copies its donor

// The charge row (item 0x24 listed as an ammunition row while a vendor is open once he is bought): what the visit changes, put back at its end.
struct ChargeSaved {
    bool set = false;
    std::uint8_t flag = 0, price0[0x18] = {}, pe[0x18] = {}, vinfo[0x14] = {};
} g_charge;

struct NameSwap {
    openrac::gaddr text = 0;
    std::string original, ours;
    bool active = false;
} g_names[4];

void copy_bytes(const openrac::Memory& mem, openrac::gaddr dst, openrac::gaddr src, int n) {
    for (int i = 0; i < n; i += 4) mem.write<std::uint32_t>(dst + i, mem.read<std::uint32_t>(src + i));
}
void save_bytes(const openrac::Memory& mem, openrac::gaddr src, std::uint8_t* out, int n) { for (int i = 0; i < n; ++i) out[i] = mem.read<std::uint8_t>(src + i); }
void put_bytes(const openrac::Memory& mem, openrac::gaddr dst, const std::uint8_t* in, int n) { for (int i = 0; i < n; ++i) mem.write<std::uint8_t>(dst + i, in[i]); }

openrac::gaddr find_help_text(openrac::Mod& mod, std::int32_t id) {
    const auto mem = mod.memory();
    for (std::uint32_t a = 0x800000; a < 0x1F00000; a += 4) {   // {text, id, -1, 0}: the id is the second word
        if (mem.read<std::int32_t>(a) != id || mem.read<std::int32_t>(a + 4) != -1 || mem.read<std::int32_t>(a + 8) != 0) continue;
        const std::uint32_t ptr = mem.read<std::uint32_t>(a - 4);
        if (ptr >= 0x100000 && ptr < 0x1F00000) return ptr;
    }
    return 0;
}

// ---- The vendor's ticker sentence (findings 129) --------------------------------------------------------------------------------------------
// Moving the cursor over a row runs d_status(d_helptext(vendor_item_info[item] +0x10)): the item's own sentence scrolls by ("R.Y.N.O!  DESTROYS
// EVERYTHING ..."). The rows of the mod would show their donors' (item 0x24's record is empty), so their records get a mod id here and the game's
// own msg_string is asked for it: the hook below puts the sentence into the text of a generic ad's slot (20326, the longest) for that one request and
// puts the ad back at the next request of any other id (the ticker copies the text at once).
constexpr std::int32_t kTickerBase = 0x7E000000;
constexpr std::int32_t kCarrierMsg = 20326;
const char* const kTickerText[3] = {
    "GIANT CLANK!  TURN YOUR LITTLE BUDDY INTO A WALKING FORTRESS.  SIDE EFFECTS INCLUDE STOMPING, SMASHING, AND A DISTINCT LACK OF TINY SPACES.",
    "GC ROCKETS!  TWO HOMING ROCKETS FROM HIS ARM PODS, EVERY VOLLEY.  THEY'LL FIND THE BAD GUYS EVEN IF YOU DON'T.",
    "GC BLAST!  CHARGE UP ONE ENORMOUS CANNON BLAST AND VAPORIZE EVERYTHING IN YOUR WAY.  ALLOW A MOMENT TO COOL DOWN."};
std::int32_t g_help_orig[40];
bool g_help_orig_set[40] = {};
struct TickerCarrier { openrac::gaddr text = 0; std::uint32_t loads = ~0u; std::string original, ours; } g_carrier;

bool ticker_id(std::int32_t id) { return id >= kTickerBase + 1 && id <= kTickerBase + 3; }

void ticker_set(openrac::Mod& mod, int item, int which) {   // which 0 Giant Clank, 1 rockets, 2 blast
    const openrac::gaddr a = mod.api().relocate_level_data(0, D.vendor_info_l0) + item * 0x14 + 0x10;
    const std::int32_t cur = mod.memory().read<std::int32_t>(a);
    if (!ticker_id(cur)) { g_help_orig[item] = cur; g_help_orig_set[item] = true; }
    mod.memory().write<std::int32_t>(a, kTickerBase + 1 + which);
}

void ticker_unset(openrac::Mod& mod, int item) {
    const openrac::gaddr a = mod.api().relocate_level_data(0, D.vendor_info_l0) + item * 0x14 + 0x10;
    if (ticker_id(mod.memory().read<std::int32_t>(a)) && g_help_orig_set[item]) mod.memory().write<std::int32_t>(a, g_help_orig[item]);
}

}  // namespace

void ticker_restore(openrac::Mod& mod) {
    if (g_carrier.ours.empty()) return;
    const auto mem = mod.memory();
    bool ours_still = true;   // the level may have been unloaded meanwhile: only put back what is still ours
    for (std::size_t i = 0; i < g_carrier.ours.size(); ++i) if (mem.read<char>(g_carrier.text + static_cast<openrac::gaddr>(i)) != g_carrier.ours[i]) ours_still = false;
    if (ours_still) for (std::size_t i = 0; i < g_carrier.original.size(); ++i) mem.write<char>(g_carrier.text + static_cast<openrac::gaddr>(i), g_carrier.original[i]);
    g_carrier.ours.clear();
}

namespace {
// Puts `text` into the carrier ad's slot for the one request in flight (ticker_restore puts the ad back at the next request of any other id); the id to ask is the ad's.
std::int32_t carrier_put(openrac::Mod& mod, std::string ours) {
    const auto mem = mod.memory();
    const std::uint32_t loads = mod.play_status().loads;
    if (!g_carrier.text || g_carrier.loads != loads) { g_carrier.text = find_help_text(mod, kCarrierMsg); g_carrier.loads = loads; }
    if (!g_carrier.text) return kCarrierMsg;   // no slot to write into: the ad itself
    g_carrier.original.clear();
    for (int i = 0; i < 400; ++i) { const char c = mem.read<char>(g_carrier.text + i); g_carrier.original.push_back(c); if (!c) break; }
    if (ours.size() + 1 > g_carrier.original.size()) ours.resize(g_carrier.original.size() - 1);
    for (std::size_t i = 0; i < ours.size(); ++i) mem.write<char>(g_carrier.text + static_cast<openrac::gaddr>(i), ours[i]);
    mem.write<char>(g_carrier.text + static_cast<openrac::gaddr>(ours.size()), 0);
    g_carrier.ours = ours;
    return kCarrierMsg;
}

// The crate pickup's message ("Got %d <weapon> ammo"): the game's own text of the donor ammunition (the R.Y.N.O.'s for the blast, the Devastator's for the rockets),
// only the weapon's name (between the game's colour codes 0x0C and 0x08) is ours, the same swap the vendor rows' names get. Never the fallback text.
std::int32_t pickup_text(openrac::Mod& mod, std::int32_t id) {
    const int item = (id - kPickupMsgBase) / 2, one = (id - kPickupMsgBase) % 2;
    const auto mem = mod.memory();
    const openrac::gaddr defs = mod.api().relocate_level_data(0, D.defs_l0);
    const std::int32_t donor_msg = mem.read<std::int16_t>(defs + (item == 0 ? kItemRyno : kItemDevastator) * 0x4C + (one ? 0x36 : 0x34));
    const openrac::gaddr text = find_help_text(mod, donor_msg);
    if (!text) return donor_msg;
    std::string t;
    for (int i = 0; i < 120; ++i) { const char c = mem.read<char>(text + i); if (!c) break; t.push_back(c); }
    const std::size_t a = t.find(''), b = t.find('', a == std::string::npos ? 0 : a);
    if (a != std::string::npos && b != std::string::npos) t = t.substr(0, a + 1) + kRows[item == 0 ? 2 : 1].name + t.substr(b);
    if (dev_env("GC_DEBUG_VLOG")) mod.info("pickup text item " + std::to_string(item) + (one ? " one" : " many") + ": donor message " + std::to_string(donor_msg) + " -> " + t);
    return carrier_put(mod, t);
}
}  // namespace

std::int32_t ticker_before(openrac::Mod& mod, std::int32_t id) {   // the id the game's own msg_string is asked for
    ticker_restore(mod);
    if (dev_env("GC_DEBUG_VLOG") && id >= 21400 && id <= 21505) mod.info("msg_string asked for " + std::to_string(id));   // developers: the game's weapon / pickup messages
    if (id >= kPickupMsgBase && id < kPickupMsgBase + 4) return pickup_text(mod, id);
    if (!ticker_id(id)) return id;
    if (dev_env("GC_DEBUG_VLOG")) mod.info("ticker: sentence " + std::to_string(id - kTickerBase));
    return carrier_put(mod, kTickerText[id - kTickerBase - 1]);
}

namespace {
void name_swap(openrac::Mod& mod, int r, bool on) {
    NameSwap& n = g_names[r];
    const auto mem = mod.memory();
    if (on && !n.active) {
        const openrac::gaddr defs = mod.api().relocate_level_data(0, D.defs_l0);
        const std::int32_t msg = mem.read<std::int32_t>(defs + kRows[r].name_donor * 0x4C);
        const openrac::gaddr text = find_help_text(mod, msg);
        if (dev_env("GC_DEBUG_VLOG")) mod.info("vendor name " + std::string(kRows[r].name) + ": donor " + std::to_string(kRows[r].name_donor) + " message " + std::to_string(msg) + " text at " + std::to_string(text));
        if (!text) return;
        n.original.clear();
        for (int i = 0; i < 40; ++i) { const char c = mem.read<char>(text + i); n.original.push_back(c); if (!c) break; }
        n.ours = kRows[r].name;
        if (n.ours.size() + 1 > n.original.size()) n.ours.resize(n.original.size() - 1);   // it must fit in what was there
        for (std::size_t i = 0; i < n.ours.size(); ++i) mem.write<char>(text + static_cast<openrac::gaddr>(i), n.ours[i]);
        mem.write<char>(text + static_cast<openrac::gaddr>(n.ours.size()), 0);
        n.text = text;
        n.active = true;
    } else if (!on && n.active) {
        bool ours_still = true;   // the level may have been unloaded meanwhile: only restore what is still ours
        for (std::size_t i = 0; i < n.ours.size(); ++i) if (mem.read<char>(n.text + static_cast<openrac::gaddr>(i)) != n.ours[i]) ours_still = false;
        if (ours_still) for (std::size_t i = 0; i < n.original.size(); ++i) mem.write<char>(n.text + static_cast<openrac::gaddr>(i), n.original[i]);
        n.active = false;
    }
}

// The prices of the two ammunition rows: 80% of the Devastator's (rockets) and the R.Y.N.O.'s (cannon), the game's own PDA ratio kept.
void ammo_prices(openrac::Mod& mod, int row, int& h8, int& ha, int& he) {
    if (row == 3) { h8 = S.charge_price; ha = S.charge_price * S.pda_markup; he = S.max_charges; return; }
    const int item = row == 1 ? kItemDevastator : kItemRyno;
    h8 = unit_price(mod, item, false);
    ha = unit_price(mod, item, true);
    he = row == 1 ? S.max_rockets : S.max_cannon;
}

// One ammunition row's records, written once per visit (on the first tick the menu is open): its picture, model and placement are the donor's, its
// name the swapped message, and its prices the ammunition prices. The game's list copies them at the build; these are what it then shows.
void ammo_row_set_up(openrac::Mod& mod, int row) {
    const auto mem = mod.memory();
    const openrac::gaddr item_info = mod.relocate(D.info_table);
    const openrac::gaddr defs = mod.api().relocate_level_data(0, D.defs_l0);
    const openrac::gaddr price0 = mod.api().relocate_level_data(0, D.price_l0);
    const Row& R = kRows[row];
    const int donor = row == 1 ? g_donor_ammo : g_donor_ammo2;
    const openrac::gaddr info = item_info + R.id * 0x4C, dinfo = item_info + donor * 0x4C;
    copy_bytes(mem, info, dinfo, 0x4C);                                                          // the donor's whole record (picture, model class...)
    mem.write<std::int32_t>(info + 0x00, mem.read<std::int32_t>(defs + R.name_donor * 0x4C));   // the name: the donor's message, its text swapped
    // VENDORFIX begin: the model is the weapon's own when the level has its class (row_model), else the donor's
    // findings 107: the record and placement of Giant Clank's own row (the donor g_donor, as vendor_menu_fields copies it for him), so the three rows
    // share one scale and place; the weapon's own record gave a figure about half the size.
    const int model = g_donor >= 0 ? g_donor : row_model(mod, row, donor);
    copy_bytes(mem, defs + R.id * 0x4C, defs + model * 0x4C, 0x4C);                              // the model's whole definition (model class, scale, placement numbers: zeros assert in the model's matrix)
    mem.write<std::int32_t>(defs + R.id * 0x4C + 0x00, mem.read<std::int32_t>(defs + R.name_donor * 0x4C));   // its name: the swapped message
    {   // the picture (+0x38 of the info record, the carousel's tile): our key for the row's item when the level's HUD has it, else the donor's as copied
        const std::int32_t picture = theme_picture(mod, row);
        if (picture >= 0) mem.write<std::uint16_t>(info + 0x38, static_cast<std::uint16_t>(picture));
        if (dev_env("GC_DEBUG_ROWS") != nullptr) mod.info("ROWS set-up row " + std::to_string(row) + " id " + std::to_string(R.id) + " picture " + std::to_string(picture) + " info+0x38 now " + std::to_string(mem.read<std::uint16_t>(info + 0x38)));
    }
    {   // placement: the model's, and no second moby (ids 0 and 1 carry a class the level may not have)
        const openrac::gaddr s1 = mod.api().relocate_level_data(0, D.vendor_pose_l0), s2 = mod.api().relocate_level_data(0, D.vendor_part_l0);
        copy_bytes(mem, s1 + R.id * 0x30, s1 + model * 0x30, 0x30);
        copy_bytes(mem, s2 + R.id * 0x40, s2 + model * 0x40, 0x40);   // the model's second-moby record too: it belongs to the model
    }
    // VENDORFIX end
    int h8, ha, he;
    ammo_prices(mod, row, h8, ha, he);
    const openrac::gaddr p0 = price0 + R.id * 0x18, pe = mod.relocate(D.prices_exe) + R.id * 0x18;
    mem.write<std::uint16_t>(p0 + 0x8, static_cast<std::uint16_t>(h8));
    mem.write<std::uint16_t>(p0 + 0xA, static_cast<std::uint16_t>(ha));
    mem.write<std::uint16_t>(p0 + 0xE, static_cast<std::uint16_t>(he));
    mem.write<std::uint16_t>(pe + 0x8, static_cast<std::uint16_t>(h8));
    mem.write<std::uint16_t>(pe + 0xA, static_cast<std::uint16_t>(ha));
}

// While a vendor menu is open: the borrowed fields hold the rows' data. On the first tick the originals are kept, on the first tick after it they go back.
void vendor_menu_fields(openrac::Mod& mod, bool open) {
    const auto mem = mod.memory();
    const openrac::gaddr item_info = mod.relocate(D.info_table);
    const openrac::gaddr defs = mod.api().relocate_level_data(0, D.defs_l0);
    const openrac::gaddr price0 = mod.api().relocate_level_data(0, D.price_l0);
    const openrac::gaddr vi = mod.api().relocate_level_data(0, D.vendor_info_l0);
    {   // The records saved at an earlier visit belong to the level of that visit: after a load they would be written over the new level's
        // tables (findings 117: the disc's copy of item 36 put back over the port's, so the wheel showed the Devastator's icon and hand).
        static std::uint32_t g_visit_loads = 0;
        const std::uint32_t now = mod.play_status().loads;
        if (now != g_visit_loads) {
            g_visit_loads = now;
            g_ability_saved = false;
            g_placed = false;
            g_saved.open = false;
        }
    }
    if (!open && g_ability_saved) {   // the menu is closed: the ability's records go back as the game had them
        put_bytes(mem, item_info + kItemGiantClank * 0x4C, g_ability_rec[0], 0x4C);
        put_bytes(mem, defs + kItemGiantClank * 0x4C, g_ability_rec[1], 0x4C);
        g_ability_saved = false;
        ticker_unset(mod, kItemGiantClank);
    }
    if (open && dev_env("GC_DEBUG_VLOG")) {
        static int once = 0;
        if (once++ == 40) for (int id : {10, 11, 16, 23, 36}) {
            const openrac::gaddr i4 = item_info + id * 0x4C;
            mod.info("info[" + std::to_string(id) + "] text " + std::to_string(mem.read<std::int32_t>(i4)) + " +0x10 " + std::to_string(mem.read<std::int32_t>(i4 + 0x10)) + " icon " + std::to_string(mem.read<std::uint16_t>(i4 + 0x38)) +
                     " | defs text " + std::to_string(mem.read<std::int32_t>(defs + id * 0x4C)) + " cls " + std::to_string(mem.read<std::int32_t>(defs + id * 0x4C + 0x10)));
        }
    }
    if (open && dev_env("GC_DEBUG_NAMELEN")) {   // developers (charge row): the length of every item's name text, to pick a name donor that fits "Giant Clank"
        static bool done = false;
        if (!done) {
            done = true;
            for (int id = 2; id <= 35; ++id) {
                const std::int32_t msg = mem.read<std::int32_t>(defs + id * 0x4C);
                const openrac::gaddr t = find_help_text(mod, msg);
                std::string txt;
                for (int i = 0; t && i < 40; ++i) { const char c = mem.read<char>(t + i); if (!c) break; txt.push_back(c); }
                mod.info("NAMELEN id " + std::to_string(id) + " msg " + std::to_string(msg) + " len " + std::to_string(txt.size()) + " '" + txt + "'");
            }
        }
    }
    // The ammunition branch lists the ammunition rows, which exist only once the ability is bought (vendor_add_row). Before that the ability's own
    // branch runs: its name swap is the ability's (the ammunition rows share the name message 0x15 and would show "GC Rockets" on the ability).
    open = open && (!W.owned || g_list_set);
    const bool ammo_now = open && g_list_set;
    if (!ammo_now && !g_saved.open) {   // only the ability's row: its look, no borrowed ammunition ids
        if (open) {
            const openrac::gaddr info36 = item_info + kItemGiantClank * 0x4C, dinfo = item_info + (g_donor >= 0 ? g_donor : kRows[0].icon_donor) * 0x4C;
            const int vb = dev_env("GC_DEBUG_VB") ? std::atoi(dev_env("GC_DEBUG_VB")) : 0;   // developers: switch parts of the row's set-up off to find a crash
            if (!g_ability_saved) {
                save_bytes(mem, item_info + kItemGiantClank * 0x4C, g_ability_rec[0], 0x4C);
                save_bytes(mem, defs + kItemGiantClank * 0x4C, g_ability_rec[1], 0x4C);
                g_ability_saved = true;
            }
            if (!(vb & 1)) copy_bytes(mem, info36, dinfo, 0x4C);
            const std::int32_t m36 = mem.read<std::int32_t>(defs + kRows[0].name_donor * 0x4C);
            if (!(vb & 1)) mem.write<std::int32_t>(info36 + 0x00, m36);
            mem.write<std::int32_t>(defs + kItemGiantClank * 0x4C + 0x00, m36);
            if (g_donor >= 0 && !(vb & 2)) { copy_bytes(mem, defs + kItemGiantClank * 0x4C, defs + g_donor * 0x4C, 0x4C); mem.write<std::int32_t>(defs + kItemGiantClank * 0x4C + 0x00, m36); }   // the floating model: the donor's whole record (its class is loaded in this menu; scale and the rest are what the model's matrix needs)
            if (g_donor >= 0 && !(vb & 4)) {   // where and how the floating model stands: the donor's placement (an empty record asserts when the model's matrix is built), no second moby
                const openrac::gaddr s1 = mod.api().relocate_level_data(0, D.vendor_pose_l0), s2 = mod.api().relocate_level_data(0, D.vendor_part_l0);
                if (!g_placed) {
                    save_bytes(mem, s1 + kItemGiantClank * 0x30, g_saved36_1, 0x30);
                    save_bytes(mem, s2 + kItemGiantClank * 0x40, g_saved36_2, 0x40);
                    g_placed = true;
                }
                copy_bytes(mem, s1 + kItemGiantClank * 0x30, s1 + g_donor * 0x30, 0x30);
                copy_bytes(mem, s2 + kItemGiantClank * 0x40, s2 + g_donor * 0x40, 0x40);
                {   // The panel's preview (P+0x100) stands by this entry (kPanelRot, kPanelPos): see there.
                    for (int i = 0; i < 3; ++i) {
                        mem.write<float>(s1 + kItemGiantClank * 0x30 + 0x14 + i * 4, kPanelRot[i]);
                        mem.write<float>(s1 + kItemGiantClank * 0x30 + 0x20 + i * 4, kPanelPos[i]);
                    }
                }
                if (const char* e = dev_env("GC_DEBUG_PVROT")) {   // developers: floats 5,6,7 of the item's 0x1C8C00 entry (the weapons' pose: -1.57, -3, 0)
                    float r3[3] = {0.0f, 0.0f, 0.0f};
                    std::sscanf(e, "%f,%f,%f", &r3[0], &r3[1], &r3[2]);
                    for (int i = 0; i < 3; ++i) mem.write<float>(s1 + kItemGiantClank * 0x30 + 0x14 + i * 4, r3[i]);
                }
                if (const char* e = dev_env("GC_DEBUG_PVPOS")) {   // developers: floats 8,9,10 (the entry's offsets)
                    float p3[3] = {0.0f, 0.0f, 0.0f};
                    std::sscanf(e, "%f,%f,%f", &p3[0], &p3[1], &p3[2]);
                    for (int i = 0; i < 3; ++i) mem.write<float>(s1 + kItemGiantClank * 0x30 + 0x20 + i * 4, p3[i]);
                }
            }
            if (const std::int32_t picture = theme_picture(mod, 0); picture >= 0) mem.write<std::uint16_t>(info36 + 0x38, static_cast<std::uint16_t>(picture));   // the carousel's tile: our Giant Clank face
            name_swap(mod, 0, true);
            ticker_set(mod, kItemGiantClank, 0);
        } else {
            name_swap(mod, 0, false);
            ticker_unset(mod, kItemGiantClank);
            if (g_placed) {
                const openrac::gaddr s1 = mod.api().relocate_level_data(0, D.vendor_pose_l0), s2 = mod.api().relocate_level_data(0, D.vendor_part_l0);
                put_bytes(mem, s1 + kItemGiantClank * 0x30, g_saved36_1, 0x30);
                put_bytes(mem, s2 + kItemGiantClank * 0x40, g_saved36_2, 0x40);
                g_placed = false;
            }
        }
        return;
    }
    if (open && !g_saved.open) {
        for (int k = 0; k < 2; ++k) {
            save_bytes(mem, item_info + k * 0x4C, g_saved.info[k], 0x4C);
            save_bytes(mem, defs + k * 0x4C, g_saved.defs[k], 0x4C);
            save_bytes(mem, price0 + k * 0x18, g_saved.price0[k], 0x18);
            save_bytes(mem, mod.relocate(D.prices_exe) + k * 0x18, g_saved.price_exe[k], 0x18);
            save_bytes(mem, vi + k * 0x14, g_saved.vinfo[k], 0x14);
            save_bytes(mem, mod.api().relocate_level_data(0, D.vendor_pose_l0) + k * 0x30, g_saved.slot1[k], 0x30);
            save_bytes(mem, mod.api().relocate_level_data(0, D.vendor_part_l0) + k * 0x40, g_saved.slot2[k], 0x40);
        }
        g_saved.open = true;
        for (int row = 1; row <= 2; ++row) ammo_row_set_up(mod, row);   // once per visit: the rows' records
    }
    if (open) {
        ticker_set(mod, 1, 1); ticker_set(mod, 0, 2); ticker_set(mod, kItemGiantClank, 0);   // the rows' sentences, every tick the menu is open (the game's own list rebuilds leave the table alone, a tick outside the menu unsets item 0x24's)
        // the ability's row: the picture of the Devastator's family and the name of its donor
        const openrac::gaddr info36 = item_info + kItemGiantClank * 0x4C, dinfo = item_info + (g_donor >= 0 ? g_donor : kRows[0].icon_donor) * 0x4C;
        if (!g_ability_saved) {   // the ability's records as the game had them: they go back when the menu closes
            save_bytes(mem, item_info + kItemGiantClank * 0x4C, g_ability_rec[0], 0x4C);
            save_bytes(mem, defs + kItemGiantClank * 0x4C, g_ability_rec[1], 0x4C);
            g_ability_saved = true;
        }
        copy_bytes(mem, info36, dinfo, 0x4C);
        const std::int32_t m36 = mem.read<std::int32_t>(defs + kRows[3].name_donor * 0x4C);   // the charge row's name: its own donor's message (the ammunition rows' 0x15 is theirs)
        mem.write<std::int32_t>(info36 + 0x00, m36);
        if (g_donor >= 0) {   // the floating model and its place: as the ability's own row has them
            copy_bytes(mem, defs + kItemGiantClank * 0x4C, defs + g_donor * 0x4C, 0x4C);
            const openrac::gaddr s1 = mod.api().relocate_level_data(0, D.vendor_pose_l0), s2 = mod.api().relocate_level_data(0, D.vendor_part_l0);
            if (!g_placed) {
                save_bytes(mem, s1 + kItemGiantClank * 0x30, g_saved36_1, 0x30);
                save_bytes(mem, s2 + kItemGiantClank * 0x40, g_saved36_2, 0x40);
                g_placed = true;
            }
            copy_bytes(mem, s1 + kItemGiantClank * 0x30, s1 + g_donor * 0x30, 0x30);
            copy_bytes(mem, s2 + kItemGiantClank * 0x40, s2 + g_donor * 0x40, 0x40);
            for (int i = 0; i < 3; ++i) {
                mem.write<float>(s1 + kItemGiantClank * 0x30 + 0x14 + i * 4, kPanelRot[i]);
                mem.write<float>(s1 + kItemGiantClank * 0x30 + 0x20 + i * 4, kPanelPos[i]);
            }
        }
        mem.write<std::int32_t>(defs + kItemGiantClank * 0x4C + 0x00, m36);
        if (const std::int32_t picture = theme_picture(mod, 0); picture >= 0) mem.write<std::uint16_t>(info36 + 0x38, static_cast<std::uint16_t>(picture));   // the carousel's tile: our Giant Clank face, every tick (the copy above put the donor's picture back)
        if (g_charge.set) {   // the charge row's prices, every tick
            int h8, ha, he;
            ammo_prices(mod, 3, h8, ha, he);
            const openrac::gaddr p0 = price0 + kItemGiantClank * 0x18;
            mem.write<std::uint16_t>(p0 + 0x8, static_cast<std::uint16_t>(h8));
            mem.write<std::uint16_t>(p0 + 0xA, static_cast<std::uint16_t>(ha));
            mem.write<std::uint16_t>(p0 + 0xE, static_cast<std::uint16_t>(he));
        }
        for (int r = 1; r < 3; ++r) if (const std::int32_t picture = theme_picture(mod, r); picture >= 0) mem.write<std::uint16_t>(item_info + kRows[r].id * 0x4C + 0x38, static_cast<std::uint16_t>(picture));   // the ammunition rows' tiles: our keys, every tick
        if (const openrac::gaddr s1 = mod.api().relocate_level_data(0, D.vendor_pose_l0); !dev_env("GC_DEBUG_PVOFF")) {
            for (int r = 1; r < 3; ++r) for (int i = 0; i < 3; ++i) {   // the ammunition rows' panel entries: Giant Clank's (kPanelRot, kPanelPos), every tick like his
                mem.write<float>(s1 + kRows[r].id * 0x30 + 0x14 + i * 4, kPanelRot[i] + (r == 1 && i == 1 ? ammo_pose_tune().yaw : 0.0f));   // playtest 7: the rockets pose turned a little to the right
                mem.write<float>(s1 + kRows[r].id * 0x30 + 0x20 + i * 4, kPanelPos[i]);
            }
        }
        for (int r = 1; r < 3; ++r) name_swap(mod, r, true);   // the ability row is not listed once it is bought; its name donor message is also row 1's
        name_swap(mod, 3, true);   // the charge row's name
    } else if (g_saved.open) {
        for (int r = 3; r >= 0; --r) name_swap(mod, r, false);   // last swapped, first put back
        if (g_placed) {   // the charge row's place in the panel
            const openrac::gaddr s1 = mod.api().relocate_level_data(0, D.vendor_pose_l0), s2 = mod.api().relocate_level_data(0, D.vendor_part_l0);
            put_bytes(mem, s1 + kItemGiantClank * 0x30, g_saved36_1, 0x30);
            put_bytes(mem, s2 + kItemGiantClank * 0x40, g_saved36_2, 0x40);
            g_placed = false;
        }
        if (g_charge.set) {   // item 0x24 as it was before the visit
            mem.write<std::uint8_t>(D.owned + kItemGiantClank, g_charge.flag);
            put_bytes(mem, price0 + kItemGiantClank * 0x18, g_charge.price0, 0x18);
            put_bytes(mem, mod.relocate(D.prices_exe) + kItemGiantClank * 0x18, g_charge.pe, 0x18);
            put_bytes(mem, vi + kItemGiantClank * 0x14, g_charge.vinfo, 0x14);
            ticker_unset(mod, kItemGiantClank);
            g_charge.set = false;
        }
        for (int k = 0; k < 2; ++k) {
            put_bytes(mem, item_info + k * 0x4C, g_saved.info[k], 0x4C);
            put_bytes(mem, defs + k * 0x4C, g_saved.defs[k], 0x4C);
            put_bytes(mem, price0 + k * 0x18, g_saved.price0[k], 0x18);
            put_bytes(mem, mod.relocate(D.prices_exe) + k * 0x18, g_saved.price_exe[k], 0x18);
            put_bytes(mem, vi + k * 0x14, g_saved.vinfo[k], 0x14);
            put_bytes(mem, mod.api().relocate_level_data(0, D.vendor_pose_l0) + k * 0x30, g_saved.slot1[k], 0x30);
            put_bytes(mem, mod.api().relocate_level_data(0, D.vendor_part_l0) + k * 0x40, g_saved.slot2[k], 0x40);
        }
        if (g_list_set) {   // the ammunition ids: their flags and prices as they were before the visit
            for (int id = 0; id < 2; ++id) {
                mem.write<std::uint8_t>(D.owned + id, g_list_flag[id]);
                put_bytes(mem, price0 + id * 0x18, g_list_price[id], 0x18);
                put_bytes(mem, vi + id * 0x14, g_list_vinfo[id], 0x14);
            }
            if (dev_env("GC_DEBUG_VLOG")) {
                int restored = 0;
                for (int id = 0; id < 2; ++id) {
                    std::uint8_t current[0x14];
                    save_bytes(mem, vi + id * 0x14, current, sizeof current);
                    restored += std::memcmp(current, g_list_vinfo[id], sizeof current) == 0;
                }
                mod.info("vendor close: original ammo sound records " + std::to_string(restored) + "/2");
            }
            g_list_set = false;
        }
        g_saved.open = false;
    }
}

bool vendor_menu_open_impl(openrac::Mod& mod, bool* pda);

}  // namespace

void vendor_add_row(openrac::Mod& mod) {
    if (!D.vendor_tables || !S.vendor_row) return;
    if (W.owned) return;   // the ammunition rows are the game's own now: vendor_list_ammo_begin sets their flags before the list is built
    const openrac::gaddr dlg = mod.api().relocate_level_data(0, D.dialog_l0);
    const auto mem = mod.memory();
    const std::int32_t count = mem.read<std::int32_t>(dlg + 0x210);
    if (count < 0 || count + 1 > 16) return;   // the game's row list holds 16 and does not check
    const openrac::gaddr row = dlg + 0xD0 + static_cast<openrac::gaddr>(count) * 0x14;
    mem.write<std::int32_t>(row + 0, kItemGiantClank);   // the ability: item 0x24, kind 0
    mem.write<std::int32_t>(row + 4, 0);
    mem.write<std::int32_t>(row + 8, 0);
    mem.write<std::int32_t>(row + 12, 0);
    mem.write<std::int32_t>(row + 16, 0);
    mem.write<std::int32_t>(dlg + 0x210, count + 1);
}

// Called by the hook before it builds the vendor's list the second time (the hook builds it once, then calls this): when the ammunition rows can
// be shown (Giant Clank bought, and a donor row in this list), items 0 and 1 get their item_available flag and an h8 price, so the game's own
// build lists them as selected rows. Returns true when they were set, i.e. the list must be built again. Put back when the menu closes.
bool vendor_list_ammo_begin(openrac::Mod& mod) {
    pick_donor(mod);   // the donors come from the rows the game just built
    if (!D.vendor_tables || !S.vendor_row || !W.owned || g_list_set || !ammo_rows_ok(mod)) return false;
    const auto mem = mod.memory();
    const auto dlg = mod.api().relocate_level_data(0, D.dialog_l0);
    const auto count = mem.read<std::int32_t>(dlg + 0x210);
    if (count < 0 || count > 13) return false;   // leave room for cannon, rockets, and charges
    const openrac::gaddr price0 = mod.api().relocate_level_data(0, D.price_l0);
    const openrac::gaddr vi = mod.api().relocate_level_data(0, D.vendor_info_l0);
    for (int row = 1; row <= 2; ++row) {
        const Row& R = kRows[row];
        const int donor = row == 1 ? g_donor_ammo : g_donor_ammo2;
        save_bytes(mem, vi + R.id * 0x14, g_list_vinfo[R.id], 0x14);
        copy_bytes(mem, vi + R.id * 0x14, vi + donor * 0x14, 0x14);   // the row's sound (the game's list copies it from this table at the build)
        ticker_set(mod, R.id, row);   // its sentence: row 1 the rockets (id 1), row 2 the blast (id 0)
        g_list_flag[R.id] = mem.read<std::uint8_t>(D.owned + R.id);
        save_bytes(mem, price0 + R.id * 0x18, g_list_price[R.id], 0x18);
        int h8, ha, he;
        ammo_prices(mod, row, h8, ha, he);
        mem.write<std::uint16_t>(price0 + R.id * 0x18 + 0x8, static_cast<std::uint16_t>(h8));   // the list skips an id whose h8 is zero
        mem.write<std::uint8_t>(D.owned + R.id, 1);
    }
    {   // the charges: item 0x24 itself, listed by the game's own build as an ammunition row (owned and an h8 price)
        const int id = kItemGiantClank;
        const openrac::gaddr pe = mod.relocate(D.prices_exe) + id * 0x18;
        g_charge.flag = mem.read<std::uint8_t>(D.owned + id);
        save_bytes(mem, price0 + id * 0x18, g_charge.price0, 0x18);
        save_bytes(mem, pe, g_charge.pe, 0x18);
        ticker_unset(mod, id);   // the ability row's sentence is not part of the record the visit puts back
        save_bytes(mem, vi + id * 0x14, g_charge.vinfo, 0x14);
        copy_bytes(mem, vi + id * 0x14, vi + g_donor_ammo * 0x14, 0x14);
        ticker_set(mod, id, 0);   // the charges: Giant Clank's sentence
        int h8, ha, he;
        ammo_prices(mod, 3, h8, ha, he);
        mem.write<std::uint16_t>(price0 + id * 0x18 + 0x8, static_cast<std::uint16_t>(h8));
        mem.write<std::uint16_t>(price0 + id * 0x18 + 0xA, static_cast<std::uint16_t>(ha));
        mem.write<std::uint16_t>(price0 + id * 0x18 + 0xE, static_cast<std::uint16_t>(he));
        mem.write<std::uint16_t>(pe + 0x8, static_cast<std::uint16_t>(h8));
        mem.write<std::uint16_t>(pe + 0xA, static_cast<std::uint16_t>(ha));
        mem.write<std::uint8_t>(D.owned + id, 1);
        g_charge.set = true;
    }
    g_list_set = true;
    if (dev_env("GC_DEBUG_VLOG")) mod.info("ammo list: owned 0/1 " + std::to_string(g_list_flag[0]) + "/" + std::to_string(g_list_flag[1]) + " before, set to " + std::to_string(mem.read<std::uint8_t>(D.owned)) + "/" + std::to_string(mem.read<std::uint8_t>(D.owned + 1)) + ", h8 0/1 " + std::to_string(price_field(mod, 0, 8)) + "/" + std::to_string(price_field(mod, 1, 8)));
    return true;
}

// ---- The vendor's first selected row (research/findings/119) ------------------------------------------------------------------------------
// The game opens the menu on row count/2 of its list. The mod's rows (the ability, and once it is bought the two ammunitions and the charges) change
// the count, and a stock player holding every weapon (11 rows) opened one slot to the left of where a stock list of 12 puts the cursor. The fix is native: at
// the open the list (the game's own entries, kept whole) is turned in a circle (the carousel is cyclic) until the row the stock list of the original
// rows would have picked sits at count/2, where the game itself puts its cursor, builds its meter and sets its preview. The same turn is kept for the rebuilds
// of that visit (a purchase) while the row count stays, so the cursor keeps the row it was on.
namespace {
bool g_vopening = false;
int g_vrot = 0, g_vrot_count = -1;
bool mod_row_item(int item) { return item == 0 || item == 1 || item == kItemGiantClank; }
}  // namespace

void vendor_open_begin() { g_vopening = true; g_vrot = 0; g_vrot_count = -1; }
void vendor_open_end() { g_vopening = false; }

void vendor_list_finish(openrac::Mod& mod) {
    const auto mem = mod.memory();
    const openrac::gaddr dlg = mod.api().relocate_level_data(0, D.dialog_l0);
    const int count = mem.read<std::int32_t>(dlg + 0x210);
    if (count < 2 || count > 16) return;
    struct Entry { std::int32_t w[5]; };
    std::vector<Entry> rows(static_cast<std::size_t>(count));
    for (int i = 0; i < count; ++i)
        for (int j = 0; j < 5; ++j) rows[static_cast<std::size_t>(i)].w[j] = mem.read<std::int32_t>(dlg + 0xD0 + static_cast<openrac::gaddr>(i) * 0x14 + static_cast<openrac::gaddr>(j) * 4);
    if (g_vopening) {
        std::vector<int> stock;   // the indexes of the rows the stock list has
        for (int i = 0; i < count; ++i) if (!mod_row_item(rows[static_cast<std::size_t>(i)].w[0])) stock.push_back(i);
        g_vrot = 0;
        g_vrot_count = count;
        if (!stock.empty() && static_cast<int>(stock.size()) != count) {
            const int target = stock[stock.size() / 2];   // the stock list's own cursor: its row N/2
            g_vrot = ((target - count / 2) % count + count) % count;
        }
        if (dev_env("GC_DEBUG_VLOG")) mod.info("vendor open: " + std::to_string(count) + " rows, " + std::to_string(stock.size()) + " stock, turn " + std::to_string(g_vrot));
    } else if (g_vrot_count != count) {
        return;   // the list changed size: leave it as the game built it
    }
    if (g_vrot == 0) return;
    for (int i = 0; i < count; ++i)
        for (int j = 0; j < 5; ++j) mem.write<std::int32_t>(dlg + 0xD0 + static_cast<openrac::gaddr>(i) * 0x14 + static_cast<openrac::gaddr>(j) * 4, rows[static_cast<std::size_t>((i + g_vrot) % count)].w[j]);
}

void giant_clank_bought(openrac::Mod& mod, bool by_vendor) {
    if (W.owned) return;
    W.owned = true;
    // The vendor's own purchase (the game's grant, or the item flag the poll saw) rebuilds the rows after this: land on the row just bought, whatever the
    // menu's update did meanwhile (the request used to depend on the update having run in the last 8 ticks, and a paused menu fell back to the game's
    // middle row, the rockets). The Options page and the dev knobs have no menu to rebuild.
    g_select_charge_after_purchase = by_vendor || vendor_menu_open_impl(mod, nullptr);
    g_select_charge_ticks = g_select_charge_after_purchase ? 300 : 0;
    mod.info("Giant Clank bought");
    ammo_set(mod, 1, std::max(ammo_count(mod, 1), S.start_rockets));
    ammo_set(mod, 0, std::max(ammo_count(mod, 0), S.start_cannon));
    ammo_set(mod, kItemGiantClank, std::max(ammo_count(mod, kItemGiantClank), S.start_charges));
    g_mirror[1] = ammo_count(mod, 1);
    g_mirror[2] = ammo_count(mod, 0);
    g_mirror[3] = ammo_count(mod, kItemGiantClank);
    state_save(mod);
    say("Giant Clank is yours! Equip him, press Circle");
}

void vendor_select_purchased_charge(openrac::Mod& mod) {
    if (!g_select_charge_after_purchase || !D.vendor_tables || !S.vendor_row) return;
    g_select_charge_after_purchase = false;
    g_select_charge_ticks = 0;
    const auto mem = mod.memory();
    const auto dlg = mod.api().relocate_level_data(0, D.dialog_l0);
    const int count = mem.read<std::int32_t>(dlg + 0x210);
    if (count <= 0 || count > 16) return;
    for (int i = 0; i < count; ++i) {
        const auto row = dlg + 0xD0 + i * 0x14;
        if (mem.read<std::int32_t>(row) != kItemGiantClank || mem.read<std::int32_t>(row + 4) != 1) continue;
        // The native purchase code queues the selected row's meter immediately after the rebuild.
        mem.write<std::int32_t>(dlg + 0x58, i);
        vendor_menu_fields(mod, true);
        g_refresh_charge_preview = true;
        return;
    }
}

// VENDORPV begin (research/findings/72-vendor-preview-model.md): while Giant Clank's row is the selected one, the vendor's floating preview of
// that row is Giant Clank's own mesh (kVendorPose, made at load): moby_model_class in MENU scope on the class the row borrows (its definition's
// class, copied from the donor). Every other state clears it, which is the donor's own model again. Menu scope reaches every picture of that
// class in the menus for every player running the mod, so it is on only while the row is selected.
#ifdef GC_HAVE_MOBY_CLASS
struct PreviewState {
    bool set = false;     // the address overrides are ours and on
    bool failed = false;  // the model or an override was refused for this menu: nothing is tried again until it closes
    std::int32_t cls = -1;
    int pose = -1;                    // which pose is drawn: 0 Giant Clank's idle (his row), 1 the Circle volley (rockets), 2 the Triangle charge (cannon)
    int model[3] = {-1, -1, -1};      // the handles of the three pose models (created on first use)
    openrac::gaddr at[2] = {0, 0};   // the two preview mobys the overrides are on: P+0x100 and P+0x300 (interface 1.33)
    openrac::gaddr ammo_at = 0;      // the ammunition rows: the canister over the pad (P+0x200, the item's slot-2 class), drawn with the ammunition's own model
};
PreviewState g_pv;

// The matrix of the mesh into the class's model units (openrac_moby_model): a uniform scale and a shift, both dev knobs measured in
// findings 72 (GC_DEBUG_PVSCALE, GC_DEBUG_PVT=x,y,z); the defaults are the measured fit.
// The size rule (findings 72, section 4): the larger on-screen extent of the model equals the donor cannon's (198 px in the same frames), and its
// centre is the donor's centre (within 1 px). Measured with GC_DEBUG_PVSCALE / GC_DEBUG_PVT; the translation is in model units.
void preview_matrix(float* m, bool pad = false, int pose = 0, bool charge = false) {
    float s = 0.53f, t[3] = {3.5f, 0.0f, -3.9f};
    // The big model above the pad (P+0x300) turns about its vertical axis every tick (vendor_menu.c, G1F24: the same for every item), so the mesh's centre must
    // be ON that axis or he walks in circles (playtest 4). The pose mesh (giant_pose.glb) is centred at x 0.023, y -0.146 (z up, feet at 0), measured from its
    // position accessors; the shift above (3.5) was fitted for the donor cannon's fixed sideways pose of the panel moby (P+0x100), which does not turn.
    if (pad) { t[0] = -0.023f * s; t[1] = 0.146f * s; }
    if (const char* e = dev_env("GC_DEBUG_PVSCALE")) s = static_cast<float>(std::atof(e));
    if (const char* e = dev_env("GC_DEBUG_PVT")) std::sscanf(e, "%f,%f,%f", &t[0], &t[1], &t[2]);
    if (!pad) {   // playtest 6: the top-left picture could be a bit larger (some weapons fill it more). Scaled about the mesh's feet-centre by shifting z with the scale.
        float k = 1.1f, dz = -0.3f;
        if (const char* e = dev_env("GC_DEBUG_PVPANEL")) std::sscanf(e, "%f,%f", &k, &dz);   // factor, extra z shift
        t[2] += dz;
        s *= k;
        if (pose == 0) {
            s *= ammo_pose_tune().buy_scale;
            t[2] += ammo_pose_tune().buy_dz;
            if (!charge) {  // keep the purchase preview between the name and price
                s *= 0.78f;
                t[2] += 0.42f;
            }
        }
        if (pose == 0 && charge) {   // the charge row's panel picture: moved aside so it does not run into the row's name (playtest 10)
            float dx = -11.0f;   // screen-right of the name text, which wraps to two lines ("Giant Clank / Ammo"): -6.5 still touched the second line's end (measured, GC_DEBUG_PVCHX -9, -11)
            if (const char* e = dev_env("GC_DEBUG_PVCHX")) dx = static_cast<float>(std::atof(e));
            t[0] += dx;
        }
        if (pose == 1) { s *= ammo_pose_tune().scale; t[2] += ammo_pose_tune().dz; }          // the rockets row's pose
        if (pose == 2) { s *= 1.1f; t[2] += 0.3f; t[0] += ammo_pose_tune().blast_dx; t[1] += ammo_pose_tune().blast_dy; }   // the Blast row's pose (as before, moved aside)
    }
    for (int i = 0; i < 16; ++i) m[i] = 0.0f;
    m[0] = m[5] = m[10] = s;
    m[12] = t[0]; m[13] = t[1]; m[14] = t[2];
    m[15] = 1.0f;
}

// Gives the two preview mobys their own models back. The overrides are the mobys': a moby the game freed is no one's, so
// a refusal here changes nothing else.
void preview_release(openrac::Mod& mod) {
    if (g_pv.set) {
        for (const openrac::gaddr a : g_pv.at) {
            const bool ok = mod.moby_model_at_clear(a);
            if (dev_env("GC_DEBUG_VLOG")) mod.info("vendor preview: moby " + std::to_string(a) + " back to its own model (" + (ok ? "ok" : "refused") + ")");
        }
    }
    if (g_pv.ammo_at) mod.moby_model_at_clear(g_pv.ammo_at);
    g_pv.ammo_at = 0;
    g_pv.set = false;
    g_pv.at[0] = g_pv.at[1] = 0;
}

void vendor_preview_clear(openrac::Mod& mod) {
    preview_release(mod);
    g_pv = PreviewState();
}

// developers (findings 72): GC_DEBUG_PVHIDE=c1,c2,... hides the menu pictures of those classes (a zero-size mesh) while a vendor is open,
// the background against which each row's picture is measured.
bool g_hide_on = false;
void vendor_preview_hide(openrac::Mod& mod, bool open) {
    const char* list = dev_env("GC_DEBUG_PVHIDE");
    if (!list) return;
    if (open && !g_hide_on && mod.has_moby_model_class()) {
        const int h = mod.model_create(kVendorPose);
        float m[16] = {0.0f};
        m[0] = m[5] = m[10] = 0.0001f; m[15] = 1.0f;
        for (const char* p = list; *p;) {
            const int c = std::atoi(p);
            if (c > 0) mod.moby_model_class(c, OPENRAC_MODEL_MENU, h, m);
            while (*p && *p != ',') ++p;
            if (*p == ',') ++p;
        }
        g_hide_on = true;
    } else if (!open && g_hide_on) {
        for (const char* p = list; *p;) {
            const int c = std::atoi(p);
            if (c > 0) mod.moby_model_class_clear(c, OPENRAC_MODEL_MENU);
            while (*p && *p != ',') ++p;
            if (*p == ',') ++p;
        }
        g_hide_on = false;
    }
}

// The pose a vendor row shows (findings 107): Giant Clank's own row its idle; the rockets row (kRows[1], the Circle attack's rockets) the Circle
// volley; the cannon row (kRows[2], the Triangle attack's cannon ball) the Triangle charge. -1: the row shows the game's own model.
int pose_for_row(std::int32_t id, std::int32_t kind) {
    if (id == kItemGiantClank) return 0;   // his row, and the charge row (kind 1) once he is bought
    if (kind == 1 && id == kRows[1].id) return 1;
    if (kind == 1 && id == kRows[2].id) return 2;
    return -1;
}

void vendor_preview_update(openrac::Mod& mod, bool open) {
    const auto mem = mod.memory();
    std::int32_t cls = -1;
    openrac::gaddr f20 = 0;
    bool ours = false;
    int pose = -1;
    bool charge_row = false;
    vendor_preview_hide(mod, open);
    if (open && dev_env("GC_DEBUG_VROWS")) {   // developers: the rows of the open vendor menu (item, kind, model class) when the selection or count changes
        static int last_sel = -2, last_count = -2;
        const openrac::gaddr dlg0 = mod.api().relocate_level_data(0, D.dialog_l0);
        const openrac::gaddr defs0 = mod.api().relocate_level_data(0, D.defs_l0);
        const std::int32_t c0 = mem.read<std::int32_t>(dlg0 + 0x210), s0 = mem.read<std::int32_t>(dlg0 + 0x58);
        if (c0 != last_count || s0 != last_sel) {
            last_count = c0; last_sel = s0;
            std::string o = "VROWS mode " + std::to_string(mem.read<std::int32_t>(dlg0 + 0x40)) + " sel " + std::to_string(s0) + " count " + std::to_string(c0) + ":";
            for (int i = 0; i < c0 && i < 16; ++i) {
                const std::int32_t id = mem.read<std::int32_t>(dlg0 + 0xD0 + i * 0x14), kind = mem.read<std::int32_t>(dlg0 + 0xD0 + i * 0x14 + 4);
                o += " [" + std::to_string(id) + "/" + std::to_string(kind) + " cls " + std::to_string(mem.read<std::int32_t>(defs0 + id * 0x4C + 0x10)) + "]";
            }
            mod.info(o);
        }
    }
    if (open && mod.has_moby_model_at()) {
        const openrac::gaddr dlg = mod.api().relocate_level_data(0, D.dialog_l0);
        const openrac::gaddr defs = mod.api().relocate_level_data(0, D.defs_l0);
        const std::int32_t count = mem.read<std::int32_t>(dlg + 0x210);
        const std::int32_t sel = mem.read<std::int32_t>(dlg + 0x58);
        if (count > 0 && count <= 16 && sel >= 0 && sel < count) {
            const openrac::gaddr row = dlg + 0xD0 + static_cast<openrac::gaddr>(sel) * 0x14;
            const std::int32_t id = mem.read<std::int32_t>(row), kind = mem.read<std::int32_t>(row + 4);
            pose = pose_for_row(id, kind);
            charge_row = id == kItemGiantClank && kind == 1;
            if (const char* fp = dev_env("GC_DEBUG_PVPOSE"); fp && pose >= 0) pose = std::atoi(fp);   // developers (findings 107): force one pose on every row
            ours = pose >= 0 && !dev_env("GC_DEBUG_PVOFF");
            cls = mem.read<std::int32_t>(defs + id * 0x4C + 0x10);   // the row's class: the donor's, copied by vendor_menu_fields (the ammunition rows: their model's)
            f20 = mem.read<std::uint32_t>(dlg + 0x20);   // the vendor's preview block (vendor_menu_r.f20): its mobys at +0x100 and +0x300
        }
    }
    if (ours && dev_env("GC_DEBUG_PVTAB")) {   // developers: the placement tables' entries per item id (0x1C8C00 x 0x30, 0x1C92F0 x 0x40, 0x1C9C30 x 0x30), floats
        static bool done = false;
        if (!done) {
            done = true;
            for (const int id : {0, 1, 10, 11, 13, 15, 16, 17, 19, 20, 23, 24, 25, 36}) {
                for (const auto& t : {std::make_pair(static_cast<std::uint32_t>(D.vendor_pose_l0), 0x30u), std::make_pair(static_cast<std::uint32_t>(D.vendor_part_l0), 0x40u), std::make_pair(static_cast<std::uint32_t>(D.vendor_slot30_l0), 0x30u)}) {
                    const openrac::gaddr a = mod.api().relocate_level_data(0, t.first) + static_cast<openrac::gaddr>(id) * t.second;
                    std::string o = "PVTAB id " + std::to_string(id) + " tbl 0x" + std::to_string(t.first) + ":";
                    for (unsigned i = 0; i < t.second / 4; ++i) { char b[24]; std::snprintf(b, sizeof b, " %.4g", static_cast<double>(mem.read<float>(a + i * 4))); o += b; }
                    mod.info(o);
                }
            }
        }
    }
    if (!ours || cls < 0 || f20 == 0) { vendor_preview_clear(mod); return; }
    if (g_pv.failed) return;
    // Already ours for this row: the overrides are issued again every tick. The port drops an override when the game's class at its moby changes
    // (the ammunition rows' pad model changes class under the vendor), so a set made once does not last (findings 107). A re-issue is a map update.
    const bool same = g_pv.set && g_pv.cls == cls && g_pv.pose == pose;
    if (!same && g_pv.set) preview_release(mod);
    static constexpr const char* kPoseFile[3] = {kVendorPose, kVendorPoseRocket, kVendorPoseBlast};
    if (g_pv.model[pose] < 0) {
        const auto t0 = std::chrono::steady_clock::now();
        g_pv.model[pose] = mod.model_create(kPoseFile[pose]);
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        if (dev_env("GC_DEBUG_VLOG")) mod.info("vendor preview: model_create " + std::to_string(ms) + " ms, pose " + std::to_string(pose) + " handle " + std::to_string(g_pv.model[pose]));
        if (g_pv.model[pose] < 0) { g_pv.failed = true; mod.warn(std::string("the vendor preview of Giant Clank: cannot make its model (") + kPoseFile[pose] + ")"); return; }
    }
    g_pv.pose = pose;
    float m[16], mpad[16];
    preview_matrix(m, false, pose, charge_row);
    preview_matrix(mpad, true);
    // The row's two preview mobys by address (interface 1.33): P+0x100 and P+0x300 of the vendor block. The hologram at
    // f20 itself (the name panel, class 13) is not one of them, so it is left alone.
    const openrac::gaddr at[2] = {f20 + 0x100, f20 + 0x300};
    g_pv.set = true;   // ours from here: a refusal below gives back what was set
    g_pv.cls = cls;
    g_pv.at[0] = at[0];
    g_pv.at[1] = at[1];
    for (int ai = 0; ai < 2; ++ai) {
        const openrac::gaddr a = at[ai];
        if (const char* only = dev_env("GC_DEBUG_PVONLY"); only && std::atoi(only) != ai) continue;   // developers: override only P+0x100 (0) or P+0x300 (1)
        const int r = mod.moby_model_at(a, g_pv.model[pose], ai == 1 ? mpad : m);
        parity_note("moby_model_at vendor preview", r == OPENRAC_HOOK_OK);
        if (r != OPENRAC_HOOK_OK) {
            g_pv.failed = true;
            mod.warn("the vendor preview of Giant Clank: moby " + std::to_string(a) + " refused (" + std::to_string(r) + ")");
            preview_release(mod);
            return;
        }
    }
    if (charge_row) {   // the charge's own model over the pad (P+0x200): Giant Clank's head (ammo_view item 2); without it the donor's canister is shrunk to nothing
        const int hm = ammo_view_model(mod, 2);
        float hmat[16];
        ammo_view_matrix(2, 1, hmat);
        float z[16] = {0.0f};
        z[0] = z[5] = z[10] = 0.0001f; z[15] = 1.0f;
        if (mod.moby_model_at(f20 + 0x200, hm >= 0 ? hm : g_pv.model[pose], hm >= 0 ? hmat : z) == OPENRAC_HOOK_OK) g_pv.ammo_at = f20 + 0x200;
    }
    if (pose > 0 && !dev_env("GC_DEBUG_NOAMMOPAD")) {   // the ammunition rows: the canister over the pad (P+0x200) is the ammunition's own model (ammo_view.cpp); the panel keeps Giant Clank's attack pose
        const int item = pose == 1 ? 1 : 0;
        const int am = ammo_view_model(mod, item);
        if (am >= 0) {
            float am_mat[16];
            ammo_view_matrix(item, 1, am_mat);
            const openrac::gaddr canister = f20 + 0x200;
            if (mod.moby_model_at(canister, am, am_mat) == OPENRAC_HOOK_OK) g_pv.ammo_at = canister;
        }
    }
    if (dev_env("GC_DEBUG_PVCLS")) {   // developers (findings 107): the game's class (int16 at moby+0xA6) at both preview addresses, each tick, for the first 400 ticks
        static int n = 0;
        if (n++ < 400) mod.info("PVCLS pose " + std::to_string(pose) + " at0 " + std::to_string(mem.read<std::int16_t>(at[0] + 0xA6)) + " at1 " + std::to_string(mem.read<std::int16_t>(at[1] + 0xA6)) + " +0x500 " + std::to_string(mem.read<std::int16_t>(f20 + 0x500 + 0xA6)) + " +0x700 " + std::to_string(mem.read<std::int16_t>(f20 + 0x700 + 0xA6)) + " same " + std::to_string(same ? 1 : 0));
    }
    if (!same && dev_env("GC_DEBUG_VLOG")) mod.info("vendor preview: mobys " + std::to_string(at[0]) + " and " + std::to_string(at[1]) + " drawn with model " + std::to_string(g_pv.model[pose]) + " (pose " + std::to_string(pose) + ")");
}
// Findings 72, section 8.2 (developers): GC_DEBUG_VCAM dumps the vendor's camera and preview matrices from game memory every 10 shop ticks while
// the preview is drawn: the view block (ViewP, 0x18CE00: fov, proj, screen constants), the game's camera block (gCamera, 0x187040), camera_rows
// (0x187390), and the vendor's two preview matrices (vendor_menu_r.f20 and f20+0x500, the moby_build_matrix targets). Read-only.
int g_shop_ticks = 0;
void vendor_camera_dump(openrac::Mod& mod, int tick) {
    const auto mem = mod.memory();
    auto dumpf = [&](const char* tag, openrac::gaddr a, int n) {
        char head[96];
        std::snprintf(head, sizeof head, "vcam %s @%u:", tag, static_cast<unsigned>(a));
        std::string out = head;
        for (int i = 0; i < n; ++i) {
            char b[32];
            std::snprintf(b, sizeof b, " %.9g", static_cast<double>(mem.read<float>(a + static_cast<openrac::gaddr>(i) * 4)));
            out += b;
        }
        mod.info(out);
    };
    mod.info("vcam tick " + std::to_string(tick));
    const openrac::gaddr view = mod.api().relocate_level_data(0, 0x18CE00);
    const openrac::gaddr cam = mod.api().relocate_level_data(0, 0x187040);
    const openrac::gaddr rows = mod.api().relocate_level_data(0, 0x187390);
    mod.info("vcam relocated view " + std::to_string(view) + " camera " + std::to_string(cam) + " rows " + std::to_string(rows));
    dumpf("viewP", view, 0x88);     // 136 words: fov at +0xB0, proj at +0xC0 (16), proj2, proj3, screen constants, half_width/height
    dumpf("gCamera", cam, 80);
    mod.info("vcam camera_rows " + std::to_string(mem.read<std::uint32_t>(rows)) + " " + std::to_string(mem.read<std::uint32_t>(rows + 4)) + " " + std::to_string(mem.read<std::uint32_t>(rows + 8)) + " " + std::to_string(mem.read<std::uint32_t>(rows + 12)));
    const openrac::gaddr vr = mod.api().relocate_level_data(0, 0x1CA7C0);   // vendor_menu_r
    const std::int32_t f14 = mem.read<std::int32_t>(vr + 0x14);
    const openrac::gaddr f20 = mem.read<std::uint32_t>(vr + 0x20);
    mod.info("vcam vendor_menu_r " + std::to_string(vr) + " f14 " + std::to_string(f14) + " f20 " + std::to_string(f20));
    dumpf("preview1", f20, 64);
    dumpf("preview2", f20 + 0x500, 64);
}
#else
void vendor_preview_update(openrac::Mod&, bool) {}
#endif
// VENDORPV end

// developers (findings 90, stage 3): GC_DEBUG_POOL logs, once per vendor open (after its first frame set the preview block), the moby pool's bounds
// (resident_object_pool, moby_instance_end, moby_instance_perm_end at their relocated level-0 addresses) and the vendor preview blocks' addresses.
void pool_probe(openrac::Mod& mod, bool open) {
    static bool logged = false;
    if (!open) { logged = false; return; }
    if (logged || !dev_env("GC_DEBUG_POOL")) return;
    const auto mem = mod.memory();
    const openrac::gaddr vr = mod.api().relocate_level_data(0, D.dialog_l0);
    const openrac::gaddr f14 = mem.read<std::uint32_t>(vr + 0x14), f20 = mem.read<std::uint32_t>(vr + 0x20);
    if (f20 == 0) return;   // the preview block is set by the first frame of the menu
    logged = true;
    for (openrac::gaddr a : {0x160018u, 0x16001Cu, 0x160020u, D.class_count}) {   // raw and relocated reads of the pool words and the class count
        mod.info("GC_DEBUG_POOL word " + std::to_string(a) + " raw " + std::to_string(mem.read<std::uint32_t>(a)) + " relocated@" + std::to_string(mod.api().relocate_level_data(0, a)) + " " + std::to_string(mem.read<std::uint32_t>(mod.api().relocate_level_data(0, a))));
    }
    {   // the level's class list (class_resource_ids, 24 words): raw and relocated, and whether the vendor's classes are in it
        const openrac::gaddr rel = mod.api().relocate_level_data(0, D.class_ids_l0);
        std::string raw_ids, rel_ids;
        for (int i = 0; i < 24; ++i) {
            raw_ids += " " + std::to_string(mem.read<std::int32_t>(D.class_ids_l0 + i * 4));
            rel_ids += " " + std::to_string(mem.read<std::int32_t>(rel + i * 4));
        }
        mod.info("GC_DEBUG_POOL class ids relocated@" + std::to_string(rel) + ":" + rel_ids);
        mod.info("GC_DEBUG_POOL class ids raw:" + raw_ids);
    }
    {   // the game's own residency tables: resident_moby_class_count (D_00160000), resident_class_slot_by_id (D_001B3E40), moby_class_resources (D_001B3580)
        for (openrac::gaddr a : {0x160000u, 0x1B3E40u, 0x1B3580u}) {
            mod.info("GC_DEBUG_POOL res word " + std::to_string(a) + " raw " + std::to_string(mem.read<std::uint32_t>(a)) + " relocated@" + std::to_string(mod.api().relocate_level_data(0, a)) + " " + std::to_string(mem.read<std::uint32_t>(mod.api().relocate_level_data(0, a))));
        }
        const openrac::gaddr rs = mod.api().relocate_level_data(0, 0x1B3E40);
        const openrac::gaddr rr = mod.api().relocate_level_data(0, 0x1B3580);
        std::string sl;
        for (int c : {157, 454, 175, 176, 169, 163, 0x18, 0x1DF}) {
            sl += " cls" + std::to_string(c) + "=slot " + std::to_string(mem.read<std::uint8_t>(rs + c)) + " res " + std::to_string(mem.read<std::uint32_t>(rr + 4 * mem.read<std::uint8_t>(rs + c)));
        }
        mod.info("GC_DEBUG_POOL slots (relocated tables):" + sl);
    }
    const openrac::gaddr pool = mem.read<std::uint32_t>(mod.api().relocate_level_data(0, 0x160018));
    const openrac::gaddr mend = mem.read<std::uint32_t>(mod.api().relocate_level_data(0, 0x16001C));
    const openrac::gaddr perm = mem.read<std::uint32_t>(mod.api().relocate_level_data(0, 0x160020));
    mod.info("GC_DEBUG_POOL pool " + std::to_string(pool) + " moby_instance_end " + std::to_string(mend) + " perm_end " + std::to_string(perm) + " vendor f14 " + std::to_string(f14) + " f20 " + std::to_string(f20));
    for (openrac::gaddr off : {0x000u, 0x100u, 0x200u, 0x300u, 0x400u, 0x500u}) {
        const openrac::gaddr a = f20 + off;
        mod.info("GC_DEBUG_POOL P+" + std::to_string(off) + " at " + std::to_string(a) + " in_end_perm " + std::to_string(a >= mend && a < perm ? 1 : 0) + " from_pool_base " + std::to_string(pool != 0 ? static_cast<long long>(a) - static_cast<long long>(pool) : 0));
    }
}

// Dev probe (GC_DEBUG_ROWS): the carousel tile key of the ability and of the two ammunition rows (item info +0x38) and the game's GetIconFrame of that key
// (frame 2), logged when either changes.
void row_probe(openrac::Mod& mod) {
    static std::int32_t last_key[3] = {-2, -2, -2}, last_frame[3] = {-2, -2, -2};
    const auto mem = mod.memory();
    const openrac::gaddr item_info = mod.relocate(D.info_table);
    static auto get_icon_frame = mod.function<std::int32_t (*)(std::int32_t, std::int32_t)>(gcmod::fname("func_00200198"));
    const int items[3] = {kItemGiantClank, 1, 0};
    static bool once = false;
    if (!once) {
        once = true;
        mod.info("ROWS check: frame(0xEA84,2) " + std::to_string(get_icon_frame ? get_icon_frame(0xEA84, 2) : -1) + " frame(0xEA61,2) " + std::to_string(get_icon_frame ? get_icon_frame(0xEA61, 2) : -1) + " frame(0xEA60,2) " + std::to_string(get_icon_frame ? get_icon_frame(0xEA60, 2) : -1) + " owned " + std::to_string(W.owned ? 1 : 0) + " ammo_rows_ok " + std::to_string(ammo_rows_ok(mod) ? 1 : 0) + " donor_ammo " + std::to_string(g_donor_ammo) + "/" + std::to_string(g_donor_ammo2));
    }
    for (int i = 0; i < 3; ++i) {
        const std::int32_t key = mem.read<std::uint16_t>(item_info + items[i] * 0x4C + 0x38);
        const std::int32_t frame = get_icon_frame ? get_icon_frame(key, items[i] == kItemGiantClank ? 0 : 2) : -1;
        if (key == last_key[i] && frame == last_frame[i]) continue;
        last_key[i] = key;
        last_frame[i] = frame;
        mod.info("ROWS item " + std::to_string(items[i]) + " tile key " + std::to_string(key) + " frame(sub2) " + std::to_string(frame));
    }
}

// Dev probe (GC_DEBUG_ROWS), logged once when the menu closes: the three tiles (ability 36, rockets 1, cannon 0) against their natives saved at the open.
void row_close_log(openrac::Mod& mod) {
    const auto mem = mod.memory();
    const openrac::gaddr item_info = mod.relocate(D.info_table);
    auto native = [](const std::uint8_t* rec) { return static_cast<int>(rec[0x38] | (rec[0x39] << 8)); };
    mod.info("ROWS close: tile 36 " + std::to_string(mem.read<std::uint16_t>(item_info + kItemGiantClank * 0x4C + 0x38)) + " native " + std::to_string(native(g_ability_rec[0])) +
             ", tile 1 " + std::to_string(mem.read<std::uint16_t>(item_info + 1 * 0x4C + 0x38)) + " native " + std::to_string(native(g_saved.info[1])) +
             ", tile 0 " + std::to_string(mem.read<std::uint16_t>(item_info + 0 * 0x4C + 0x38)) + " native " + std::to_string(native(g_saved.info[0])));
}

// The price with the Persuader: the game's own tables take 25% off its dearest discounted weapon (Plasma 40,000 -> 30,000; 10,000 -> 7,500), so the "price"
// setting is the normal price and the Persuader price is three quarters of it. (Only the Ryno, the dearest of all, is not discounted.)
std::int32_t persuader_price(std::int64_t price) { return static_cast<std::int32_t>(std::min<std::int64_t>(price * 3 / 4, 0x7FFFFFFF)); }
constexpr int kPersuaderFlag = 0x23;   // gHavePersuader (the exe's D_0013D5EB) sits 0x23 bytes into the owned-items array

// Every tick: the price of the ability in the game's tables (the setting), and the rows' data while a vendor menu is open.
void vendor_poll(openrac::Mod& mod) {
    const auto mem = mod.memory();
    bool pda = false;
    const bool open = vendor_menu_open_impl(mod, &pda);
    hud_icons_update(mod, open);   // the vendor's ammunition pills: the HUD arena gets the keys while the menu is open (hud_icons.cpp)
    if (!D.vendor_tables) return;
    if (D.vendor_tables && S.vendor_row) {
        vendor_menu_fields(mod, open);
        if (open && dev_env("GC_DEBUG_ROWS") != nullptr) row_probe(mod);
        { static bool was_open = false; if (was_open && !open && dev_env("GC_DEBUG_ROWS") != nullptr) row_close_log(mod); was_open = open; }
        vendor_preview_update(mod, open);   // VENDORPV: Giant Clank's preview while his row is selected
        // VENDORFIX begin
        pool_probe(mod, open);   // GC_DEBUG_POOL (developers): where the vendor preview blocks sit in the moby pool
        // VENDORFIX end
        const std::int32_t price = static_cast<std::int32_t>(std::min<std::int64_t>(S.price, 0x7FFFFFFF));
        const openrac::gaddr rec2 = mod.relocate(D.prices_exe) + kItemGiantClank * 0x18;
        mem.write<std::int32_t>(rec2 + 0, price);
        mem.write<std::int32_t>(rec2 + 4, persuader_price(S.price));
        if (dev_env("GC_DEBUG_PRICES")) { static int n = 0; if (++n % 300 == 1) mod.info("PRICES giant clank: persuader flag " + std::to_string(mem.read<std::uint8_t>(D.owned + kPersuaderFlag)) + ", table " + std::to_string(mem.read<std::int32_t>(rec2)) + " / " + std::to_string(mem.read<std::int32_t>(rec2 + 4))); }
        const openrac::gaddr dlg = mod.api().relocate_level_data(0, D.dialog_l0);
        if (mem.read<std::int32_t>(dlg + 0x48) == kItemGiantClank) mem.write<std::int32_t>(dlg + 0x48, -1);   // no cutscene for ours
    }
    // Resolve the table symbol before indexing. An interior address can fall back
    // to the original level-0 address, which is part of the pause font on Veldin II.
    const openrac::gaddr rec = mod.api().relocate_level_data(0, D.price_l0) + kItemGiantClank * 0x18;
    const std::int32_t price = static_cast<std::int32_t>(std::min<std::int64_t>(S.price, 0x7FFFFFFF));
    mem.write<std::int32_t>(rec + 0, price);   // weapon price
    mem.write<std::int32_t>(rec + 4, persuader_price(S.price));   // with the Persuader
    if (!W.owned && mem.read<std::uint8_t>(D.owned + kItemGiantClank) != 0) {   // the game sold it: the ability is ours, the item is not (it has no use)
        mem.write<std::uint8_t>(D.owned + kItemGiantClank, 0);
        mem.write<std::int32_t>(D.ammo + kItemGiantClank * 4, 0);
        giant_clank_bought(mod, true);
    }
}

bool vendor_menu_open(openrac::Mod& mod, bool* pda) { return vendor_menu_open_impl(mod, pda); }

namespace {
bool vendor_menu_open_impl(openrac::Mod& mod, bool* pda) {
    const openrac::gaddr dlg = mod.api().relocate_level_data(0, D.dialog_l0);
    if (pda) *pda = mod.memory().read<std::int32_t>(dlg + 0x40) != 0;   // the remote vendor (the PDA) sells at its own price
    return g_menu_ticks > 0;                                            // the menu's own update ran in the last few ticks (Vendor_MenuUpdate)
}

}  // namespace

void vendor_menu_tick() { g_menu_ticks = 8; g_menu_quiet = 90; }

void vendor_purchase_preview(openrac::Mod& mod) {
    // The port's draw_weapon_ammo_hud_panel wrapper (port/game/rac1/host/hud.c:190) skips keys 0xEA61 (60001) and 0xEA84 (60036)
    // when no NativeWeapon is installed (item 1 is not registered; item 36 is uninstalled during OPENRAC_RAC1_WEAPON_EXTERNAL_SHOP).
    // Swap slot 0's active icon key (+0x00, not +0x20 next_id) to our already-injected 0xEAB1 / 0xEAB2 keys, whose frame 3 shares the
    // exact same image/palette pages (hud_icons.cpp:724-728). Works identically on PAL (0x199C60), NTSC-U (0x199B60) and Android ARM64.
    if (D.chan_records != 0) {
        const auto mem = mod.memory();
        const openrac::gaddr slot0 = mod.relocate(D.chan_records);
        const std::int32_t key = mem.read<std::int32_t>(slot0);
        if (key == 0xEA61) mem.write<std::int32_t>(slot0, 0xEAB1);
        else if (key == 0xEA84) mem.write<std::int32_t>(slot0, 0xEAB2);
    }
    if (!g_refresh_charge_preview || !D.vendor_tables) return;
    g_refresh_charge_preview = false;
    // The purchase path queues the ammo meter but skips the preview initializer for ammo rows.
    const auto init = mod.function<void (*)()>(gcmod::fname("func_L00_0029C9E8"));
    if (!init) return;
    init();
    vendor_preview_update(mod, true);
    if (dev_env("GC_DEBUG_VLOG")) mod.info("vendor purchase: rebuilt charge preview before draw");
}

void vendor_selected_prepare(openrac::Mod& mod) {
    g_menu_ticks = 8;
    g_menu_quiet = 90;
    if (D.vendor_tables && S.vendor_row) vendor_menu_fields(mod, true);
}

void shop_tick(openrac::Mod& mod, std::vector<openrac_hud_text>& lines) {
    if (g_menu_ticks > 0) --g_menu_ticks;
    if (g_menu_quiet > 0) --g_menu_quiet;
    if (g_select_charge_ticks > 0 && --g_select_charge_ticks == 0) g_select_charge_after_purchase = false;
#ifdef GC_HAVE_MOBY_CLASS
    ++g_shop_ticks;
    if (dev_env("GC_DEBUG_VCAM") && (g_pv.set || g_shop_ticks % 100 == 0) && g_shop_ticks % 10 == 0) vendor_camera_dump(mod, g_shop_ticks);
#endif
    if (const char* at = dev_env("GC_DEBUG_TRAVEL")) {   // developers (findings 72): a level change at this tick, with the vendor open
        static int ticks = 0;
        if (++ticks == std::atoi(at)) mod.info("GC_DEBUG_TRAVEL: travel to level 3 at tick " + std::to_string(ticks));
        if (ticks == std::atoi(at)) mod.play_travel(3);
    }
    if (S.vendor_row) vendor_poll(mod);
    // a changed memory-card slot is another game: load its purchases
    const int slot = mod.save_slot_current();
    if (slot != g_last_slot) state_load(mod);
    // The counters follow the mirror: a rise is a pickup (taken in), a fall the mirror did not make is the game's own zeroing (put back).
    if (ammo_count(mod, 1) > g_mirror[1]) g_mirror[1] = ammo_count(mod, 1); else if (ammo_count(mod, 1) < g_mirror[1]) ammo_set(mod, 1, g_mirror[1]);
    if (ammo_count(mod, 0) > g_mirror[2]) g_mirror[2] = ammo_count(mod, 0); else if (ammo_count(mod, 0) < g_mirror[2]) ammo_set(mod, 0, g_mirror[2]);
    if (W.owned) {   // the charges: item 0x24's counter, the same rule
        if (ammo_count(mod, kItemGiantClank) > g_mirror[3]) g_mirror[3] = ammo_count(mod, kItemGiantClank); else if (ammo_count(mod, kItemGiantClank) < g_mirror[3]) ammo_set(mod, kItemGiantClank, g_mirror[3]);
    }
    g_mirror[0] = W.owned ? 1 : 0;
    if (g_message_ticks > 0 && g_menu_quiet <= 0) {   // the hint waits while a vendor menu is open and through its exit (it was drawn over the Buy panel and the "How many?" dialog)
        --g_message_ticks;
        lines.push_back(line(g_message, 0.62f, 1.0f));
    }
}

// Giant Clank has no page in the pause menu: he is bought at the Gadgetron vendor (and the PDA sells the ammunition and charges).
void shop_init(openrac::Mod& mod) { (void)mod; }

}  // namespace gcmod
