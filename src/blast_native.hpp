// Giant Clank's charged cannon blast, run by the game's own routines (findings/87). MIT licensed.
//
// The native blast is a moby of class 0x5F3 (Moby1523) whose update is level 15's giant_clank_charged_blast_update (sentrybot.c:2128). Level 1 has no
// such update, so this module drives the same per-tick sequence itself: the moby is created and pinned by the game's own spawn and set-position routines
// (func_L00_002AAD40, func_L00_002AAE20), the light slot is the game's allocator's, and every effect is one of the game's own particle routines called
// with the arguments the native update passes (findings/87 section 2 has the table). The moby's record is the native one (state 0 while charging, 1 in flight,
// group 0xFF, class slot 0xAD, update hook 0, pclass 0, scale 0; findings/97), so the game's moby loop walks it as the native loop does and never calls a level-15 hook. The damage is the game's own message: coll_sphere_mobys_r fills the hit list and SendRadialMessageToMobys sends the blast's
// hit to it, from the flight (sentrybot.c:2243-2245). The mod's own burst (combat.cpp) does not hurt for the blast.
#pragma once

#include <string>

#include "openrac/mod.hpp"

namespace gcmod {

// Reads the level-15 data the blast uses from the player's disc (the owner particles' life, the flight's texture byte). Called once at start.
void blast_native_init(openrac::Mod& mod, const std::string& data_dir);
// True when the game's routines of the blast resolved: the flight's damage is the game's message then, and the mod's burst does not hurt for the blast.
bool blast_native_damage();
// The blast's first frame: the frame the Triangle attack has run 7 frames (the native hero's spawn tick, census tick 1837 = press + 7).
void blast_native_begin();
// Once per frame while the blast lives (the charge, the release and the flight; the caller passes the blast's place `c` during the attack and nullptr
// after it). `yaw` is the hero's heading, which the release takes for the flight direction.
void blast_native_step(openrac::Mod& mod, const float* c, float yaw);
// The stand-in moby exists (the blast is on).
bool blast_native_on();
// The blast's place (its moby's position) while it is on.
void blast_native_pos(openrac::Mod& mod, float out[3]);
// Ends it at once (a level change, the transformation off): the light is released and the moby deleted.
void blast_native_clear(openrac::Mod& mod);

}  // namespace gcmod
