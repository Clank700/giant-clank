// Giant Clank's sounds, played by the game's own voice route (findings 88). The sound definitions of level 15's class 419
// (bank ids 221..229, the trigger sounds of Giant Clank's sequences) and of class 0x100 (the missile, bank id 210) are read
// from the player's own RAC1 disc at mod load, as the game's loader builds them; the level's sound bank is loaded by the
// game's own bank loader; the definitions are copied into game memory from the game's own allocator. A sound then starts
// through the game's own allocate_voice_slot, and the game's sound_update computes its volume, pan and pitch bend.
// Nothing of the game is shipped. Every failure is soft: no disc or no bank means no sound, with one warning.
#pragma once
#include <string>
#include <vector>

#include "openrac/mod.hpp"

namespace gcmod {

// One sound a clip plays. `key` is the trigger's place in the disc's sequence in key (frame) units, as findings 02b
// give it; `tick` is the same place in 60/s animation ticks as 02b's table gives it (reference only, see sounds.cpp).
struct Trigger {
    float key;
    float tick;
    int bank_id;
};

constexpr int kBankMissileExplosion = 210;   // class 0x100 (the missile) sound 0: sentrybot.c:2026

// During load: reads the definitions from the disc, loads the level's sound bank and copies the definitions into game memory.
void sounds_init(openrac::Mod& mod, const std::string& plugin_dir, const std::string& data_dir);

// The bank ids of the timed-activation pad's tick and expiry sounds (class 0x376, loaded from level 7 or 12 of the disc), or -1.
int sounds_pad_tick();
int sounds_pad_expiry();

// Starts a class-419 sound (bank id 221..229) owned by the hero's moby, as the game's sequence triggers do (Moby_PlaySound
// on the hero). Nothing when the sounds are not loaded.
void sounds_play(openrac::Mod& mod, int bank_id);

// The transformation scene has its own recorded stream in the player's disc.
void sounds_transform_play(openrac::Mod& mod, const std::string& data_dir, const std::string& plugin_dir, std::uint32_t sector);
void sounds_transform_stop(openrac::Mod& mod);
void sounds_suppress_ratchet_hurt(openrac::Mod& mod);

// Starts a sound (bank id) at a point of the world, as the game does for a moby that is gone (the missile's removal):
// the position is the voice's position, the volume and pan follow the camera. Nothing when the sounds are not loaded.
void sounds_play_at(openrac::Mod& mod, int bank_id, const float pos[3]);

// The triggers of Giant Clank's clip number `clip` (= the class-419 sequence number, 0..12). Empty for clips with none.
std::vector<Trigger> sounds_clip_triggers(int clip);

// Call once per tick with the clip's playback time in seconds. `prev_time` is the time of the previous call; pass
// prev_time = -1 when the clip starts (so its triggers at 0 play), and pass the new clip's start in every other case.
// `clip_duration` is the clip's length in seconds. `key_count` is the sequence's frame count; 0 uses the table's count.
// Plays each trigger whose time lies in (prev_time, time], across a loop wrap too.
void sounds_clip_tick(openrac::Mod& mod, int clip, float prev_time, float time, float clip_duration, int key_count);

}  // namespace gcmod
