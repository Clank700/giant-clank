// Giant Clank's two ammunitions (item 0 cannon ring ball, item 1 rockets) drop from ammo crates (research/findings/104; task crates1).
// Only while Giant Clank is owned. Natively these items have no pickup: item_defs +0x3A (the pickup class) is -1 and item_price_table
// +0xE (the maximum) is 0, so spawn_on_path makes nothing and the pickup never collects. Both fields are written here, every tick the
// vendor menu is closed (the vendor writes its own copies while it is open and puts them back when it closes, see shop.cpp).
// The drop rule matches the game's native ChooseDropItem (moby_drops_and_death.c:49-118): shortfall weapons first (uniform across all
// owned ammo-using weapons below max, including GC Blast and GC Rockets); only when every weapon is full, uniform across all stocked weapons.
// MIT licensed.
#include <array>
#include <cstdio>
#include <cstdlib>
#include <algorithm>
#include <cstring>
#include <random>
#include <vector>

#include "gcmod.hpp"
#include "ammo_view.hpp"

namespace gcmod::crates {
namespace {

constexpr std::uint32_t kAmmoCrateClass = 0x1FF;   // MOBY_CLASS_AMMO_CRATE (games/rac1 decomp enums/moby_class.h)
constexpr std::uint32_t kExplosiveCrateClass = 0x1F9;   // MOBY_CLASS_OOM_OOM_BOX: the explosive crate (crate_update, morphoray_chicken_and_drones.c; NTSC-U's twin has the same class)
constexpr int kItemCannon = 0;
constexpr int kItemRockets = 1;
constexpr int kClassCannon = 1438;                 // ryno_ammo: the pickup of item 0 (item_defs +0x3A)
constexpr int kClassRockets = 204;                 // devestator_ammo: the pickup of item 1
// the pickup amounts (item_price_table +0xC) are S.crate_cannon (the R.Y.N.O.'s own, 1) and S.crate_rockets (the Devastator's own, 2); S.crate_every: 0 = no Giant Clank drops, above 0 = the game's own shortfall-first drop rule (see choose_drop)
constexpr int kOffDefClass = 0x3A;                 // item_defs record: pickup class (s16)
constexpr int kOffPriceAmount = 0xC;               // item_price_table record: pickup amount (u16)
constexpr int kOffDefMsgMany = 0x34;               // item_defs record: the pickup's dialogue message when more than one is collected (s16; the same on PAL and NTSC-U)
constexpr int kOffDefMsgOne = 0x36;                // item_defs record: the message when one is collected (s16)
constexpr int kOffPriceMax = 0xE;                  // item_price_table record: maximum held (u16), 0 = no pickup is ever collected
constexpr int kOffMobyOclass = 0xA6;               // struct Moby oclass (s16)

int g_breaks = 0;          // ammo-crate breaks seen while Giant Clank is owned
bool g_applied = false;    // the two records were written (so they are put back when the ability is no longer owned)
int g_tick = 0;
std::vector<int> g_hit;    // developers (GC_DEBUG_CRATEKILL): the crates hit so far
int g_kill_tick = 0;
int g_last_count[2] = {-1, -1};
int g_last_ammo[2] = {-1, -1};

struct Rec { int item, cls, amount, max; };
std::array<Rec, 2> recs() { return {{{kItemCannon, kClassCannon, S.crate_cannon, S.max_cannon}, {kItemRockets, kClassRockets, S.crate_rockets, S.max_rockets}}}; }

bool debug() { return dev_env("GC_DEBUG_CRATES") != nullptr; }

// The collection's message ("Got N ... ammo") is the game's own text, named by the two message fields of the item's record: items 0 and 1 have none, so the game
// prints its fallback ("Paradox: This message does not exist"). They get the mod's ids (kPickupMsgBase...): the hook answers with the game's own text of the donor
// ammunition (the R.Y.N.O.'s for the blast, the Devastator's for the rockets) naming our weapon, and the stock values come back when Giant Clank is not owned.
std::int16_t g_stock_msg[2][2] = {{-1, -1}, {-1, -1}};

std::uint32_t next_rng() {
    static bool seeded = false;
    static std::uint32_t state = 0;
    if (!seeded) {
        seeded = true;
        if (const char* env = dev_env("GC_DEBUG_CRATE_SEED")) {
            state = static_cast<std::uint32_t>(std::strtoul(env, nullptr, 0));
        } else if (dev_env("GC_PARITY")) {
            state = 0x51A7C0DEu;   // fixed seed so PAL and NTSC-U parity runs roll identically
        } else {
            std::random_device rd;
            state = rd();
        }
        if (state == 0) state = 0x9E3779B9u;
    }
    state ^= state << 13;
    state ^= state >> 17;
    state ^= state << 5;
    return state;
}

}  // namespace

void choose_drop(openrac::Mod& mod, std::uint32_t moby, std::uint32_t out_item, int count) {
    if (!W.owned || S.crate_every <= 0) return;
    const auto mem = mod.memory();
    static int calls = 0;
    if (debug() && calls++ < 40) mod.info("CRATES choose_drop call " + std::to_string(calls) + " moby 0x" + std::to_string(moby) + " class " + std::to_string(mem.read<std::int16_t>(moby + kOffMobyOclass)) + " count " + std::to_string(count));
    if (mem.read<std::uint16_t>(moby + kOffMobyOclass) != kAmmoCrateClass) return;   // enemies drop ammunition too: only crates
    ++g_breaks;

    // Native ChooseDropItem parity (moby_drops_and_death.c:49-118): count Ratchet's owned ammo-using weapons (k_nat) and how many
    // are below max (s_nat), then join Giant Clank's two ammo pools into the exact same uniform shortfall-first distribution.
    const openrac::gaddr price = mod.api().relocate_level_data(0, D.price_l0);
    int k_nat = 0, s_nat = 0;
    for (int id = 2; id < kItemGiantClank; ++id) {
        if (!mem.read<std::uint8_t>(D.owned + static_cast<openrac::gaddr>(id))) continue;
        const int cap = static_cast<int>(mem.read<std::uint16_t>(price + static_cast<openrac::gaddr>(id) * 0x18 + kOffPriceMax));
        if (cap <= 0) continue;
        ++k_nat;
        if (mem.read<std::int32_t>(D.ammo + static_cast<openrac::gaddr>(id) * 4) < cap) ++s_nat;
    }
    int gc_low[2];
    int gc_low_n = 0;
    if (ammo_count(mod, kItemCannon) < S.max_cannon) gc_low[gc_low_n++] = kItemCannon;
    if (ammo_count(mod, kItemRockets) < S.max_rockets) gc_low[gc_low_n++] = kItemRockets;

    int chosen = -1;
    if (gc_low_n > 0) {
        const std::uint32_t total = static_cast<std::uint32_t>(s_nat + gc_low_n);
        const std::uint32_t r = next_rng() % total;
        if (r < static_cast<std::uint32_t>(gc_low_n)) chosen = gc_low[r];
    } else if (s_nat == 0) {
        const std::uint32_t total = static_cast<std::uint32_t>(k_nat + 2);
        const std::uint32_t r = next_rng() % total;
        if (r < 2u) chosen = r == 0u ? kItemCannon : kItemRockets;
    }

    if (chosen < 0) {
        if (debug()) mod.info("CRATES break " + std::to_string(g_breaks) + " moby 0x" + std::to_string(moby) + ": kept native item " + std::to_string(mem.read<std::int32_t>(out_item)) + " (s_nat=" + std::to_string(s_nat) + " k_nat=" + std::to_string(k_nat) + " gc_low=" + std::to_string(gc_low_n) + ")");
        return;
    }
    mem.write<std::int32_t>(out_item, chosen);
    {   // the pickups of this break are Giant Clank's (their models are ammo_view's): the crate's position (moby +0x10) tells them from the game's own
        float at[3];
        for (int i = 0; i < 3; ++i) at[i] = mem.read<float>(moby + 0x10 + 4 * i);
        ammo_view_expect_drop(at);
    }
    if (debug()) mod.info("CRATES break " + std::to_string(g_breaks) + " moby 0x" + std::to_string(moby) + ": drops item " + std::to_string(chosen) + " (pickups " + std::to_string(count) + " s_nat=" + std::to_string(s_nat) + " k_nat=" + std::to_string(k_nat) + " gc_low=" + std::to_string(gc_low_n) + ")");
}

// Giant Clank breaks the crates his body walks into (playtest 9 wish). Every 4th tick the crates around him get a hit of the game's own (moby_hit,
// as the developers' crate kill does, which breaks them as a weapon hit would); each slot once. Bolt, nanotech, ammo, metal and explosive crates; the
// Oom-Oom box too now: it goes off at once as the game's own break (detonate_explosive_in_sphere below). findings/116c.
void walk_break(openrac::Mod& mod, float body_radius, float body_height) {
    static int s_tick = 0;
    static std::vector<int> s_done;
    static std::uint32_t s_loads = ~0u;
    const auto loads = mod.play_status().loads;
    if (loads != s_loads) {
        s_loads = loads;
        s_done.clear();
    }
    if (++s_tick % 4 != 0) return;
    openrac_pose hp{};
    hp.size = sizeof hp;
    if (!mod.hero_pose(hp)) return;
    const float reach = body_radius + 1.0f;   // the crate's own half size is about 1 (UNVERIFIED, findings/116c)
    for (const openrac_moby& m : mod.moby_list()) {
        if (m.oclass != 0x1F4 && m.oclass != 0x1F5 && m.oclass != 0x1F6 && m.oclass != static_cast<std::int32_t>(kExplosiveCrateClass) && m.oclass != static_cast<std::int32_t>(kAmmoCrateClass)) continue;
        if ((m.flags & OPENRAC_MOBY_DEAD) || m.state >= 0x80) continue;
        const float dx = m.position[0] - hp.position[0], dy = m.position[1] - hp.position[1], dz = m.position[2] - hp.position[2];
        if (dx * dx + dy * dy > reach * reach || dz < -2.5f || dz > body_height) continue;
        if (std::find(s_done.begin(), s_done.end(), m.slot) != s_done.end()) continue;
        if (s_done.size() > 64) s_done.erase(s_done.begin());
        openrac_hit h{};
        h.size = sizeof h;
        h.victim = m.slot;
        h.attacker = -1;
        h.mask = 0xFFFFFFFFu;
        h.damage = 100.0f;
        std::memcpy(h.position, m.position, sizeof h.position);
        const bool ok = mod.moby_hit(h);
        parity_note("crate moby_hit", ok);
        if (ok) s_done.push_back(m.slot);
        if (debug()) mod.info("CRATES walk hit slot " + std::to_string(m.slot) + " class " + std::to_string(m.oclass) + " ok " + std::to_string(ok ? 1 : 0));
    }
    detonate_explosive_in_sphere(mod, hp.position, reach, false);
}

// Forces any explosive crate (0x1F9) in radius to detonate on the next tick through the game's own crate_update -> break_crate(moby, 1, 0).
// If in state 1 and send_hit is true (e.g. Circle rockets whose kMaskRocket lacks 0x20000), sends a native hit with bit 0x20000.
// If already in state 5 (CRATE_STATE_DETONATION_COUNTDOWN), sets Moby.command (+0xBC, u8, identical on PAL/NTSC-U/Android) to 1.
void detonate_explosive_in_sphere(openrac::Mod& mod, const float c[3], float radius, bool send_hit) {
    const auto mem = mod.memory();
    const std::uint32_t hm = mem.read<std::uint32_t>(D.hero + 0x2080);
    const bool have_pool = hm != 0 && mod.moby_slot_of(hm) == 0;
    const float r2 = (radius + 1.0f) * (radius + 1.0f);
    for (const openrac_moby& m : mod.moby_list()) {
        if (m.oclass != static_cast<std::int32_t>(kExplosiveCrateClass) || (m.flags & OPENRAC_MOBY_DEAD)) continue;
        if (m.state != 1 && m.state != 5) continue;
        const float dx = m.position[0] - c[0], dy = m.position[1] - c[1], dz = m.position[2] - c[2];
        if (dx * dx + dy * dy + dz * dz > r2) continue;
        if (m.state == 1 && send_hit) {
            openrac_hit h{};
            h.size = sizeof h;
            h.victim = m.slot;
            h.attacker = -1;
            h.mask = 0x830000u;   // includes 0x20000 so crate_update sets state=5, command=1
            h.damage = 100.0f;
            std::memcpy(h.position, m.position, sizeof h.position);
            mod.moby_hit(h);
        } else if (m.state == 5 && have_pool) {
            const std::uint32_t addr = hm + static_cast<std::uint32_t>(m.slot) * 0x100u;
            if (mem.read<std::uint16_t>(addr + kOffMobyOclass) == kExplosiveCrateClass && mem.read<std::uint8_t>(addr + 0x20) == 5 &&
                mem.read<std::uint8_t>(addr + 0xBC) != 1) {
                mem.write<std::uint8_t>(addr + 0xBC, 1);
            }
        }
    }
}

void frame(openrac::Mod& mod) {
    ++g_tick;
    if (g_tick == 30 && dev_env("GC_DEBUG_AMMOZERO")) { while (spend_cannon(mod)) {} while (spend_rocket(mod)) {} }   // developers: empty counters (through the mod's own spending, so its mirror follows), so a pickup is collected (it is refused at the maximum)
    if (g_tick == 30 && dev_env("GC_DEBUG_FULLNAT")) {   // developers: top up every owned native ammo-using weapon to max so s_nat == 0 can be tested
        const openrac::gaddr pr = mod.api().relocate_level_data(0, D.price_l0);
        const auto m = mod.memory();
        for (int id = 2; id < kItemGiantClank; ++id) {
            if (!m.read<std::uint8_t>(D.owned + static_cast<openrac::gaddr>(id))) continue;
            const int cap = static_cast<int>(m.read<std::uint16_t>(pr + static_cast<openrac::gaddr>(id) * 0x18 + kOffPriceMax));
            if (cap > 0) m.write<std::int32_t>(D.ammo + static_cast<openrac::gaddr>(id) * 4, cap);
        }
    }
    if (dev_env("GC_DEBUG_CRATEKILL") && ++g_kill_tick >= std::atoi(dev_env("GC_DEBUG_CRATEKILL"))) {   // developers: break the first ammo crate
        g_kill_tick = 0;
        for (const openrac_moby& m : mod.moby_list())   // a hit of the game's own (moby_hit, 100 damage): the crate breaks as it does when hit; each crate once
            if (m.oclass == static_cast<std::int32_t>(kAmmoCrateClass) && !(m.flags & OPENRAC_MOBY_DEAD) && std::find(g_hit.begin(), g_hit.end(), m.slot) == g_hit.end()) {
                g_hit.push_back(m.slot);
                openrac_hit h{};
                h.size = sizeof h;
                h.victim = m.slot;
                h.attacker = -1;
                h.mask = 0xFFFFFFFFu;
                h.damage = 100.0f;
                std::memcpy(h.position, m.position, sizeof h.position);
                const bool ok = mod.moby_hit(h);
                parity_note("crate moby_hit", ok);
                if (debug()) mod.info("CRATES hit slot " + std::to_string(m.slot) + " state " + std::to_string(m.state) + " ok " + std::to_string(ok ? 1 : 0));
                break;
            }
    }
    ammo_view_tick(mod, W.owned);   // the crate drops' models
    if (dev_env("GC_DEBUG_NEARMOBYS") && g_tick % (std::atoi(dev_env("GC_DEBUG_NEARMOBYS")) > 1 ? std::atoi(dev_env("GC_DEBUG_NEARMOBYS")) : 200) == 0) {   // GC_DEBUG_NEARMOBYS=N: every N ticks   // developers: the mobys within 60 of the hero (class, slot, position)
        float h[3];
        for (int i = 0; i < 3; ++i) h[i] = mod.memory().read<float>(D.hero + 0x80 + 4 * i);
        std::string t = "NEARMOBYS tick " + std::to_string(g_tick) + " hero " + std::to_string(h[0]) + "," + std::to_string(h[1]) + "," + std::to_string(h[2]) + ":";
        for (const openrac_moby& m : mod.moby_list()) {
            const float dx = m.position[0] - h[0], dy = m.position[1] - h[1], dz = m.position[2] - h[2];
            if (dx * dx + dy * dy + dz * dz < 3600.0f) t += " [" + std::to_string(m.oclass) + " s" + std::to_string(m.slot) + " " + std::to_string(static_cast<int>(m.position[0])) + "," + std::to_string(static_cast<int>(m.position[1])) + "," + std::to_string(static_cast<int>(m.position[2])) + "]";
        }
        mod.info(t);
    }
    // The vendor menu owns these records while it is open (shop.cpp); outside it, they are kept as the ability needs them.
    if (vendor_menu_open(mod, nullptr)) return;
    if (dev_env("GC_DEBUG_CRATEGO") && W.owned) {   // developers: GC_DEBUG_CRATEGO=<class> stands Ratchet on the first pickup of that class, so the game's own pickup collects it
        static std::vector<int> s_seen;
        const int want = std::atoi(dev_env("GC_DEBUG_CRATEGO"));
        for (const openrac_moby& m : mod.moby_list()) {
            if ((m.oclass != kClassCannon && m.oclass != kClassRockets) || (want > 1 && m.oclass != want) || (m.flags & OPENRAC_MOBY_DEAD) || m.state >= 0x80) continue;
            const float off = dev_env("GC_DEBUG_CRATEOFF") ? static_cast<float>(std::atof(dev_env("GC_DEBUG_CRATEOFF"))) : 0.0f;   // developers: stand this far (x) from the pickup, to look at it
            for (int i = 0; i < 3; ++i) mod.memory().write<float>(D.hero + 0x80 + 4 * i, m.position[i] + (i == 0 ? off : 0.0f));
            if (std::find(s_seen.begin(), s_seen.end(), m.slot) == s_seen.end()) {
                s_seen.push_back(m.slot);
                mod.info("CRATES go to pickup slot " + std::to_string(m.slot) + " class " + std::to_string(m.oclass) + " at " + std::to_string(m.position[0]) + " " + std::to_string(m.position[1]) + " " + std::to_string(m.position[2]));
            }
            break;
        }
    }
    const openrac::gaddr defs = mod.api().relocate_level_data(0, D.defs_l0);
    const openrac::gaddr price = mod.api().relocate_level_data(0, D.price_l0);
    const auto mem = mod.memory();
    if (dev_env("GC_DEBUG_PRICEPROBE") && (g_tick == 30 || g_tick % 600 == 0)) {   // developers: the maximum and the ammunition counter of every item
        std::string t = "PRICEPROBE tick " + std::to_string(g_tick) + " (item:max/count):";
        for (int i = 0; i < 40; ++i) t += " " + std::to_string(i) + ":" + std::to_string(mem.read<std::uint16_t>(price + i * 0x18 + kOffPriceMax)) + "/" + std::to_string(mem.read<std::int32_t>(D.ammo + i * 4));
        mod.info(t);
    }
    if (W.owned) {
        for (const Rec& r : recs()) {
            mem.write<std::int16_t>(defs + r.item * 0x4C + kOffDefClass, static_cast<std::int16_t>(r.cls));
            mem.write<std::uint16_t>(price + r.item * 0x18 + kOffPriceAmount, static_cast<std::uint16_t>(r.amount));
            mem.write<std::uint16_t>(price + r.item * 0x18 + kOffPriceMax, static_cast<std::uint16_t>(r.max));
            if (!g_applied) {   // the stock messages, kept to give back
                g_stock_msg[r.item][0] = mem.read<std::int16_t>(defs + r.item * 0x4C + kOffDefMsgMany);
                g_stock_msg[r.item][1] = mem.read<std::int16_t>(defs + r.item * 0x4C + kOffDefMsgOne);
            }
            mem.write<std::int16_t>(defs + r.item * 0x4C + kOffDefMsgMany, static_cast<std::int16_t>(kPickupMsgBase + r.item * 2));   // the mod's message ids (ticker_before gives the donor's text with our weapon name)
            mem.write<std::int16_t>(defs + r.item * 0x4C + kOffDefMsgOne, static_cast<std::int16_t>(kPickupMsgBase + r.item * 2 + 1));
        }
        if (!g_applied && debug()) mod.info("CRATES records written: class 0 " + std::to_string(mem.read<std::int16_t>(defs + kItemCannon * 0x4C + kOffDefClass)) + " class 1 " + std::to_string(mem.read<std::int16_t>(defs + kItemRockets * 0x4C + kOffDefClass)));
        g_applied = true;
    } else if (g_applied) {   // the ability is not owned (a save without it): the stock values (no pickup, no maximum)
        for (const Rec& r : recs()) {
            mem.write<std::int16_t>(defs + r.item * 0x4C + kOffDefClass, -1);
            mem.write<std::uint16_t>(price + r.item * 0x18 + kOffPriceAmount, 0);
            mem.write<std::uint16_t>(price + r.item * 0x18 + kOffPriceMax, 0);
            mem.write<std::int16_t>(defs + r.item * 0x4C + kOffDefMsgMany, g_stock_msg[r.item][0]);
            mem.write<std::int16_t>(defs + r.item * 0x4C + kOffDefMsgOne, g_stock_msg[r.item][1]);
        }
        g_applied = false;
    }
    if (!debug()) return;
    // Developers: the pickups of the two classes in the level (spawn), and the game's own ammunition counters (collection).
    int count[2] = {0, 0};
    for (const openrac_moby& m : mod.moby_list()) {
        if (m.oclass == kClassCannon && !(m.flags & OPENRAC_MOBY_DEAD)) ++count[0];
        if (m.oclass == kClassRockets && !(m.flags & OPENRAC_MOBY_DEAD)) ++count[1];
    }
    for (int k = 0; k < 2; ++k) {
        const int ammo = mem.read<std::int32_t>(D.ammo + recs()[k].item * 4);
        if (count[k] != g_last_count[k] || ammo != g_last_ammo[k]) {
            mod.info("CRATES tick " + std::to_string(g_tick) + " item " + std::to_string(recs()[k].item) + ": pickups in level " + std::to_string(count[k]) + " (was " + std::to_string(g_last_count[k]) + "), ammo counter " + std::to_string(ammo) + " (was " + std::to_string(g_last_ammo[k]) + ")");
            g_last_count[k] = count[k];
            g_last_ammo[k] = ammo;
        }
    }
}

}  // namespace gcmod::crates
