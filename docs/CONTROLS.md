# Controls

Complete button reference for **Giant Clank Unleashed** in *Ratchet & Clank* (2002) on OpenRAC. Button names follow the standard PlayStation layout mapped in OpenRAC.

For a full feature overview, see [WHAT-IT-DOES.md](WHAT-IT-DOES.md). To change hold times, the timer, prices, ammo caps, or damage, see [SETTINGS.md](SETTINGS.md).

---

## Menus & Equipping Giant Clank

Once you buy Giant Clank at a Gadgetron vendor, he is registered as a weapon on **page 2** of both weapon menus.

| Where | Button | What it does |
|---|---|---|
| **Gameplay** | **Hold Triangle** | Opens the Quick Select ring. |
| **Quick Select ring** | **R1** | Flips to **page 2**, where Giant Clank appears. You can assign him to any Quick Select slot. |
| **Gameplay** | **Start** | Opens the pause menu. |
| **Pause menu → Weapons** | **R2** | Flips to **page 2** of the Weapons grid to view or equip Giant Clank. |

---

## On Foot (as Ratchet)

| Button | What it does |
|---|---|
| **Circle** *(Giant Clank equipped)* | Transforms into Giant Clank. Spends **1 charge** by default (free with **Infinite ammo**). Plays the transformation cutscene from your disc (or a ~0.7-second scale-in if the scene is unavailable). Refuses with a HUD message if you have no charges or not enough horizontal room around you. |
| **All other buttons** | Standard Ratchet controls. |

---

## As Giant Clank (Transformed)

| Button | Situation | What it does |
|---|---|---|
| **Left Stick** | Moving | Walks Giant Clank around (slightly faster than Ratchet). Walking into crates smashes them automatically, and pushing into small curbs or stairs steps up automatically when headroom is clear. **Locked while an attack is active.** |
| **Right Stick** | Any | Pans the follow camera. |
| **Circle** | Tap or hold | Fires **GC Rockets** — volleys of **2 homing rockets** from Giant Clank's arm pods (1 rocket ammo per rocket, default max **200**). Holding fires continuous volleys (~0.45 s apart); releasing stops after the current volley wraps. |
| **Square** | Tap repeatedly | **3-hit punch combo** with a forward lunge. **Free** (uses no ammo). Press again before a swing finishes to chain hits 1 → 2 → 3 → 1. The lunge stops automatically at walls or drop-offs. |
| **Triangle** | Open combat | **Charged Cannon Blast** — charges for ~1.4 seconds with a red screen tint, then launches an expanding shockwave sphere. Costs **1 cannon ball** (default max **8**) and has a **~5-second cooldown** *(setting)*. |
| **Triangle** | Near a Gadgetron vendor | Temporarily drops Giant Clank and opens the vendor menu. Closing the vendor **automatically restores Giant Clank** with no extra charge spent. |
| **Triangle** | At your ship prompt | Plays the shrink cutscene and boards your ship as Ratchet. |
| **Triangle** | At another interaction prompt | Triggers the game's prompt (switches, NPCs, etc.) instead of firing a Cannon Blast. |
| **Cross** | On the ground | **Heavy jump & stomp** — **free**. Giant Clank's feet damage enemies while descending, and touchdown triggers a damaging shockwave ring and camera shake. No double jump, high jump, heli-pack/thruster hover, wall jump, or ledge grab. |
| **R3** *(hold)* | Active play | Hold for **0.5 seconds** *(setting: `hold_seconds`, `0.5`–`10.0` s)* to shrink back into Ratchet for **free**. A countdown appears on screen while you hold it. |
| **Start** | Active play | Opens the pause menu normally (pauses the transformation timer too). |
| **R1, R2, L1, L2, L3** | Transformed | Disabled while transformed so Ratchet's weapons, quick-swap, first-person view, and camera-mode toggles do not interfere. |
| **Any button / stick** | Transformation scene or death | Locked until the transformation cutscene or death animation finishes. |

---

## At a Gadgetron Vendor & PDA

Vendor menus use the game's normal controls (D-pad / Left Stick to browse rows, **Cross** to buy or open the amount chooser, **Triangle** to exit).

| Row | Where it appears | Default price | Default max | Notes |
|---|---|---:|---:|---|
| **Giant Clank** *(ability)* | Physical Gadgetron vendors only | **180,000 bolts** (**135,000** with Persuader, 25% off) | 1 | Grants **100 rockets**, **4 cannon balls**, and **1 charge** on purchase *(all settings)*. Replaced by the three restock rows once owned. |
| **GC Rockets** | Physical vendors & PDA | **12 bolts** (**24** on PDA) | **200** | Used by **Circle** (1 per rocket fired). |
| **GC Blast** | Physical vendors & PDA | **320 bolts** (**640** on PDA) | **8** | Used by **Triangle** (1 per cannon blast). |
| **Giant Clank** *(charges)* | Physical vendors & PDA | **125 bolts** (**250** on PDA) | **5** | Used when transforming with **Circle** on foot (1 per transformation). |

PDA prices use the **PDA price markup** setting (default **2×**).

---

## What the HUD Shows

- **On foot (Giant Clank equipped):** The game's weapon ammo box shows your remaining **transformation charges** beside Giant Clank's head icon.
- **While transformed:**
  - **Health gauge** (top-left, **200 HP**) with Giant Clank's portrait.
  - **Cannon cooldown indicator:** The orb on the left side of the health gauge lights up while the **Triangle** cannon blast is cooling down.
  - **Ammo counters:** **GC Rockets** and **GC Blast** counts (or `inf` when **Infinite ammo** is enabled).
  - **Hold countdown & notices:** Holding **R3** displays a `Back to Clank` countdown; refused transformations show a brief center-screen message.
  - Ratchet's green weapon lock-on reticle is hidden while transformed.

---

## Small Things Worth Knowing

- **45-second timer & warning ticks:** Giant Clank lasts **45 seconds** by default *(setting: `giant_seconds`; `0` = no limit)*. The timer only counts during active gameplay — pause menus, vendor visits, and cutscenes do not drain it. During the last **5 seconds**, the game's timed-pad warning tick plays faster and faster, followed by the expiry sound and automatic shrink-back.
- **Falling off ledges also stomps:** Dropping at least **3 units** off a ledge triggers the same landing shockwave and camera shake as a **Cross** jump.
- **Extended vendor reach:** Because Giant Clank's wider body cannot stand within Ratchet's normal 4-unit vendor prompt radius, the mod lets you open a vendor from further away (up to 11 units horizontally and 8 units vertically) and puts you back into Giant Clank when you leave the vendor.
- **Horizontal room check on transform:** Pressing **Circle** to transform checks horizontal clearance against level walls (radius `2.25`, height `1.6`–`5.2` above feet). If a hallway or doorway is too narrow, step into open space and try again. Once transformed, walking into tight spots will not force you to shrink back.
- **R3 is ignored while falling or dying:** Holding **R3** during a fall-out fade or death animation will not trigger a shrink; release and press again after respawning.
- **Automatic crate smashing & instant explosives:** Walking into bolt, nanotech, ammo, metal, or explosive crates breaks them automatically. Explosive crates detonate immediately on walk, punch, rocket, or blast instead of sitting on a delayed fuse.
- **Automatic ledge stepping:** Walking into small curbs, steps, or ledges (**0.35–4.0 units** high) lifts Giant Clank up automatically as long as overhead clearance (`5.25` units) is open.
- **Footstep shake & boss flinch:** Running shakes the camera lightly on footsteps (matching Quartu), and **Square** punches are tuned to make Chairman Drek flinch cleanly in his boss fight.
- **Quartu & Veldin II pads:** Stepping onto the original Giant Clank pads in Quartu or Veldin II automatically hands control over to the vanilla sequence.
- **Level changes & death:** Traveling between planets, reloading, or losing all 200 HP returns you to Ratchet cleanly (at 0 HP, Giant Clank plays his death animation and triggers Ratchet's normal respawn).
