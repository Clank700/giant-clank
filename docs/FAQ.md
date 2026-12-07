# Frequently Asked Questions

For button-by-button controls, see [CONTROLS.md](CONTROLS.md). For installation and requirements, see [INSTALL.md](INSTALL.md). For all 30 launcher settings, see [SETTINGS.md](SETTINGS.md).

---

### Why does this mod require *Ratchet & Clank 2: Going Commando*?
The mod ships **zero game assets**. At run time, it decodes three HUD icons from your own local RAC2 installation (`G/HUD.WAD`): Giant Clank's head icon (used on the weapon wheel, pause menu, and vendor tile) and his rocket and cannon-ball ammo icons. (Giant Clank's health gauge and portrait come from RAC1 itself.) Any supported RAC2 disc (**NTSC-U v1.01**, **NTSC-U v2.00**, or **PAL**) works. Without RAC2 installed, the mod will not start.

### What version of OpenRAC and which RAC1 discs do I need?
You need **OpenRAC launcher 1.2.0 or newer** (Mod SDK interface **1.42+**) and either **RAC1 PAL v2.00** or **RAC1 NTSC-U v1.00**. PAL v1.x and Japanese discs are not supported.

### Will this mod corrupt my save file?
No. Giant Clank's ownership, rockets, cannon balls, charges, and Quick Select slot are saved in a separate mod file (`slotN.txt`) synced to your game saves. Whenever the game writes your memory card, the mod scrubs its custom entries first and restores them right after — so your memory card always loads cleanly with the mod turned off.

### I bought Giant Clank — where is he on the weapon wheel?
Hold **Triangle** to open the Quick Select ring, then press **R1** to flip to **page 2**. In the pause menu's Weapons grid, press **R2** to reach **page 2**. You can assign Giant Clank to any Quick Select slot. Once equipped on foot, press **Circle** to transform. See [CONTROLS.md](CONTROLS.md) for every button.

### How do I turn back into Ratchet early?
Hold **R3** for **0.5 seconds** (configurable via `hold_seconds` in settings). A countdown appears on screen, and shrinking back is free. Note that holding **R3** is ignored while falling into an abyss or dying.

### Why won't Giant Clank transform where I'm standing?
Before transforming, the mod checks that there is enough horizontal clearance from level walls (radius `2.25`, height `1.6`–`5.2` above your feet) for Giant Clank's body. Step out of narrow hallways or doorways into open space and press **Circle** again. Once transformed, walking into tight spots will not force you to shrink back.

### Can I open a Gadgetron vendor or board my ship while transformed?
Yes. Press **Triangle** near a Gadgetron vendor to open the menu — Giant Clank temporarily drops for the menu and is **automatically restored** when you close it (no extra charge spent). Press **Triangle** at your ship prompt to play the shrink cutscene and board as Ratchet.

### Can I remove the 45-second timer or change the 180,000-bolt price?
Yes. Open the OpenRAC launcher → **Mods** tab → **Giant Clank Unleashed** → **Settings**. Set `giant_seconds` to `0` for no time limit, or adjust `price`, `infinite_ammo`, `hold_seconds`, ammo caps, crate drops, and damage values. Settings apply on the next game start. See [SETTINGS.md](SETTINGS.md) for the full list.

### Do ammo crates steal drops from Ratchet's weapons when Giant Clank is full?
No. Giant Clank's ammo crate drops follow the game's native shortfall-first rule: if Giant Clank's rockets and cannon balls are full and any of Ratchet's weapons need ammo, ammo crates will only drop for Ratchet's weapons. If Giant Clank needs ammo, **GC Rockets** and **GC Blast** join the same pool as Ratchet's other low weapons.

### Does this break the original Giant Clank sections on Quartu or Veldin II?
No. Stepping onto the game's native Giant Clank pad automatically disarms the mod's transformation and hands control cleanly over to the original game sequence.

### What platforms are supported?
**Windows (`x86_64`)** is tested with verified feature parity on PAL v2.00 and NTSC-U v1.00. **Android (`arm64-v8a`)** builds and is **experimental** (it was last checked on a real device with an earlier build; `baked_scenes = 3` automatically uses jointed transformation scenes there to save memory). **Linux** and **macOS** are built by CI but have not been manually playtested.

### Where did the `gc/` folder come from? Can I delete it?
That is the local runtime cache of decoded meshes, textures, and optional baked transformation poses (~70 MB on desktop) generated from your own game data. You can safely delete it anytime; the mod will rebuild it on the next launch.
