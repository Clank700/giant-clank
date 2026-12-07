# Features

Everything **Giant Clank Unleashed** adds to *Ratchet & Clank* (2002) — written for players, with no technical jargon. For every knob you can tune, see [SETTINGS.md](SETTINGS.md). For a side-by-side breakdown against the original Quartu and Veldin II Giant Clank sections, see [VS-NATIVE.md](VS-NATIVE.md).

---

## Buying Giant Clank at Any Vendor
- **What it does:** Adds a **Giant Clank** entry to every Gadgetron vendor for **180,000 bolts** (**135,000** with the Persuader, 25% off). Buying him starts you off with **100 rockets**, **4 cannon balls**, and **1 transformation charge**.
- **Why it exists:** Giant Clank is a late-game powerhouse, so earning and buying him like a top-tier Gadgetron weapon keeps progression rewarding instead of handing him out for free.
- **How to use it:** Walk up to any Gadgetron vendor and buy **Giant Clank** just like any other weapon. Once owned, his purchase row is replaced by his three restock rows.

## Equipping & Transforming Anywhere
- **What it does:** Registers Giant Clank on the weapon wheel and pause menu Weapons grid. Press **Circle** while equipped to transform into Giant Clank in any level, playing the original transformation cutscene and dialogue from your disc.
- **Why it exists:** Lets you unleash Giant Clank on any planet instead of being locked to two story pads in Quartu and Veldin II.
- **How to use it:** Hold **Triangle** for Quick Select, press **R1** to flip to page 2 (or **R2** in the pause menu's Weapons grid), select Giant Clank, and press **Circle**. Transforming costs **1 charge** and requires enough open space around you (cramped doorways refuse the transformation with a HUD notice).

## Turning Back & Time Limit
- **What it does:** Giant Clank lasts **45 seconds** by default, playing the game's timed-pad warning ticks during the final 5 seconds before shrinking back automatically. You can also turn back manually at any time for free.
- **Why it exists:** Keeps Giant Clank feeling like a high-impact transformation rather than permanently replacing Ratchet — and lets you shrink back on demand whenever you reach a tight doorway or platforming section.
- **How to use it:** Hold **R3** for **0.5 seconds** (a countdown appears on screen) to shrink back into Ratchet. Set `giant_seconds` to `0` in settings if you prefer no timer.

## Homing Rockets (Circle)
- **What it does:** Fires volleys of **2 homing rockets** from Giant Clank's arm pods (1 rocket ammo each, max **200**), with camera shake on impact and native explosion effects.
- **Why it exists:** Gives Giant Clank his signature ranged barrage while tuning lock-on range (45 units) and close-range dip so his tall arm pods can reliably hit small floor enemies on normal planets without sniping enemies across the entire map.
- **How to use it:** Tap or hold **Circle** while transformed.

## Three-Hit Punch Combo (Square)
- **What it does:** Unleashes Giant Clank's three-hit melee combo with a forward lunge (free — uses no ammo), hitting enemies throughout the swing and making Chairman Drek flinch cleanly in his boss fight.
- **Why it exists:** Keeps close-quarters brawling snappy and reliable even when chaining swings against packs of smaller planet enemies.
- **How to use it:** Press **Square** repeatedly while transformed.

## Charged Cannon Blast (Triangle)
- **What it does:** Charges up with the classic red screen tint and fires an expanding shockwave sphere (**1 cannon ball**, max **8**, ~5-second cooldown) that clears surrounding enemies.
- **Why it exists:** Preserves Giant Clank's room-clearing super attack with balanced ammo and cooldown limits.
- **How to use it:** Press **Triangle** in open combat. When standing next to a Gadgetron vendor or your ship prompt, **Triangle** smartly opens the vendor or shrinks to board instead of wasting a blast.

## Jump & Stomp Shockwave (Cross)
- **What it does:** Launches Giant Clank into his heavy jump (free). His feet damage enemies on the way down, and touching down triggers a damaging shockwave ring and camera shake.
- **Why it exists:** Gives Giant Clank vertical mobility and a satisfying heavy-robot landing attack across normal planet terrain.
- **How to use it:** Press **Cross** while transformed.

## Automatic Ledge Stepping
- **What it does:** Automatically steps Giant Clank up small curbs, stairs, and ledges (**0.35 to 4.0 units** high) whenever there is clear headroom above.
- **Why it exists:** Normal planets have curbs, steps, and uneven geometry that the flat Quartu/Veldin II arenas never had, which would otherwise snag Giant Clank's movement.
- **How to use it:** Just walk straight into small ledges or stairs — Giant Clank steps up automatically.

## Walking Through Crates & Instant Explosive Crates
- **What it does:** Walking into bolt, nanotech, ammo, metal, or explosive crates smashes them automatically. Explosive crates (Oom-Oom boxes) detonate immediately instead of sitting on a delayed fuse, whether walked into or hit by punches, rockets, or blasts.
- **Why it exists:** Giant Clank shouldn't get tripped up by crates or have to wait on slow fuses when stomping through a level.
- **How to use it:** Walk right through crate clusters (or hit them with any attack).

## Ammo Economy, Vendor Restocks & Native Crate Drops
- **What it does:** Adds **GC Rockets** (12 bolts, max 200), **GC Blast** (320 bolts, max 8), and **Giant Clank charges** (125 bolts, max 5) to every Gadgetron vendor (and to the PDA at 2x price), complete with top-left vendor ammo boxes and custom pickup text (`Got X GC Blast/Rockets ammo`). Ammo crates drop GC Rockets and GC Blast using the game's exact native shortfall-first rule.
- **Why it exists:** Integrates Giant Clank into the normal Ratchet & Clank resource loop without stealing ammo crate drops from Ratchet's low weapons when Giant Clank is already full.
- **How to use it:** Restock at any vendor or PDA, or smash ammo crates while owning Giant Clank (both as Ratchet and as Giant Clank).

## Native Giant Clank HUD, Sounds & Ratchet Ride Pose
- **What it does:** Displays Giant Clank's health bar, portrait, rocket counter, cannon ball counter, and charge counter, plays his original footsteps, attacks, hurt sounds, and transformation speech in every level, and poses Ratchet clinging to Giant Clank's back.
- **Why it exists:** Makes Giant Clank look, sound, and read on-screen just like he belongs in every level, using only assets decoded at run time from your own RAC1 and RAC2 discs.
- **How to use it:** Active automatically whenever you transform.

## Seamless Hand-Off to Native Quartu & Veldin II Sections
- **What it does:** Automatically disarms the mod's Giant Clank mode if you enter the game's built-in Giant Clank sections on Quartu or Veldin II, restoring Ratchet cleanly so the original sequences play untouched.
- **Why it exists:** Prevents any conflict between the mod's transformation and the game's own scripted Giant Clank pads.
- **How to use it:** Automatic — just play Quartu and Veldin II normally.

## Safe, Reversible Saves
- **What it does:** Stores Giant Clank ownership, ammo, charges, and Quick Select slot in a separate mod file (`slotN.txt`) synced to your game saves, and scrubs mod-only entries from the memory card before the game writes it.
- **Why it exists:** Guarantees your memory card stays 100% compatible with an unmodded OpenRAC install if you ever disable or remove the mod.
- **How to use it:** Save and load normally — no extra steps required.
