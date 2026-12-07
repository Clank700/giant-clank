# What the Giant Clank mod does

This page explains everything **Giant Clank Unleashed** changes in *Ratchet & Clank* (2002): how you unlock and use Giant Clank, every difference between this mod's Giant Clank and the original game's Giant Clank levels (Quartu and Veldin II), every change made to the original levels, and how saving works.

For a button-by-button reference, see [CONTROLS.md](CONTROLS.md). Quoted numbers are defaults; items marked *(setting)* can be changed in the OpenRAC launcher's **Mods** tab (see [SETTINGS.md](SETTINGS.md)).

Nothing from the game is shipped with the mod. Every model, texture, icon, sound, and scene is read at run time from your own local game installations.

---

## 1. Getting Giant Clank, ammo, and charges

| Where | What happens |
|---|---|
| **Gadgetron vendor** | While you do not own him, a **Giant Clank** row is added to every Gadgetron vendor (when `vendor_row` is enabled). Price is **180,000 bolts** *(setting)*, or **135,000** (three quarters, 25% off) if you own the Persuader. Buying him uses the game's normal vendor flow and replaces the row with his ammunition and charge rows. |
| **Vendor ammo & charge rows** | Once owned, vendors sell **GC Rockets** (12 bolts each, max 200), **GC Blast** (320 bolts each, max 8), and **Giant Clank** transformation charges (125 bolts each, max 5) *(all settings)*. Each row has its own vendor preview and ticker description. |
| **PDA** | Sells **GC Rockets**, **GC Blast**, and **Giant Clank** charges at **2×** the vendor price *(setting: `pda_markup`)*, matching how the PDA sells ammo for base-game weapons. The Giant Clank ability itself is only sold at physical vendors. |
| **Ammo crates** | Once you own Giant Clank (with `crate_every > 0`), ammo crates drop Giant Clank ammo using the game's native shortfall-first rule: **GC Blast** (1 per pickup) and **GC Rockets** (2 per pickup) *(settings)* join Ratchet's owned weapons below max ammo, and never steal drops from low Ratchet weapons when full. |

- **Starting stock:** Buying Giant Clank grants **100 rockets**, **4 cannon balls**, and **1 charge** *(settings)*, and never reduces amounts you already hold.
- **Charges:** Transforming into Giant Clank spends **1 charge** *(setting)*; turning back is free. With **Infinite ammo** enabled, shots and transformations cost nothing.

---

## 2. Becoming Giant Clank and turning back

See [CONTROLS.md](CONTROLS.md) for the full button tables.

- **Weapon wheel & pause menu:** Giant Clank is registered as a weapon item (item ID `0x24`). Hold **Triangle** for the Quick Select ring and press **R1** to flip to **page 2**; in the pause menu's Weapons grid, press **R2** to reach **page 2**. You can assign him to any Quick Select slot.
- **Transform:** With Giant Clank equipped on foot, press **Circle** to transform. A HUD notice explains if you do not own him, have no charges, or do not have enough horizontal room where you stand.
- **Turn back:** Hold **R3** for **0.5 seconds** *(setting: `hold_seconds`)*; a `Back to Clank` countdown is shown on screen. Turning back is free. Holding **R3** is ignored while falling into an abyss or dying.
- **Time limit:** Giant Clank lasts **45 seconds** *(setting: `giant_seconds`; `0` = no limit)* while in active gameplay (paused in menus, vendors, and cutscenes). During the final 5 seconds, the game's timed-pad tick plays faster and faster, followed by the expiry sound as he turns back automatically (waiting if he is currently falling or dying).
- **Transformation scenes:** Plays the game's own scenes (scene 8 to grow, scene 6 on Veldin II, scene 9 to shrink) with speech from your disc. If a scene is unavailable, he scales in or out over ~0.7 seconds instead.
- **Room check:** Before transforming, the mod tests Giant Clank's horizontal clearance (radius `2.25`, height `1.6`–`5.2` above feet) against level walls; cramped corridors or doorways refuse the transformation. Once transformed, tight spots do not force him to shrink back.

---

## 3. Giant Clank: original game vs. this mod

In the original game, Giant Clank is only playable in Quartu (level 15) and Veldin II (level 18), using level-specific hero states that do not exist in other levels. This mod re-implements his behaviour so he works everywhere while matching the original feel where possible.

| Aspect | Original game (Quartu / Veldin II) | This mod (every level) |
|---|---|---|
| **Size & collision** | Giant Clank scale `0.75`; capsule top `5.25`, radius `3.75`. | Same visual scale `0.75` and capsule (`5.25` top, `5.2` bottom, `3.75` radius). Hidden hero moby carries scale `0.75` with body centre `feet + 4.0` so enemies aim at him properly, while keeping Ratchet's `0.45` clearance for other mobys' movement probes. |
| **Walk speed & jump** | Walk `~0.099` units/tick; jump take-off `~0.244` units/tick (apex `~3.70` units). | Matches both: scales Ratchet's walk speed by `0.099 / 0.094` and boosts jump take-off velocity by `0.244 / 0.156`. Running also triggers Quartu's light footstep camera shake. |
| **Movement abilities** | No heli-pack, double/high jump, ledge grab, or wall jump. | Same: disables heli-pack/thruster hover, double/high jump, ledge grab, and wall jump while transformed, and restores them on return. |
| **Controls** | Circle = rockets, Square = punch combo, Triangle = cannon blast, Cross = jump. Shoulder/stick buttons do not trigger Ratchet's weapons or first-person camera. | Same attack buttons; blocks Ratchet's weapon, wrench, Quick Select, R1/R2/L1/L2, and L3/R3 camera switches while transformed. Left Stick movement is zeroed while an attack is active, matching native attack states. Hold **R3** to shrink back. |
| **Health & damage rule** | `200` vehicle HP; raw hit damage subtracted directly (`1` per hit), and standard small-enemy bites are rejected in vehicle mode. | `200` HP, and all enemy hits land and subtract `5 × damage` *(scaled by `damage_taken_percent`)* so normal-planet enemy attacks are visible on the health bar (`2.5%` per 1-damage hit). At `0` HP, Giant Clank plays his death animation and triggers Ratchet's normal death/respawn. |
| **Circle (Rockets)** | Infinite ammo; 2 rockets per volley (first at tick 16, then every 27 ticks); 20° 3D lock cone with no distance cap, damage `3.0`, blast radius `3.0`. | Uses rocket ammo (1 per rocket, max 200; volley count, damage, radius, and cone are settings). Same volley timing and native auto-aim inside the 20° cone *(setting)*, with three on-planet adjustments: **(1)** auto-lock capped at **45 units** so rockets do not clear enemies across the entire map (unguided rockets still fly straight past 45u); **(2)** a front-hemisphere floor/ankle assist (`<= 4u` front ±90°, `4–16u` inside the horizontal cone below the arm pods) so rockets dip down to hit small floor enemies; **(3)** a responsive damped homing spring, speed-gated lead, pass-by lock drop, and a tight proximity fuse (`0.85u` normal / `1.0u` close) so both wide-set arm pods hit small enemies cleanly. |
| **Square (Punch combo)** | Three-hit punch combo with forward lunge, strike-frame fist queries (`radius 2.0`), and directional sphere sweeps (`radius 2.2`, damage `40.0`), free. | Matches the 3-hit combo timing and forward lunge (stopped if a wall or drop-off blocks him), with both fists (`radius 2.0`) and directional sphere sweeps (`radius 2.2`, damage `40.0` *(setting)*) hurting enemies on every tick of the swing (including blend-in and chained-punch blends), plus boss-flinch support for Chairman Drek. Free. |
| **Triangle (Cannon blast)** | Infinite ammo; ~86-tick (~1.4 s) charge with subtractive screen reddening, then expanding blast sphere (`radius 3 → 23` over 60 ticks, damage `20.0` per tick), ~5-second cooldown (`301` ticks at 60 Hz). | Uses 1 cannon ball (max 8); matches charge timing, native blast visuals, screen tint, expanding damage sphere, and cooldown *(damage, size, and cooldown are settings)*. Near a Gadgetron vendor, **Triangle** opens the vendor and restores Giant Clank when you close it; at your ship prompt, **Triangle** shrinks to board; at other interaction prompts, **Triangle** triggers the prompt instead of firing. |
| **Cross (Jump & stomp)** | Touchdown shock wave (`radius 2.25 + 0.25/tick` for 25 ticks, damage `40.0`, camera shake `0.15`) plus descent foot damage (`radius 3.5`, damage `40.0`). | Matches the descent stomp, touchdown shock wave, camera shake, and visual ring *(damage is a setting)*. Falling at least 3 units off a ledge also triggers the touchdown shock wave and shake. |
| **Camera** | Follow camera preset `distance 12`, `height 15`, ease `0.003`. | Uses the game's own follow camera setters tuned to `distance 14`, `height 10` (~31° downward view instead of steep 51°) with faster distance-recovery ease `0.02` so walking toward the camera does not leave it stuck close. |
| **Ledge step** | Arenas are flat pads/ramps with no small curbs. | Adds an automatic step-up lift (rises `0.35`–`4.0` units when pushing into a ledge with clear headroom `5.25` units) so normal-planet curbs and stairs do not trap him. |
| **Walking into crates** | No standard Ratchet crate clusters in Quartu/Veldin II arenas. | Walking into bolt, nanotech, ammo, metal, or explosive crates breaks them automatically (every 4th tick, down to `dz = -2.5` for crates underfoot on stacks). Explosive crates detonate immediately on walk, punch, rocket, or blast instead of sitting on a delayed fuse. |
| **Ratchet ride pose** | Ratchet sits on Giant Clank's back clinging during Quartu / Veldin II. | Uses a skinned Ratchet prop posed on Giant Clank's back in every level (the game's own cling animation only exists in levels 15 and 18). Clank's backpack and Ratchet's held items are hidden. |
| **HUD** | Vehicle health gauge with portrait and cannon cooldown orb; no ammo counters. | While transformed: the same health gauge with portrait and cannon cooldown orb, plus **GC Rockets** and **GC Blast** counters (and suppresses the green weapon lock-on reticle). While on foot with Giant Clank equipped: the native weapon HUD shows your remaining **transformation charges**. |
| **Sounds** | Level-15 Giant Clank sound bank (voice, footsteps, attacks) and missile explosion bank. | Loads and plays the same game sound banks through the game's voice allocator in every level, plus transformation speech and timed-pad countdown ticks. Suppresses Ratchet's hurt voices while transformed. |
| **Transformation & exit** | Triggered only on Giant Clank pads; lasts until you step back on a pad or finish the section. | Triggered anywhere via weapon wheel + **Circle**; adds a 45-second time limit *(setting)*, manual **R3** hold turn-back, extended vendor interaction reach (11u horizontal, 8u vertical) with automatic restore on vendor exit, and clean ship-boarding hand-off. |

---

## 4. What the mod changes in the original levels

The mod is active in all *Ratchet & Clank* (2002) levels. When you do not own Giant Clank and have not transformed, gameplay is unchanged. When the mod is disabled, your save file and game are completely untouched.

1. **Gadgetron vendors (all levels with a vendor) & PDA:** Adds the Giant Clank row (or his ammo/charge rows once owned), applies the Persuader discount, shows his vendor preview models and ticker text, and lets Giant Clank open a nearby vendor with **Triangle** despite his larger body radius (restoring him when you exit).
2. **Weapon wheel & pause menu Weapons grid (all levels):** Registers Giant Clank via OpenRAC's weapon registration API, which adds a second page to the Quick Select ring (**R1**) and the pause menu's Weapons grid (**R2**). While Giant Clank is equipped on Ratchet, temporarily clears his borrowed held-arm pose so Ratchet does not hold an empty weapon pose.
3. **Ammo crates (all levels):** Hooks crate drops so that once you own Giant Clank (with `crate_every > 0`), **GC Blast** and **GC Rockets** participate in the game's native shortfall-first crate drop pool with matching pickup messages.
4. **Quartu (level 15) and Veldin II (level 18):** The original Giant Clank sections on these levels are not altered — stepping onto a native pad automatically disarms the mod's mode. When transforming via the mod on Veldin II, scene 6 is used (scene 8 elsewhere).
5. **Ship boarding (all levels with a ship pad):** Intercepts **Triangle** at the ship boarding prompt while transformed: plays the shrink scene first, keeps Ratchet's gear hidden through the shrink and boarding hand-off, releases Giant Clank's state/HUD cleanly before flight, and then triggers native ship entry.
6. **Novalis (level 1) water activation:** Samples water clip volumes around the player's position rather than only the higher follow camera while Giant Clank is active on level 1 (preventing water tiles from disappearing).
7. **Novalis (level 1) canyon visibility:** While Giant Clank is active on level 1's arrival plateau, bypasses camera visibility culling so the higher camera does not cull the lower canyon.
8. **Camera draw distances (all levels, while transformed):** Raises moby draw distances while Giant Clank is active so distant objects do not pop out from his farther camera; restores original values when turning back.
9. **Cannon blast safety fix (all levels):** Clears a targeting flag on the spawned **Triangle** blast moby so weapon auto-aim scans never misread its speed value as a pointer.
10. **Save hooks (all levels):** Keeps the mod's `slotN.txt` in sync with the game's save slot and scrubs Giant Clank's item, ammo, and Quick Select slot from the memory card during saves (see section 6).

---

## 5. HUD, effects, sounds, and derived data

- **Runtime asset derivation:** Giant Clank's model, animations, scenes, speech, sound banks, and health gauge come from your local RAC1 install/disc. Three HUD icons (Giant Clank's weapon/vendor icon and the rocket and cannon-ball glyphs) are decoded at run time from your local RAC2 installation (`G/HUD.WAD`), styled with RAC1's loaded vendor tiles.
- **Local cache (`gc/` folder):** Derived meshes, textures, and optional baked scene poses (~70 MB on desktop when `baked_scenes` is `1` or desktop auto `3`) are cached in a `gc/` folder next to the installed mod. Delete it anytime to regenerate everything cleanly.
- **Native effects:** Rockets, cannon blasts, trails, sparks, and lighting call the game's own routines on both PAL and NTSC-U.

---

## 6. Saving

- **Mod save file:** Ownership, rockets, cannon balls, charges, and Giant Clank's Quick Select slot index are stored in `slotN.txt` inside the mod's data folder (one file per memory-card slot). It is written only when the game saves, restored on load, and cleared on New Game / Challenge Mode.
- **Clean memory cards:** During every save, the mod temporarily clears Giant Clank's owned flag, charge counter, and Quick Select slot before the game writes the memory card, then restores them immediately after. Saves made with the mod load cleanly in an unmodded port, and unmodded saves load cleanly with the mod.
- **Quick Select restore:** On load, Giant Clank is placed back in his saved Quick Select slot only if that slot is still empty; if you assigned another weapon there, your weapon is kept.

---

## 7. Supported versions, parity, and known limits

- **OpenRAC:** Requires **OpenRAC launcher 1.2.0 or newer** (Mod SDK interface **1.42+**). See [INSTALL.md](INSTALL.md).
- **Discs:** RAC1 **PAL v2.00** and **NTSC-U v1.00** have verified feature parity (see [PARITY.md](PARITY.md)). RAC2 **NTSC-U v1.01**, **NTSC-U v2.00**, and **PAL** all provide identical `G/HUD.WAD` art.
- **Platforms:** **Windows (`x86_64`)** is tested; **Android (`arm64-v8a`)** is experimental (last checked on a real device with an earlier build; `baked_scenes = 3` defaults to jointed scene pieces on Android to save memory); **Linux** and **macOS** are built by CI but not yet playtested.
- **Known limits:** See [LIMITATIONS.md](LIMITATIONS.md) (256 shared prop limit, ledge-step hop visual, Quartu pad camera script, RAC2 requirement, and transformations resetting on level change).
