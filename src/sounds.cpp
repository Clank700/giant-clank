// Giant Clank's sounds (see sounds.hpp). The game's own voice route (findings 88):
//  - the level-15 sound definitions of class 419 (sounds 221..229: the class sound k is bank id 221 + k) and of class 0x100
//    (the missile: sound 0 is bank id 210) are parsed from the disc's core data as the port's loader does
//    (port/assets/sound/level_sounds_rac1.cpp parse_level_sounds_rac1; a definition is the game's 0x20-byte SoundDef, sound.c:186-196);
//  - the level's sound bank is loaded by the game's own loader (snd_BankLoadByLoc, func_0012E060), which the port answers
//    from the disc image (openrac_sound_load_bank_from_disc);
//  - the definitions are copied into game memory from the game's own allocator (_malloc_r, func_00114920, on the reent pointer
//    at _impure_ptr, D_0012F86C), and each definition takes the bank handle (+0x1C, as the game's loader writes it);
//  - a sound starts with the game's own allocate_voice_slot (func_0022EB08, sound.c:722) with the arguments of Moby_PlaySound
//    (flags 0, volume 0x400); the game's sound_update then computes the volume, pan and pitch bend and plays the sound.
// Time units (findings 02b, section 4):
//  - The sequence triggers are stored in key (frame) units: the findings' "@" column, e.g. seq 3 run: 0.5 and 12 of 23 frames.
//    Frame counts: 14, 28, 23, 23, 77, 9, 11, 12, 9, 13, 13, 15, 7 (clips 0..12, the findings' "frames" column).
//    A key below the frame count is consistent with this for every row (checked by eye, not by re-running the tool).
//  - The findings' "tick" column (60/s) is kept in the table. For rate-override sequences it equals key / rate_override
//    (checked on all 8 such triggers: seq 3 0.5/0.25=2, 12/0.25=48; seq 8 0.5/0.333=1.5, 4/0.333=12; seq 12 1.75/0.125=14;
//    seq 4 rate 1: 8, 10, 40). For rate-0 sequences the tick column does not follow from the key times alone (it depends on
//    per-key durations not in the findings), so playback does not use it.
//  - Playback maps a key to clip time as key / keys * clip_duration, so the clip's full length spans the disc sequence.
//    The mod's model clip number must equal the sequence number (kClipDeath = 7 is hero state 0x62 = sequence 7).
#include "sounds.hpp"

#include <cstdint>
#include <cstring>
#include <cmath>
#include <filesystem>
#include <fstream>
#include <map>
#include <string>
#include <system_error>
#include <vector>

#include "assets/disc.hpp"
#include "assets/snd.hpp"
#include "assets/wad.hpp"
#include "gcmod.hpp"

namespace gcmod {
namespace {
namespace fs = std::filesystem;

constexpr int kLevel = 15;                        // Quartu: Giant Clank's level sound bank and class sound definitions
constexpr int kClass419 = 0x1A3;                  // Giant Clank's moby class: its sounds are bank ids 221 + k (k = class sound)
constexpr int kClassTimedPad = 0x376;             // the timed-activation pad: sound 0 is its tick, sound 2 its expiry (doors_and_bridges.c:137-140)
constexpr int kClassMissile = 0x100;              // the missile class: sound 0 is bank id 210
constexpr int kClips = 13;
constexpr std::uint32_t kDefSize = 0x20;          // a sound definition: 0x20 bytes (sound.c:186-196)
constexpr int kVoiceVolume = 0x400;               // Moby_PlaySound's volume argument to allocate_voice_slot (sound.c:862)
constexpr openrac::gaddr kHeroMoby = 0x2080;      // g_hero.moby (mod.cpp:443)
//  kImpurePtr: D.impure_ptr   // _impure_ptr (names/executable.h): the newlib reent pointer

// The game's routines, by their PAL names (decomp include/names): the calls take guest addresses and integers as they are.
using BankLoadFn = std::uint32_t (*)(int sector, int offset);   // snd_BankLoadByLoc (func_0012E060)
using MallocFn = std::uintptr_t (*)(std::uintptr_t reent, std::uintptr_t size);   // _malloc_r (func_00114920)
using AllocVoiceFn = int (*)(std::uintptr_t def, int flags, std::uintptr_t moby, std::uintptr_t position, int volume);   // allocate_voice_slot (func_0022EB08)

struct Row {
    int frames;
    int count;
    Trigger t[4];
};

// Clip 0..12, from findings 02b section 4 (the trigger table). Bank = 221 + class sound k.
const Row kRows[kClips] = {
    /* 0  idle      */ {14, 0, {}},
    /* 1  (none)    */ {28, 4, {{10.0f, 124, 228}, {10.75f, 130, 227}, {14.75f, 166, 228}, {20.125f, 226, 228}}},
    /* 2  (none)    */ {23, 0, {}},
    /* 3  run       */ {23, 2, {{0.5f, 2, 223}, {12.0f, 48, 224}}},
    /* 4  circle wait */ {77, 3, {{8.0f, 8, 228}, {10.0f, 10, 229}, {40.0f, 40, 223}}},
    /* 5  fall      */ {9, 0, {}},
    /* 6  hurt      */ {11, 2, {{3.5f, 8, 225}, {4.0f, 10, 228}}},
    /* 7  death     */ {12, 1, {{1.5f, 7, 222}}},
    /* 8  circle    */ {9, 2, {{0.5f, 1.5f, 226}, {4.0f, 12, 226}}},
    /* 9  square 1  */ {13, 3, {{2.5f, 18, 229}, {3.0f, 20, 223}, {6.0f, 32, 224}}},
    /* 10 square 2  */ {13, 3, {{2.5f, 18, 229}, {3.0f, 20, 224}, {6.0f, 32, 223}}},
    /* 11 square 3  */ {15, 3, {{6.0f, 26, 229}, {7.5f, 30, 223}, {10.0f, 40, 224}}},
    /* 12 triangle  */ {7, 0, {}},   // (its voice is played by the attack itself at 35 ticks after the press, as the game's trace shows: findings/39)
};

const Row* row_of(int clip) {
    return (clip >= 0 && clip < kClips) ? &kRows[clip] : nullptr;
}

// bank id -> game address of its sound definition (in game memory, once loaded)
std::map<int, openrac::gaddr> g_def_of_bank;
bool g_ready = false;
std::map<std::uint32_t, int> g_transform_audio;
std::uint32_t g_transform_voice = 0;
int g_pad_tick = -1, g_pad_expiry = -1;   // bank ids of the timed pad's sounds (-1: not loaded)

// Little-endian reads from the disc bytes, checked: false when the read would leave the buffer.
bool rd(const std::vector<std::uint8_t>& b, std::size_t at, std::size_t n) {
    return at <= b.size() && n <= b.size() - at;
}
bool rd_s32(const std::vector<std::uint8_t>& b, std::size_t at, std::int32_t& v) {
    if (!rd(b, at, 4)) return false;
    v = static_cast<std::int32_t>(b[at] | (b[at + 1] << 8) | (b[at + 2] << 16) | (static_cast<std::uint32_t>(b[at + 3]) << 24));
    return true;
}
bool rd_s16(const std::vector<std::uint8_t>& b, std::size_t at, std::int32_t& v) {
    if (!rd(b, at, 2)) return false;
    v = static_cast<std::int16_t>(b[at] | (b[at + 1] << 8));
    return true;
}

// The class's sound definitions, as the game's loader builds them (port/assets/sound/level_sounds_rac1.cpp). The core
// index's remap block (its offset at +0x70) holds, per class c, {s16 offset, s16 count} at remap + 8 + 4c; the class's
// bank ids are u16 at remap + offset + 4k. The class's blob (its offset in the core data, from the class table at +0x18:
// count, then the table of 0x20-byte entries {s32 offset, s32 class number}) holds its definitions: the count at +0x0D,
// the pointer at +0x28 (blob-relative). Definition j is the class sound j: its index (+0x1A) becomes its bank id.
bool class_defs(const std::vector<std::uint8_t>& idx, const std::vector<std::uint8_t>& core, int o_class,
                std::vector<std::uint8_t>& out, std::vector<int>& ids, std::string& err) {
    std::int32_t remap = 0, count = 0, table = 0;
    if (!rd_s32(idx, 0x70, remap) || remap <= 0) { err = "no sound remap in the core index"; return false; }
    if (!rd_s32(idx, 0x18, count) || !rd_s32(idx, 0x1C, table) || count < 0) { err = "no moby class table"; return false; }
    for (std::int32_t c = 0; c < count; ++c) {
        std::int32_t blob = 0, oc = 0;
        const std::size_t entry = static_cast<std::size_t>(table) + 32u * static_cast<std::size_t>(c);
        if (!rd_s32(idx, entry, blob) || !rd_s32(idx, entry + 4, oc)) { err = "class table cut short"; return false; }
        if (oc != o_class) continue;
        std::int32_t off = 0, n = 0;
        const std::size_t at = static_cast<std::size_t>(remap) + 8u + 4u * static_cast<std::size_t>(c);
        if (!rd_s16(idx, at, off) || !rd_s16(idx, at + 2, n) || off < 0 || n <= 0) { err = "class has no sound remap"; return false; }
        ids.clear();
        for (std::int32_t k = 0; k < n; ++k) {
            const std::size_t u = static_cast<std::size_t>(remap) + static_cast<std::size_t>(off) + 4u * static_cast<std::size_t>(k);
            std::int32_t id = 0;
            if (!rd_s16(idx, u, id)) { err = "sound remap cut short"; return false; }
            ids.push_back(static_cast<std::uint16_t>(id));
        }
        std::int32_t defs = 0, ptr = 0;
        if (blob <= 0 || !rd(core, static_cast<std::size_t>(blob), 0x2C)) { err = "class blob outside the core data"; return false; }
        defs = core[static_cast<std::size_t>(blob) + 0x0D];
        if (!rd_s32(core, static_cast<std::size_t>(blob) + 0x28, ptr) || ptr <= 0 || defs == 0) { err = "class has no sound definitions"; return false; }
        if (defs != n) { err = "class definitions and remap ids differ"; return false; }
        const std::size_t first = static_cast<std::size_t>(blob) + static_cast<std::size_t>(ptr);
        if (!rd(core, first, static_cast<std::size_t>(defs) * kDefSize)) { err = "class definitions cut short"; return false; }
        out.assign(core.begin() + static_cast<std::ptrdiff_t>(first), core.begin() + static_cast<std::ptrdiff_t>(first + static_cast<std::size_t>(defs) * kDefSize));
        for (std::int32_t j = 0; j < defs; ++j) {
            const std::size_t d = static_cast<std::size_t>(j) * kDefSize;
            const auto id = static_cast<std::uint16_t>(ids[static_cast<std::size_t>(j)]);
            out[d + 0x1A] = static_cast<std::uint8_t>(id & 0xFF);       // sound_index (+0x1A): the bank's sound id
            out[d + 0x1B] = static_cast<std::uint8_t>(id >> 8);
        }
        return true;
    }
    err = "class " + std::to_string(o_class) + " is not in the level's class table";
    return false;
}

// Plays a definition in game memory through the game's own voice allocation. A hero's sound is owned by the hero's moby (the
// game's sequence triggers pass the hero); a sound at a point has no moby, and the game reads the point it is given.
void play(openrac::Mod& mod, int bank_id, const float* pos) {
    if (!g_ready) return;
    const auto it = g_def_of_bank.find(bank_id);
    if (it == g_def_of_bank.end()) return;
    auto alloc = reinterpret_cast<AllocVoiceFn>(mod.api().function(mod.version() == "ntsc" ? "FUN_0022d7f0" : "func_0022EB08"));
    parity_note("game sound play", alloc != nullptr);
    if (!alloc) return;
    lag::Scope lag_play("sound_play " + std::to_string(bank_id));
    if (dev_env("GC_DEBUG_SOUNDS") != nullptr) mod.info("sounds: play bank id " + std::to_string(bank_id));
    const auto mem = mod.memory();
    if (pos == nullptr) {
        const auto hero = mem.read<std::uint32_t>(D.hero + kHeroMoby);
        if (hero == 0) return;
        alloc(static_cast<std::uintptr_t>(it->second), 0, static_cast<std::uintptr_t>(hero), 0, kVoiceVolume);
        return;
    }
    // The game's removal passes the missile moby, and a moby's voice sits 1 unit above it (allocate_voice_slot, sound.c:793-795);
    // an explicit position is copied as it is (sound.c:797), so the 1 unit is added here.
    const float at[3] = {pos[0], pos[1], pos[2] + 1.0f};
    openrac::StackFrame room(mod, 16);   // the game copies the point at once: the room need only live for the call
    for (openrac::gaddr k = 0; k < 3; ++k) mem.write<float>(room.address() + 4 * k, at[k]);
    mem.write<float>(room.address() + 12, 0.0f);
    if (dev_env("GC_DEBUG_SOUNDS") != nullptr) {   // dev log: the point's distance from the camera (camera_position, decomp D_00187180), which the game's volume formula reads
        const openrac::gaddr cam = mod.relocate(D.camera_pos);
        float d2 = 0.0f;
        for (openrac::gaddr k = 0; k < 3; ++k) {
            const float e = at[k] - mem.read<float>(cam + 4 * k);
            d2 += e * e;
        }
        mod.info("sounds: point sound " + std::to_string(bank_id) + " at distance " + std::to_string(std::sqrt(d2)) + " from the camera");
    }
    alloc(static_cast<std::uintptr_t>(it->second), 0, 0, static_cast<std::uintptr_t>(room.address()), kVoiceVolume);
}

}  // namespace

void sounds_init(openrac::Mod& mod, const std::string& plugin_dir, const std::string& data_dir) {
    (void)plugin_dir;
    g_ready = false;
    if (!D.sounds) return;   // the NTSC-U disc: the sound layout is not verified (logged once at load)
    g_def_of_bank.clear();
    g_pad_tick = g_pad_expiry = -1;
    const fs::path disc_path = fs::path(data_dir) / "iso_data" / "rac1" / "disc.iso";
    std::error_code ec;
    if (!fs::exists(disc_path, ec)) {
        mod.warn("sounds: no disc image at " + disc_path.string() + "; Giant Clank's sounds are off");
        return;
    }
    gcassets::Disc disc;
    gcassets::Level lv;
    std::string err;
    std::vector<std::uint8_t> idx, raw, core, d419, d256;
    std::vector<int> ids419, ids256;
    if (!disc.Open(disc_path.string(), err) || !disc.ReadLevel(kLevel, lv, err) || !disc.ReadBlob(lv, lv.core_index, idx, err) ||
        !disc.ReadBlob(lv, lv.core_data, raw, err) || !gcassets::WadDecompressIfWad(raw, core, err) ||
        !class_defs(idx, core, kClass419, d419, ids419, err) || !class_defs(idx, core, kClassMissile, d256, ids256, err)) {
        mod.warn("sounds: " + err + "; Giant Clank's sounds are off");
        return;
    }
    // The level's sound bank: the game's own loader, at the bank's place on the disc (the same sector and offset rule the
    // game's loader uses: sector * 2048 + offset).
    auto bank_load = reinterpret_cast<BankLoadFn>(mod.api().function(gcmod::fname("func_0012E060")));
    const std::uint32_t bank = bank_load ? bank_load(static_cast<int>(lv.data_sector), static_cast<int>(lv.sound_bank.offset)) : 0;
    if (bank == 0) {
        mod.warn("sounds: the sound bank did not load (no sound output, or no game bank loader); Giant Clank's sounds are off");
        return;
    }
    // The definitions: copied into game memory from the game's own allocator, one block for both classes.
    auto malloc_r = reinterpret_cast<MallocFn>(mod.api().function(gcmod::fname("func_00114920")));
    if (!malloc_r) {
        mod.warn("sounds: no game allocator; Giant Clank's sounds are off");
        return;
    }
    const auto mem = mod.memory();
    const std::uintptr_t reent = mem.read<std::uint32_t>(D.impure_ptr);
    const std::uintptr_t total = (ids419.size() + ids256.size()) * kDefSize;
    // The game's allocator; NTSC-U: the port's build skips malloc_extend_top (hostgen.json "skip"), so the game's heap never grows and _malloc_r answers 0.
    // The blocks then come from the game's own _sbrk_r (what malloc_extend_top calls for more heap), carved from one chunk, never freed (the definitions
    // live as long as the mod).
    static std::uintptr_t pool = 0, pool_left = 0;
    const auto alloc = [&](std::uintptr_t bytes) -> std::uintptr_t {
        std::uintptr_t got = malloc_r(reent, bytes);
        if (got != 0 || mod.version() != "ntsc") return got;
        bytes = (bytes + 15u) & ~static_cast<std::uintptr_t>(15u);
        if (pool_left < bytes) {
            const auto sbrk_r = reinterpret_cast<std::uint32_t (*)(std::uint32_t, std::int32_t)>(mod.api().function("_sbrk_r"));
            if (!sbrk_r) return 0;
            const std::uint32_t p = sbrk_r(static_cast<std::uint32_t>(reent), 0x400);
            if (p == 0 || p == 0xFFFFFFFFu) return 0;
            pool = p; pool_left = 0x400;
        }
        got = pool; pool += bytes; pool_left -= bytes;
        return got;
    };
    const std::uintptr_t block = alloc(total);
    if (block == 0) {
        mod.warn("sounds: the game's allocator gave no room; Giant Clank's sounds are off");
        return;
    }
    const auto base = static_cast<openrac::gaddr>(block & 0xFFFFFFFFu);
    std::vector<std::uint8_t> all = d419;
    all.insert(all.end(), d256.begin(), d256.end());
    std::vector<int> ids = ids419;
    ids.insert(ids.end(), ids256.begin(), ids256.end());
    for (std::size_t j = 0; j < ids.size(); ++j) {
        const openrac::gaddr def = base + static_cast<openrac::gaddr>(j * kDefSize);
        for (std::uint32_t k = 0; k < kDefSize; ++k) mem.write<std::uint8_t>(def + k, all[j * kDefSize + k]);
        mem.write<std::uint32_t>(def + 0x1C, bank);   // bank_handle: the game's loader writes it after the bank loads
        g_def_of_bank[ids[j]] = def;
    }
    // The timed-activation pad's sounds (class 0x376, findings/116a): sound 0 is its tick, 2 its expiry. Only some levels carry the class
    // (a census of the PAL disc: 7 and 12), so the sound bank of the first of them is loaded as well, and the definitions take its handle.
    for (const int pad_level : {7, 12}) {
        gcassets::Level lp;
        std::vector<std::uint8_t> ip, rp, cp, dp;
        std::vector<int> idp;
        std::string ep;
        if (!disc.ReadLevel(pad_level, lp, ep) || !disc.ReadBlob(lp, lp.core_index, ip, ep) || !disc.ReadBlob(lp, lp.core_data, rp, ep) ||
            !gcassets::WadDecompressIfWad(rp, cp, ep) || !class_defs(ip, cp, kClassTimedPad, dp, idp, ep) || idp.size() < 3) continue;
        const std::uint32_t pad_bank = bank_load(static_cast<int>(lp.data_sector), static_cast<int>(lp.sound_bank.offset));
        const std::uintptr_t pad_block = pad_bank != 0 ? alloc(idp.size() * kDefSize) : 0;
        if (pad_block == 0) continue;
        const auto pbase = static_cast<openrac::gaddr>(pad_block & 0xFFFFFFFFu);
        for (std::size_t j = 0; j < idp.size(); ++j) {
            const openrac::gaddr def = pbase + static_cast<openrac::gaddr>(j * kDefSize);
            for (std::uint32_t k = 0; k < kDefSize; ++k) mem.write<std::uint8_t>(def + k, dp[j * kDefSize + k]);
            mem.write<std::uint32_t>(def + 0x1C, pad_bank);
            g_def_of_bank[idp[j]] = def;
        }
        g_pad_tick = idp[0];
        g_pad_expiry = idp[2];
        mod.info("sounds: the timed pad's sounds from level " + std::to_string(pad_level) + " (tick " + std::to_string(g_pad_tick) + ", expiry " + std::to_string(g_pad_expiry) + ")");
        break;
    }
    g_ready = true;
    mod.info("sounds: level " + std::to_string(kLevel) + " bank " + std::to_string(bank) + ", " + std::to_string(ids.size()) +
             " definitions at " + std::to_string(base));
}

int sounds_pad_tick() { return g_pad_tick; }
int sounds_pad_expiry() { return g_pad_expiry; }

void sounds_suppress_ratchet_hurt(openrac::Mod& mod) {
    if (D.hurt_pool == 0) return;
    const auto mem = mod.memory();
    constexpr int hurt_state = 0x16;
    constexpr int hurt_sequence = 0x10;
    if (mem.read<std::int32_t>(D.hero + 0x2084) != hurt_state) return;
    const auto hero = mem.read<openrac::gaddr>(D.hero + kHeroMoby);
    if (!hero || mem.read<std::uint16_t>(hero + 0xA6) != 0 ||
        mem.read<std::uint8_t>(hero + 0x52) != hurt_sequence) return;

    // These two voices are queued by Ratchet's hurt animation after the
    // health hook. Stop only his pending hurt voices before sound_update.
    const auto first = mod.relocate(D.hurt_pool) + 0x70;
    for (int i = 0; i < 30; ++i) {
        const auto slot = first + i * 0x70;
        if (mem.read<std::uint8_t>(slot + 4) != 7 || mem.read<openrac::gaddr>(slot + 0x18) != hero) continue;
        const int sound = mem.read<std::int16_t>(slot + 0xE);
        if (sound == 31 || sound == 39) {
            mod.hero_sound_stop(i);
            if (dev_env("GC_DEBUG_HURTVOICE") && mem.read<std::uint8_t>(slot + 4) == 0) {
                mod.info("suppressed Ratchet hurt voice " + std::to_string(sound));
            }
        }
    }
}

void sounds_transform_stop(openrac::Mod& mod) {
    if (g_transform_voice) mod.sound_stop(g_transform_voice);
    g_transform_voice = 0;
}

void sounds_transform_play(openrac::Mod& mod, const std::string& data_dir, const std::string& plugin_dir, std::uint32_t sector) {
    sounds_transform_stop(mod);
    if (!sector || !mod.has_api_12()) return;
    auto found = g_transform_audio.find(sector);
    if (found == g_transform_audio.end()) {
        gcassets::Disc disc;
        std::vector<std::uint8_t> stream;
        std::string error;
        constexpr std::uint32_t header_size = 0x30;
        const auto path = fs::path(data_dir) / "iso_data" / "rac1" / "disc.iso";
        if (!disc.Open(path.string(), error) || !disc.Read(sector, 0, header_size, stream, error) ||
            std::memcmp(stream.data(), "VAGp", 4) != 0) {
            mod.warn("transformation sound: cannot read the scene's VAG header");
            return;
        }
        const auto be32 = [&stream](std::size_t off) {
            return std::uint32_t(stream[off]) << 24 | std::uint32_t(stream[off + 1]) << 16 |
                   std::uint32_t(stream[off + 2]) << 8 | std::uint32_t(stream[off + 3]);
        };
        const auto bytes = be32(0x0C);
        const auto rate = be32(0x10);
        std::vector<std::int16_t> pcm;
        if (bytes < 16 || bytes > 2 * 1024 * 1024 || (bytes % 16) != 0 || rate < 8000 || rate > 96000 ||
            !disc.Read(sector, header_size, bytes, stream, error) || !gcassets::AdpcmDecode(stream, 0, pcm) || pcm.empty()) {
            mod.warn("transformation sound: cannot decode the scene's VAG stream");
            return;
        }

        // The SDK accepts a relative WAV path and loads it synchronously.
        const std::string relative = "gc/scene-speech-" + std::to_string(sector) + ".wav";
        const auto wav_path = fs::path(plugin_dir) / relative;
        const auto wav = gcassets::MakeWav16Mono(pcm, rate);
        std::error_code ec;
        fs::create_directories(wav_path.parent_path(), ec);
        std::ofstream file(wav_path, std::ios::binary | std::ios::trunc);
        file.write(reinterpret_cast<const char*>(wav.data()), static_cast<std::streamsize>(wav.size()));
        file.close();
        const int sound = file ? mod.sound_load(relative) : -1;
        parity_note("sound_load transformation", sound >= 0);
        fs::remove(wav_path, ec);
        if (sound < 0) {
            mod.warn("transformation sound: the SDK could not load the decoded stream");
            return;
        }
        found = g_transform_audio.emplace(sector, sound).first;
    }
    g_transform_voice = mod.sound_play(found->second);
    parity_note("sound_play transformation", g_transform_voice >= 0);
    if (dev_env("GC_DEBUG_SOUNDS")) {
        mod.info("transformation sound sector " + std::to_string(sector) + ", voice " + std::to_string(g_transform_voice));
    }
}

void sounds_play(openrac::Mod& mod, int bank_id) {
    play(mod, bank_id, nullptr);
}

void sounds_play_at(openrac::Mod& mod, int bank_id, const float pos[3]) {
    play(mod, bank_id, pos);
}

std::vector<Trigger> sounds_clip_triggers(int clip) {
    std::vector<Trigger> out;
    const Row* r = row_of(clip);
    if (r == nullptr) return out;
    for (int i = 0; i < r->count; ++i) {
        out.push_back(r->t[i]);
    }
    return out;
}

void sounds_clip_tick(openrac::Mod& mod, int clip, float prev_time, float time, float clip_duration, int key_count) {
    const Row* r = row_of(clip);
    if (r == nullptr || r->count == 0 || !(clip_duration > 0.0f) || !g_ready) return;
    const float keys = key_count > 0 ? static_cast<float>(key_count) : static_cast<float>(r->frames);
    const bool starting = prev_time < 0.0f;
    const bool wrapped = !starting && time < prev_time;
    const bool full_cycle = !starting && !wrapped && time - prev_time >= clip_duration;
    for (int i = 0; i < r->count; ++i) {
        const Trigger& tr = r->t[i];
        const float at = tr.key / keys * clip_duration;
        bool hit;
        if (starting) {
            hit = at <= time;
        } else if (full_cycle) {
            hit = true;
        } else if (wrapped) {
            hit = at > prev_time || at <= time;
        } else {
            hit = at > prev_time && at <= time;
        }
        if (hit) sounds_play(mod, tr.bank_id);
    }
}

}  // namespace gcmod
