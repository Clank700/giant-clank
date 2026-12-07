# Installation & Requirements

## What You Need

> **No game files are included with this mod.** You must supply your own legally owned copies of both games below.

1. **OpenRAC launcher 1.2.0 or newer** (Mod SDK interface **1.42**; an older launcher tells you in the Mods tab that the mod needs a newer interface and does not load it).
2. ***Ratchet & Clank* (2002)** installed in OpenRAC — supported discs:
   - **PAL v2.00** (`SCES-50916`) — full support
   - **NTSC-U v1.00** (`SCUS-97199`) — full support (verified parity with PAL)
   - *(PAL v1.x and Japanese discs are not supported by OpenRAC mods.)*
3. ***Ratchet & Clank 2: Going Commando*** installed in OpenRAC — supported discs:
   - **NTSC-U v1.01**, **NTSC-U v2.00**, or **PAL** (all provide the exact same `G/HUD.WAD` icons).
   - **Why RAC2 is required:** At run time, the mod decodes three HUD icons from your local RAC2 installation (`G/HUD.WAD`, extracted or inside `disc.iso`): icon `0xEAA4` frame 1 (Giant Clank head portrait) and icon `0xEAA5` frames 0 & 1 (GC Rocket and GC Blast glyphs). Without RAC2 installed, the mod cannot start.
4. **Platform:**
   - **Windows (`x86_64`)** — tested
   - **Android (`arm64-v8a`)** — builds and packages cleanly; last checked on a real device with an earlier build, so treat it as **experimental** *(uses jointed transformation scenes by default via `baked_scenes = 3` to keep memory low)*
   - **Linux & macOS** — built by CI via the same SDK, not yet manually playtested

---

## Installing in OpenRAC

1. Download the release archive (`giant-clank-<version>.zip`) — or paste this repository's URL directly in the OpenRAC launcher once published.
2. Open the **OpenRAC launcher** and open the **Mods** tab for *Ratchet & Clank*.
3. Import/install **Giant Clank** and toggle it **Enabled**.
4. *(Optional)* Click the mod's **Settings** button to adjust price, timer, ammo caps, or damage (changes apply on the next game start).
5. Launch *Ratchet & Clank*.

---

## First-Run Cache (`gc/` folder)

On first launch after buying/using Giant Clank, the mod decodes Giant Clank's models, textures, and (on desktop) transformation scene poses from your own game data into a local `gc/` cache folder beside the installed plugin (~70 MB on disk with `baked_scenes = 1` or desktop auto `3`). You can delete that `gc/` folder at any time — it regenerates cleanly on the next launch.

## Uninstalling

Disable or remove **Giant Clank** in the OpenRAC launcher's **Mods** tab. Your memory card saves are scrubbed on every save, so saves made while using the mod continue to load cleanly without it.
