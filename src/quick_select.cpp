// Keeps the in-play Quick Select showing what the player put on it.
//
// Registering a weapon (rac1_weapon_register) turns on OpenRAC's paging of the Quick Select ring. That paging (launcher 1.2.0) also adds every
// owned stock weapon, and the Taunter, that is not on the ring: into its empty slots first, then on further pages, where the player cannot remove
// them. The mod's hooks run inside the paging's, so they see the page it built for this call and blank those slots. Giant Clank stays. With a
// launcher that no longer adds them there is nothing to blank.
#include <algorithm>
#include <array>
#include <cstdint>

#include "gcmod.hpp"

namespace gcmod {
namespace {

constexpr int kSlots = 8;
constexpr openrac::gaddr kSlotSize = 0x1C, kSlotIcon = 0x00, kSlotItem = 0x18, kFocus = 0x74;
// The stock items OpenRAC 1.2.0 adds to the ring by itself.
constexpr std::array<std::int32_t, 15> kAdded{9, 10, 11, 13, 14, 15, 16, 17, 18, 19, 20, 21, 23, 24, 25};

std::array<std::int32_t, kSlots> g_layout{};   // the player's own eight, as of the last update
bool g_have_layout = false;

openrac::gaddr page_slots(openrac::Mod& mod) {
    const auto mem = mod.memory();
    const auto table = mem.read<std::uint32_t>(mod.relocate_level(0, D.wheel_table));
    return table != 0 ? static_cast<openrac::gaddr>(mem.read<std::uint32_t>(table)) : 0;
}

// Blanks the slots holding an item the player did not put there. Returns which slots it blanked, one bit each.
unsigned blank_added(openrac::Mod& mod, openrac::gaddr slots, bool drawing) {
    const auto mem = mod.memory();
    unsigned blanked = 0;
    for (int i = 0; i < kSlots; ++i) {
        const openrac::gaddr slot = slots + static_cast<openrac::gaddr>(i) * kSlotSize;
        const auto item = mem.read<std::int32_t>(slot + kSlotItem);
        if (std::find(kAdded.begin(), kAdded.end(), item) == kAdded.end()) continue;
        if (std::find(g_layout.begin(), g_layout.end(), item) != g_layout.end()) continue;
        mem.write<std::int32_t>(slot + kSlotItem, 0);
        mem.write<std::int32_t>(slot + kSlotIcon, 0);
        // While it draws a further page, the paging has that page's items in the layout array (the ammunition counter reads it) and puts the
        // player's back afterwards: the blanked one must go from there too.
        const openrac::gaddr id = D.layout + static_cast<openrac::gaddr>(i) * 4;
        if (drawing && mem.read<std::int32_t>(id) == item) mem.write<std::int32_t>(id, 0);
        blanked |= 1u << i;
    }
    return blanked;
}

}  // namespace

void quick_select_update(openrac::Mod& mod, std::uint32_t selector) {
    const auto mem = mod.memory();
    for (int i = 0; i < kSlots; ++i) g_layout[static_cast<std::size_t>(i)] = mem.read<std::int32_t>(D.layout + static_cast<openrac::gaddr>(i) * 4);
    g_have_layout = true;
    const openrac::gaddr slots = page_slots(mod);
    if (slots == 0) return;
    const unsigned blanked = blank_added(mod, slots, false);
    // A page turn puts the focus on the page's first item: move it on if that one was just blanked.
    const auto focus = mem.read<std::int32_t>(selector + kFocus);
    static int last_page_key = -1;
    int key = 0;
    for (int i = 0; i < kSlots; ++i) key = key * 41 + mem.read<std::int32_t>(slots + static_cast<openrac::gaddr>(i) * kSlotSize + kSlotItem);
    if (key != last_page_key && focus >= 0 && focus < kSlots && (blanked & (1u << focus))) {
        for (int i = 0; i < kSlots; ++i)
            if (mem.read<std::int32_t>(slots + static_cast<openrac::gaddr>(i) * kSlotSize + kSlotItem) != 0) {
                mem.write<std::int32_t>(selector + kFocus, i);
                break;
            }
    }
    last_page_key = key;
}

void quick_select_draw(openrac::Mod& mod) {
    if (!g_have_layout) return;
    const openrac::gaddr slots = page_slots(mod);
    if (slots != 0) blank_added(mod, slots, true);
}

}  // namespace gcmod
