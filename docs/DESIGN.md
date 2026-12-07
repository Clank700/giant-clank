# Giant Clank mod: architecture and design

This document describes how the Giant Clank mod is structured internally and how it interacts with OpenRAC's modding SDK and Ratchet & Clank (2002). For the player-facing feature list, see [WHAT-IT-DOES.md](WHAT-IT-DOES.md).

## Core rules

1. **Zero game assets shipped.** The mod distributes only code, `openrac-mod.json`, documentation, and its MIT license. At run time it reads the player's local RAC1 installation (extracted level-15 assets and disc image for scenes, palettes, and sound banks) and local RAC2 installation (HUD portrait and ammo glyphs), caching derived `.glb`/texture files in a local `gc/` folder beside the plugin.
2. **SDK-only boundary.** All game interaction goes through the OpenRAC mod SDK (`openrac/mod.hpp`): hooks, memory reads/writes, function resolution, skinned/static props, overlays, collision queries, weapon registration, and camera APIs.
3. **PAL and NTSC-U parity.** Disc-specific addresses and symbol names live in `src/gcnames.cpp` (`gcmod::disc_for`, `gcmod::fname`). Every feature resolves through that table so PAL v2.00 and NTSC-U v1.00 behave identically (see [PARITY.md](PARITY.md) and [ntsc-static-port.md](ntsc-static-port.md)).

## Source layout

| File | Responsibility |
|---|---|
| `src/mod.cpp` | Entry point, settings (`openrac-mod.json`), hooks (`Hero_Update`, `FollowCamera_ApplyOverrides`, `Hero_TakeDamage`, `Ship_InitTransition`, `Moby_Class751_Update`, vendor/save/ammo hooks), pad handling, movement/capsule/ledge-step, skinned/baked scene playback, draw-distance & Novalis visibility management. |
| `src/combat.cpp` | Attack state machine (Circle volley cadence, Square 3-hit punch combo + sweeps + lunge, Triangle cannon charge/launch/cooldown, Cross descent stomp & touchdown shock wave) and damage delivery via `moby_hit`. |
| `src/circle_fx.cpp` | Circle rocket target selection (`pick_floor_assist_target` + native `select_auto_aim_target_moby` with 45u cap), spring homing (`SpringTurn`), native `coll_line` hit test, and native flight/contact particle & camera-blast effects. |
| `src/blast_native.cpp` | Triangle charged cannon blast: spawns and steps the game's own blast moby, charge/flight particles, point lights, and clears moby flag `0x20` so Blaster auto-aim cannot misread the blast's speed word as a pointer. |
| `src/shop.cpp` | Gadgetron vendor & PDA integration (item `0x24`, Persuader 3/4 price, ammo/charge rows, ticker strings via `msg_string` hook, vendor preview models) and save-slot mirroring (`slotN.txt` + `card_scrub` / `card_unscrub`). |
| `src/ammo_crates.cpp` | `Ammo_ChooseDrop` hook (every Nth ammo crate drops item `0` or `1` once owned), item table setup for pickups, and Giant Clank's walk-into-crate breaker. |
| `src/gc_model.cpp`, `src/rider_model.cpp` | Runtime GLB extraction and skinning/clip evaluation for Giant Clank (`moby_419.glb`, 13 clips `seq_00..seq_12`), Clank, and Ratchet's back-riding pose (joint 73, clip `129`). |
| `src/transform_scene.cpp`, `src/scene_clip.cpp` | Decodes and replays the game's transformation scenes (scenes 8, 9, and Veldin II's scene 6) from the player's disc, including camera track, FOV, and speech. |
| `src/hudgfx.cpp`, `src/hud_icons.cpp` | Builds runtime HUD textures from RAC1/RAC2 data and draws the health gauge, portrait, rocket/cannon/charge counters, and charge screen tint (via native words or SDK subtract overlay). |
| `src/sounds.cpp` | Loads level-15 class-419, missile (210), and timed-pad sound definitions from the disc into game memory and plays them via the game's `allocate_voice_slot`. |
| `src/fx.cpp`, `src/ammo_models.cpp`, `src/ammo_view.cpp` | Pooled props for missiles, landing rings, and vendor/crate ammo models. |
| `src/gcnames.cpp`, `src/gamedata.cpp`, `src/assets/*` | PAL/NTSC-U symbol and address tables, local RAC1/RAC2 disc/data discovery (including ISO-9660 fallback for RAC2 HUD data), and WAD/HUD/particle/sound parsers. |

## Key mechanisms

### 1. Vehicle-mode interleaving (`Hero_Update`)
Shared game code drives Giant Clank's follow camera, vehicle HUD hooks, and damage routing when `Hero.vehicle_mode == 2`, but the hero movement states `0x5B..0x62` only exist in the Quartu (15) and Veldin II (18) overlays. The mod therefore keeps `vehicle_mode = 0` while Ratchet's own `Hero_Update` runs, then writes `vehicle_mode = 2` immediately afterward and applies:
- Giant Clank's capsule (`5.25` top, `5.2` bottom, `3.75` radius), walk speed (`0.099 / 0.094`), and jump take-off boost (`0.244 / 0.156`).
- Disabling Ratchet's heli-pack/thruster, double/high jump, ledge grab, and wall jump (restored on turn-back).
- Raising the hidden hero moby's scale to `0.75` and `body_center` to `feet + 4.0` so enemies target him at Giant Clank's height, while preserving Ratchet's `0.45` horizontal clearance on movement-probe primitive 0.
- Clearing `items[6].locked_on` (`+0x12B0`) and `lock_target` (`+0x12B8`) so the borrowed weapon record does not draw a green reticle while transformed.

### 2. Rendering: GPU-skinned props with rigid fallback
When the port provides `prop_set_skin`, Giant Clank (play and scene), Clank, and Ratchet-on-back each use **one** GPU-skinned prop updated per tick with `joint_world[j] * ibm[j]`. If `prop_set_skin` is unavailable, the mod falls back to split rigid-part props. For transformation scenes, `baked_scenes` (`3` = automatic) uses jointed parts on Android to save memory and optional baked poses on desktop.

### 3. Combat (`combat.cpp`, `circle_fx.cpp`, `blast_native.cpp`)
- **Circle rockets:** Volley cadence matches the original (first volley at tick 16, then every 27 ticks). Targeting first checks `pick_floor_assist_target` (front hemisphere `<= 4u` for ankle targets, and `4–16u` inside the horizontal cone below the `z ≈ +5.5` pods to eliminate the vertical 3D-cone blind spot), then falls back to native `select_auto_aim_target_moby` capped at `45.0` units. Locked rockets steer from tick 1 with a damped `SpringTurn` (`k1 = 90·ft²`, `d1 = 12·ft`, `maxturn = 10·ft`), speed-gated velocity lead, pass-by lock drop, and a tight proximity fuse (`0.85u` normal / `1.0u` close-assist).
- **Square punch:** 3-hit combo (clips 9–11) with both fist collision queries (`radius 2.0`, `0xB0000`) and directional sphere sweeps (`radius 2.2`, `0x30000`, `40.0` damage) active on every tick of the swing — including the blend-in and chained-punch blends — plus a per-tick forward lunge checked against `giant_squeezed`.
- **Triangle blast:** Native blast moby + particles + expanding damage sphere (`radius 3 → 23`, `0x8B0000`, `20.0` damage/tick, `301`-tick cooldown at 60 Hz).
- **Cross jump:** Descent foot sweep (`radius 3.5`, `40.0` damage) and 25-tick touchdown shock wave (`radius 2.25 + 0.25/tick`, `40.0` damage) with native camera shake (`0.15`, 30 ticks).

### 4. Camera, draw distance, and Novalis workarounds
- **Follow camera:** `FollowCamera_ApplyOverrides` calls the game's own distance/height setters (`14.0` distance at ease `0.02`, `10.0` height at ease `0.003`), letting the game's solver handle panning and wall pull-in.
- **Draw distances:** While transformed, moby draw distances (`+0x32`) below `500` are raised to `500` and PVS zones (`+0x36`) are set to `0x7F80`; original values are restored on turn-back.
- **Novalis (level 1):** `Moby_Class751_Update` evaluates water clip volumes near the player instead of only the elevated camera, and `camera_visibility_bypass` is enabled on the arrival plateau (`x 140..175`, `y 136..150`, `z >= 55`) so the canyon stays visible.

### 5. Economy, weapon registration, and save safety (`shop.cpp`)
- Registers Giant Clank as item `0x24` via the SDK weapon API (adding second pages to the Quick Select wheel and Weapons grid).
- Appends vendor rows in `Vendor_BuildItemList` with Persuader 3/4 pricing (`price * 3 / 4`), PDA markup (`pda_markup`), and custom ticker sentences via `msg_string`.
- Wraps `Save_Prepare` and `Save_RequestAutosave` with `card_scrub` / `card_unscrub` so item `0x24`, its ammo counters, and its Quick Select slot are never written to the game's memory card; the mod mirrors them in `<mod data>/slotN.txt` and restores them on `Save_Restore`.

## For developers

Building with `-DGC_DEV=ON` enables headless test harnesses (`tools/run.cjs`, `tools/parity.py`) and `GC_*` environment probes for deterministic verification against both PAL and NTSC-U discs. Release builds ignore all `GC_*` environment variables (`gcmod::dev_env` returns `nullptr`).
