<div align="center">

<img src="docs/assets/logo.png" alt="Giant Clank Unleashed" width="560" />

**Play as Giant Clank in every level of *Ratchet & Clank* (2002) on OpenRAC.**

[![License: MIT](https://img.shields.io/badge/License-MIT-blue.svg)](LICENSE)
[![OpenRAC SDK](https://img.shields.io/badge/OpenRAC%20SDK-1.42%2B-orange.svg)](docs/INSTALL.md)
[![Discs](https://img.shields.io/badge/RAC1-PAL%202.00%20%7C%20NTSC--U%201.00-brightgreen.svg)](docs/INSTALL.md)
[![Platforms](https://img.shields.io/badge/Platforms-Windows%20%7C%20Android%20ARM64%20(experimental)-informational.svg)](docs/INSTALL.md)
[![Status](https://img.shields.io/badge/Status-Pre--release-yellow.svg)](docs/FEATURES.md)

[Controls](docs/CONTROLS.md) · [What It Does](docs/WHAT-IT-DOES.md) · [Features](docs/FEATURES.md) · [Vs. Native](docs/VS-NATIVE.md) · [Install](docs/INSTALL.md) · [Settings](docs/SETTINGS.md) · [FAQ](docs/FAQ.md) · [Developing](docs/DEVELOPING.md) · [Credits](CREDITS.md)

</div>

---

In the original *Ratchet & Clank* (2002), Giant Clank is locked to two story sections (Quartu and Veldin II). **Giant Clank Unleashed** lets you buy him at any Gadgetron vendor, equip him from the weapon wheel, and transform anywhere — complete with his full moveset, homing rockets, charged cannon blast, jump stomp, transformation cutscenes, voice lines, HUD, and native ammo economy.

> **Zero game assets included.** Every model, texture, animation, cutscene, sound, and icon is decoded at run time from your own legally owned copies of *Ratchet & Clank* (2002) and *Ratchet & Clank 2: Going Commando*.

---

## Trailer

<div align="center">
  <a href="https://youtu.be/zDsR9Qux31o">
    <img src="https://img.youtube.com/vi/zDsR9Qux31o/maxresdefault.jpg" alt="Giant Clank Unleashed — Trailer (watch on YouTube)" width="720" />
  </a>
  <br />
  <sub><a href="https://youtu.be/zDsR9Qux31o">▶ Watch the trailer on YouTube</a></sub>
</div>

---

## Gameplay Gallery

<table>
  <tr>
    <td width="50%">
      <img src="docs/assets/stills/01-vendor-ammo.webp" alt="Buying GC Rockets ammo at a Gadgetron vendor" />
      <br /><sub><b>Gadgetron Vendor &amp; Ammo Economy</b> — Buy Giant Clank, GC Rockets, GC Blast, and Charges with native vendor previews and ammo boxes.</sub>
    </td>
    <td width="50%">
      <img src="docs/assets/stills/03-transformation.webp" alt="Giant Clank transformation cutscene on Novalis" />
      <br /><sub><b>Transform Anywhere</b> — Plays the original transformation cutscene and dialogue in any level.</sub>
    </td>
  </tr>
  <tr>
    <td width="50%">
      <img src="docs/assets/stills/05-batalia-rockets.webp" alt="Giant Clank firing homing rockets on Batalia" />
      <br /><sub><b>Homing Rockets &amp; Explosions</b> — Twin arm-pod volleys tuned for normal-planet enemies with impact camera shake.</sub>
    </td>
    <td width="50%">
      <img src="docs/assets/stills/09-drek-boss.webp" alt="Giant Clank firing Triangle Cannon Blast against Chairman Drek" />
      <br /><sub><b>Charged Cannon Blast &amp; Boss Fights</b> — Expanding shockwave sphere, 3-hit punch combo, and Drek flinch support.</sub>
    </td>
  </tr>
  <tr>
    <td width="50%">
      <img src="docs/assets/stills/07-metropolis.webp" alt="Giant Clank stomping through Metropolis" />
      <br /><sub><b>Built for Normal Planets</b> — Automatic ledge stepping, walk-through crates, instant explosive crates, and tuned camera.</sub>
    </td>
    <td width="50%">
      <img src="docs/assets/stills/10-android-train.webp" alt="Giant Clank on the Metropolis train on Android" />
      <br /><sub><b>Desktop &amp; Android ARM64</b> — PAL v2.00 and NTSC-U v1.00 behave identically on Windows; Android ARM64 builds are experimental.</sub>
    </td>
  </tr>
</table>

<details>
<summary>More screenshots (4 more stills)</summary>
<br />
<table>
  <tr>
    <td width="50%"><img src="docs/assets/stills/02-vendor-buy.webp" alt="Buying Giant Clank at a vendor" /><br /><sub>Buying Giant Clank at a Gadgetron vendor</sub></td>
    <td width="50%"><img src="docs/assets/stills/04-novalis-combat.webp" alt="Giant Clank jumping across Novalis" /><br /><sub>Jump &amp; stomp shockwave on Novalis</sub></td>
  </tr>
  <tr>
    <td width="50%"><img src="docs/assets/stills/06-batalia-combat.webp" alt="Giant Clank melee combat on Batalia" /><br /><sub>Three-hit punch combo on Batalia</sub></td>
    <td width="50%"><img src="docs/assets/stills/08-gaspar-action.webp" alt="Giant Clank beside crates on Gaspar" /><br /><sub>Crates &amp; native shortfall ammo drops on Gaspar</sub></td>
  </tr>
</table>
</details>

---

## Highlights

- **Buy & Restock Natively** — Unlock Giant Clank at any Gadgetron vendor (**180,000 bolts**, or **135,000** with the Persuader — 25% off). Buying him starts you with **100 rockets**, **4 cannon balls**, and **1 charge**; restock **GC Rockets**, **GC Blast**, and **Charges** at vendors or the PDA (at 2× price).
- **Full Moveset Anywhere** — Homing Rockets (**Circle**), 3-Hit Punch Combo (**Square**), Charged Cannon Blast (**Triangle**), and Jump Stomp (**Cross**), with a **45-second** timer (warning ticks in the last 5 seconds) and free manual turn-back (**hold R3**).
- **Planet-Ready Traversal** — Automatic ledge stepping, walk-through crates, instant explosive crates, extended vendor reach, ship-boarding hand-off, and native shortfall-first ammo crate drops that never steal from Ratchet's low weapons.
- **Safe Saves & Native Hand-Off** — Mod data is stored separately (`slotN.txt`) and scrubbed from your memory card on every save, so saves load cleanly with the mod removed. Original Quartu and Veldin II Giant Clank pads play untouched.
- **30 Configurable Settings** — Tune price, timer, R3 hold time, ammo caps, crate drops, damage, and scene caching in the OpenRAC launcher's **Mods** tab.

---

## Controls at a Glance

| Situation | Button | Action |
|---|---|---|
| **Quick Select ring** | **Hold Triangle** → **R1** | Flip to **page 2** to find and equip Giant Clank |
| **Pause → Weapons grid** | **R2** | Flip to **page 2** of the Weapons grid |
| **On foot** *(Giant Clank equipped)* | **Circle** | Transform into Giant Clank (costs 1 charge) |
| **As Giant Clank** | **Circle** | Fire homing **GC Rockets** (tap or hold) |
| **As Giant Clank** | **Square** | **3-hit punch combo** with lunge (free) |
| **As Giant Clank** | **Triangle** | **Charged Cannon Blast** (or open nearby vendor / board ship) |
| **As Giant Clank** | **Cross** | **Heavy jump & stomp** shockwave (free) |
| **As Giant Clank** | **Hold R3** *(0.5 s)* | Shrink back into Ratchet (free) |

See [docs/CONTROLS.md](docs/CONTROLS.md) for the complete controls reference, HUD guide, and small details.

---

## Quick Install & Requirements

**Requirements:**
- **OpenRAC launcher 1.2.0 or newer** (Mod SDK interface **1.42+**).
- ***Ratchet & Clank* (2002)** installed in OpenRAC: **PAL v2.00** or **NTSC-U v1.00** (verified feature parity).
- ***Ratchet & Clank 2: Going Commando*** installed in OpenRAC (NTSC-U v1.01, NTSC-U v2.00, or PAL) — required because the mod decodes three HUD icons from it at run time.
- **Platforms:** **Windows (`x86_64`)** is tested; **Android (`arm64-v8a`)** is experimental; **Linux** and **macOS** are built by CI but not yet playtested.

**Install:**
1. Open the OpenRAC launcher → **Mods** tab → import the Giant Clank mod archive and enable it.
2. *(Optional)* Click **Settings** to adjust price, timer, ammo caps, or damage (applied on next game start).
3. Launch *Ratchet & Clank*, buy **Giant Clank** at any Gadgetron vendor, open Quick Select (**Hold Triangle** → **R1**), equip him, and press **Circle** to transform.

On first launch, the mod builds a local `gc/` cache folder beside the plugin from your own game data (~70 MB on desktop with exact transformation scenes). You can delete `gc/` anytime and it will regenerate cleanly.

See [docs/INSTALL.md](docs/INSTALL.md) for full details and [docs/FAQ.md](docs/FAQ.md) for common questions.

---

## Documentation

| For Players | For Developers & Contributors |
|---|---|
| [Controls](docs/CONTROLS.md) — Every button in every situation, HUD, and small details | [Developing & Building](docs/DEVELOPING.md) — Build from source, SDK, headless tests |
| [What It Does](docs/WHAT-IT-DOES.md) — Full overview of gameplay, economy, and saves | [Design](docs/DESIGN.md) — Under-the-hood architecture & hooks |
| [Features](docs/FEATURES.md) — Every feature, why it exists, and how to use it | [Parity](docs/PARITY.md) — PAL v2.00 vs. NTSC-U v1.00 verification |
| [Vs. Native](docs/VS-NATIVE.md) — What changed vs. Quartu / Veldin II | [Limitations](docs/LIMITATIONS.md) — Known SDK & engine limits |
| [Install & Requirements](docs/INSTALL.md) — Discs, platforms, first-run cache | [Contributing](CONTRIBUTING.md) — Bug-fix PR policy & checklist |
| [Settings](docs/SETTINGS.md) — All 30 launcher settings | |
| [FAQ](docs/FAQ.md) — Common player questions | |

---

## AI Use

<div align="center">
  <img src="docs/assets/third-party/ai-use.gif" alt="AI Use" width="320" />
</div>

---

## License & Credits

Created by **Clank700** and released under the [MIT License](LICENSE). See [CREDITS.md](CREDITS.md) for upstream OpenRAC credits, third-party notices, and trademark disclaimers.

<sub><em>Ratchet &amp; Clank is a trademark of Sony Interactive Entertainment, developed by Insomniac Games. Giant Clank Unleashed is an unofficial fan mod, not affiliated with Sony, Insomniac Games, or the OpenRAC maintainers. Gameplay stills are shown for illustration only.</em></sub>
