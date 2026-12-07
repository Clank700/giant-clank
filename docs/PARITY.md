# Keeping PAL and NTSC-U identical

The rule: every supported disc must behave exactly like PAL 2.00. Looking at screenshots does not find a missing feature, so the
mod counts what it does and a script compares the discs.

## What is compared (`tools/parity.py`, needs the dev package `build-dev`)
It plays a short scripted run of the mod on each disc, headless (`GC_PARITY=1`), and reads the table the mod prints:

1. **Symbols.** Every game function the mod asks for by name (`gcmod::fname`) must resolve on both discs. A name that resolves to nothing
   on either is a failure; a name asked for on only one disc is a failure unless it is listed in `ALLOWED_SYMBOLS` with the reason.
2. **Events.** Every feature call the mod counts (`parity_note(name, ok)`: camera shake, the game's glow/puff/shrink effects, game
   sounds, skinned props, weapon registration, particle textures, moby hits, vendor preview models, ...). Each must run at least once on
   both discs and never be refused. Counts differ with 50 or 60 ticks a second, so only zero / non-zero is compared.
3. **Disc flags.** vendor tables, native effects, sounds, HUD icons: identical on both.
4. **Messages.** The mod's own log lines with the numbers masked: the same set on both discs.

Scenarios (`SCEN` in the script): `novalis` (transform, Circle, Square, Cross jump), `vendor` (the Gadgetron menu), `quartu`
(walks away from the vendor, Circle, the Triangle blast, the Cross landing), `vendor_boxes` (the ammo and charge rows with their
HUD boxes), `crates_pickup` (ammo crate drops and their pickup texts) and `explosive_crate`. Add a scenario when a feature is not
reached by them.

## Adding a feature
A new call into the game or the port that can be refused or missing on one disc gets a `parity_note("what it is", ok)` at the call. A
new game symbol is checked for free: it goes through `fname()`.

## What it found
* The Cross landing's camera shake (`mod.camera_shake`) was refused on NTSC-U: the port had no NTSC-U address for the level camera. The port
  now knows it (gCameraLvl D_L00_00166C80 on NTSC-U, the shake words at +0x160; `port/game/rac1-ntsc/host/rac1_version.h`), paired by
  `tools/ntsc_check_overlay.py` (row `camera_shake`).
* NTSC-U's port has no particle API (`particle_spawn_ex` answers -1); the mod does not call it (its effects are the game's own routines).

## Known, intended differences
* NTSC-U's HUD block comes from the game's `_sbrk_r` and is reused, never freed (the port's `_malloc_r` returns 0 there).
* 60 ticks a second instead of 50, and the game's own NTSC HUD ratio; both come from the game's code, not the mod.
