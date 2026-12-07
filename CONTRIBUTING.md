# Contributing to Giant Clank Unleashed

Thank you for your interest in **Giant Clank Unleashed**!

## Policy: Bug-Fix PRs Only

- **Pull requests for bug fixes are welcome.**
- **Pull requests for new features are not accepted.** Feature direction is decided by the maintainer. If you have a feature idea or suggestion, please open a **GitHub Discussion** instead of a PR.

### What counts as a bug
- Crashes, freezes, or softlocks caused by the mod.
- Behaviour that contradicts the documented behaviour in [docs/FEATURES.md](docs/FEATURES.md) / [docs/VS-NATIVE.md](docs/VS-NATIVE.md) or the game's own native routines.
- PAL v2.00 vs. NTSC-U v1.00 or Windows vs. Android ARM64 parity regressions.
- Save-slot or memory-card corruption / scrubbing failures.

### What does **not** count as a bug
- Balance opinions or taste tweaks (use the launcher's mod settings — see [docs/SETTINGS.md](docs/SETTINGS.md)).
- Feature requests ("please add X") — use GitHub Discussions.
- Conflicts with other third-party mods without a minimal reproduction.
- Issues that still reproduce with the Giant Clank mod disabled (report those to [OpenRAC](https://github.com/OpenRAC/OpenRAC)).

---

## Required Evidence for Bug Reports

Every bug report must include:
1. **Game version:** PAL v2.00 (`SCES-50916`) or NTSC-U v1.00 (`SCUS-97199`), plus your RAC2 disc region/version.
2. **Platform:** Windows (`x86_64`) or Android (`arm64-v8a`) (or Linux/macOS if self-built).
3. **Versions:** OpenRAC release/commit, OpenRAC SDK interface version, and Giant Clank mod version/commit.
4. **Exact reproduction steps** (level, save state, settings if non-default).
5. **Expected vs. actual behaviour.**
6. **Log excerpt** containing the `[mod giant-clank]` lines.
7. **Screenshot or short clip** when visual.
8. **Mod-off check:** Confirm whether the issue still happens with Giant Clank disabled.

---

## Conventions for Bug-Fix PRs

1. **Version parity (PAL + NTSC-U + Android):**
   - Every fix must work identically on **PAL v2.00**, **NTSC-U v1.00**, and **Android ARM64**.
   - Disc-specific addresses and symbol names belong in `src/gcnames.cpp`.
   - Run `python3 tools/parity.py` whenever your fix touches gameplay, HUD, audio, vendor, or crate hooks, and state clearly in your PR which discs and platforms you tested.
2. **SDK parity:**
   - Build against the SDK interface declared in `openrac-mod.json`.
   - **No SDK additions** and **no fallback code for older SDKs**.
   - Do not bump `openrac-mod.json` `api` or `sdk.lock` unless asked by the maintainer.
3. **Native-parity & zero-assets rule:**
   - Use only the game's own routines, models, textures, text, and sounds decoded at run time from the user's discs.
   - Never commit game assets, extracted data, copyrighted media, or local machine paths.
4. **Small, focused PRs & clear commits:**
   - Keep each PR focused on one bug with minimal diff.
   - Write clear imperative commit subjects (e.g., `ammo_crates: clamp partial pickup on full pool`) explaining the root cause and fix in the body.
5. **Checks before opening a PR:**
   - Release build succeeds on desktop (`cmake --build build --config Release`).
   - Android ARM64 build succeeds if you have the NDK installed (or passes CI).
   - Headless reproduction / regression test via `tools/run.cjs` and `tools/parity.py` passes with zero refused SDK calls and zero unexpected diffs.
