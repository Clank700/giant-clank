# 123 - NTSC-U 1.00 static port of the Giant Clank mod

Work on the NTSC-U 1.00 address table, written while the NTSC-U disc was brought up. Local notes; the final state is in WHAT-IT-DOES.md.
No NTSC-U disc or level data exists locally, so NOTHING here was run on NTSC. It is verified statically (evidence below) and by keeping PAL bit-identical.
Work list: `121-version-audit.md`. Dev tool: `tools/ntsc_check.py` (`py -3.12 -I -B tools/ntsc_check.py`).

## Evidence kinds (the only ones used)
- BYTES: `tools/ntsc_check.py` scans the PAL boot exe (`SCES_509.16`) for the code that forms a PAL address (gp-relative access or lui+addiu/load/store), cuts a 21-word window of relocation-insensitive MIPS words (address immediates and jump targets masked), finds that window exactly once in the NTSC-U exe (`SCUS_971.99`) and rebuilds the NTSC address from the matching instruction. Functions: first 12 masked words searched in the NTSC exe, claim must be among the (usually unique) matches. gp PAL 0x166D00, NTSC 0x166C00 (read from the entry code by the tool).
- PORT: `port/game/rac1-ntsc/host/rac1_version.h` (`RAC1_ADDR_*`) and `port/game/rac1/game_state.cpp` `kRac1NtscLevels`.
- ROW: `games/rac1/decomp/config/names_ntsc.tsv` "at US boot/level NN 0x..., US/PAL address translation (code of both refers to it)" (the NTSC decomp's own translation).
- MAP: decomp `config/overlays/us_map.tsv` (PAL->NTSC function map, method `fingerprint` 1.00 = identical masked instructions).
- SRC: the same function read in both decomps (`decomp/src/...` vs `ntsc-decomp/src/...`), statement for statement.
- LAYOUT: `ntsc-decomp/src/check/hero_layout_check.c`, `include/rnc/input/pad_state.h`, `hud_state.h`.
Interpolation between neighbours (the audit's MED/LOW "-0x300" guesses) is NOT accepted: such an item is UNKNOWN.

## 1. Function symbols (`gcnames.cpp`, `fname()`): every PAL `func_*` lookup goes through it
PAL: name passes through unchanged. NTSC: table row, or no row -> resolves to nothing + one info line (the caller's null check turns the feature off).
| PAL | NTSC-U | evidence | status |
|---|---|---|---|
| 33 boot functions (malloc_r, free_r, snd_BankLoadByLoc 0x12E060, allocate_voice_slot, GetIconFrame, queue_animation_update, hud apply/remove, fast math, random_*, matrix_to_euler, blend/set_moby_animation, build_look_at, BuildSphericalOffset, try_set_help_message 0x215F80, 0x215570, create_part, CreateMoby, DeleteMoby, ...) | `FUN_<addr>` (full list: `gcnames.cpp`, or `GC_DEBUG_DISCTABLE=1`) | BYTES unique match, == ROW == MAP | VERIFIED. Exceptions: scale_ticks 0x1F9850 -> 0x1F96F8 (three twin functions, bytes cannot pick; PORT `hand/game_fastfunc.c:263`, the mod already used it), multiply_global_factor 0x1F9878 -> 0x1F96B0 (three twins; picked by its data reference: it reads 0x15ED64 at +0 and +0x14 exactly as PAL reads 0x15EE64) |
| 36 level-overlay functions `func_L00_*` / `func_L15_*` (camera setters 002E9900/002E9968, vendor open 0029BA20, init 0029C9E8, particles, coll, random_int, spring_turn, hit descriptors, ...) | `FUN_L00_*` / `FUN_L15_*` | MAP fingerprint 1.00 (+ ROW names; open_vendor_menu/ Item_Give/ Class751/ vendor hooks equal the SDK's own NTSC hook symbols) | MED: no level binary exists locally to byte-check; small functions (24-64 bytes: add_vectors, lensq, make_hit_descriptor, camera setters) keep the constant PAL->NTSC offset of their neighbours |
| func_L00_0025D390 GetFlaggedPvarWord | FUN_002141f8 (level 0: 0x25C338) | all 12 words match, unique in the NTSC-U level-0 text, same preceding code; run-time answers equal PAL's on live mobys (level 1) | VERIFIED |
| func_L00_00217718 set_race_camera, func_L00_00299B68 start_scene | - | MAP method `aligned` 0.98 / 0.85, not a fingerprint match | UNKNOWN (only the developer reference mode uses them) |
| func_L00_002514B8, func_00218930 | - | rider keeps its own NTSC branch (boot FUN_0020d580); alloc_part_slot only probed | not in table |

## 2. Data addresses (`gcmod::Disc`, `disc_for()`): PAL value = what the mod always used
| item | PAL | NTSC-U | evidence | status |
|---|---|---|---|---|
| hero / bolts / ammo / owned | 13F450 / 15EE98 / 13D530 / 13D5C8 | 13F350 / 15ED98 / 13D428 / 13D4C0 | BYTES (23/2/3/21 sites) + PORT | VERIFIED |
| info_table, prices_exe, fallback_text | 1864D0, 1E02B0, 199A68 | 1863D0, 1DFFB0, 199968 | BYTES (20/9/1 sites) | VERIFIED |
| price_l0, defs_l0 | 1C43B0, 179BC0 | 1C40B0, 179AC0 | SRC (`D_L00_001C40B0` in update_weapon_hud_state; item_defs ROW) | VERIFIED |
| dialog_l0, vendor_info_l0 | 1CA7C0, 1C2488 | 1CA4C0, 1C2108 | ROW (vendor_menu, vendor_sound) | VERIFIED |
| hud_arena, chan_records, impure_ptr | 19A4E8, 199C60, 12F86C | 19A3E8, 199B60, 12F76C | BYTES (20/5/12 sites) + ROW | VERIFIED |
| gs cursor / start / base | 15EF74 / 78 / 8C | 15EE74 / 78 / 8C | BYTES + ROW | VERIFIED |
| pause_menu, weapon_cells | 1D5F70, 1CF4A0 | 1D5BF0, 1CF120 | BYTES (41/1) + ROW | VERIFIED |
| help owner / help message words | 15F6B4, 161388 | 15F5D4, 161288 | BYTES (3 sites each) + PORT | VERIFIED |
| ship message id | 0x53E9 | 0x53E4 | SRC: PAL `sound_playback.c:211` try_set_help_message(2, 0x53E9) vs NTSC `update_moby_proximity_interaction.c:88` (2, 0x53E4) | VERIFIED. NOTE: PAL v2.00 text ids are +5 vs NTSC/PAL v1 |
| vendor prompt id | 0x53E8 | 0x53E3 | SRC: PAL `bolts_and_wrench.c:791` (1, 0x53E8) vs NTSC `vendor.c:411` (1, 0x53E3) | VERIFIED |
| ship_index (+2 cleared on boarding) | 13E156 | 13E056 | ROW + BYTES-consistent (-0x100) | VERIFIED |
| ship request (level 0) | 15F710 | 15F630 | SRC: `ship_level_exit_requested = 1` vs `D_L00_0015F630 = 1`, same statement | VERIFIED |
| clip_table / tint_block / hurt voice pool / camera_pos | 160134 / 15F430 / 13E650 / 187180 | 160034 / 15F330 / 13E550 / 187080 | BYTES (6/1/24 sites), ROW voice_pool, camera_position, PORT | VERIFIED (tint: 1 site) |
| l01_camera, l15_camera | 1672C0, 167300 | 167240, 167280 | ROW `D_L01_001672C0`, `D_L15_00167300` (+ PORT kRac1NtscLevels[1]) | VERIFIED |
| item selector (level 0) | 15F674 | 15F594 | ROW `D_L02/L05_0015F674` (as the mod already used) | MED (no L00 row) |
| view context per level [19] | PAL col 3 | `kRac1NtscLevels` col 3 (16CA40, 16CEC0, ...) | PORT; PAL col checked equal to the mod's old table | VERIFIED |
| language | 15EE88 | 15ED88 (mod keeps forcing 1: English only) | BYTES + ROW | VERIFIED |
| ticks per second | 60 | 60 | measured (port) | - |
| hud_tan_ratio | 0.756 | 0.775 | `update_view_context.c:82-86`: `pal_mode ? 0.756 : 0.775`; the NTSC disc runs the 0.775 branch. The port's `kRac1Ntsc` 0.756 ("not yet measured") is the port's inaccuracy, not the mod's | VERIFIED (decomp source) |
| scene clock | 50/s, 80 per chunk | 60/s, 96 per chunk | `update_cutscene_playback.c:770` `pal_mode ? 0x50 : 0x60`; 1.6 s a chunk either way | decomp VERIFIED; NTSC scene sector layout UNVERIFIED (needs disc) |
| weapon-SDK: acquired, hand, preview poses | 13D5F0, 1404E0, 1E0708 | 13D4E8, 1403E0, 1E0408 | BYTES (2/-/4 sites) + ROW items_acquired/preview_placements; hand = hero+0x1090 (LAYOUT `HERO_OFFSET_CHECK(items,0x1090)`) | VERIFIED |
| weapon-SDK: wheel table, index, hud pair | 15FB78, 15F80C, 15FA44 | 15FAC0, 15F72C, 15F96C | SRC: initialize_eight_slot_hud_selector (PAL `weapon_hud_and_counters.c:1051` vs NTSC `draw_hud_item_selector_panel.c:176`: statement 2 `D_L00_0015FAC0 = ...`, `D_L00_0015F72C = 0`; width/height 15F7F8/FC <-> 15F718/1C and slot count 15FB48 <-> 15FA90 agree) and update_weapon_hud_state (`D_hud_pair[0/1]` <-> `D_L00_0015F96C/F970`) | VERIFIED (source pairing) |
| weapon-SDK: held / pressed button words | 13CC00 / 13CC04 | 13CB00 / 13CB04 | LAYOUT: `controller_state` PAL 13CA40 -> NTSC 13C940 (PORT), +0x1C0/+0x1C4 (`pad_state.h`; NTSC src names `D_0013CB04`). The audit's "0x13C940" was the struct BASE: corrected | VERIFIED |
| weapon-SDK: HUD show function | func_L00_002367A8 | FUN_L00_00235e18 (128 bytes), 150 ticks = 2.5 s at 60 | MAP fingerprint 1.00 | MED |

## 3. Behaviour per feature on NTSC-U after this work
Enabled (every input verified): ship boarding prompt + resume, scene FOV, Novalis water hook (Class751), HUD icons (arena injection), Ratchet-hurt voice suppression, engine tint block (the SDK subtract blend is preferred when present), camera setters, vendor visit from Giant Clank, help message, scene clock, weapon registration (port commit 08933d0/82b1cfb; the mod falls back to "transformation only" with one info line when the port refuses).
Nothing is switched off any more (sounds: 3e; vendor row: 3d).

## 3b. Native blast and Circle effects on NTSC-U (enabled)
The level-0/level-15 addresses (tracked moby, hit list, lights, CollisionHit, hero moby, class tables, frame constants, palettes, camera blast template, owner life, texture/smoke pointers, glow gate) were mapped by evidence (ROW/SRC/MAP/BYTES) and the three swapped-parameter particle routines (shrink, puff, glow) are called through wrappers that reorder the arguments per disc (`circle_fx.cpp`, `ShrinkCall/PuffCall/GlowCall`). Run-time check (dev knob `GC_DEBUG_L15CHECK=1`, level 15): the game's memory at the template (0x50 bytes) and both palettes equals what the mod reads from the disc image, on PAL and NTSC-U, once the image base is the overlay's load address + 0x40 (PAL 0x15F040, NTSC-U 0x15EF40; the earlier base 0x15FAB0 only matched the palettes by chance, and read the camera blast template from unrelated strings on PAL too). A scripted level-4 run (transform, Circle rockets, Triangle blast, contacts) shows the charge streaks, red light, fireball, shock sphere and sparks on NTSC-U like on PAL, `exit 0`.

## 3c. Native ammo boxes on NTSC-U (enabled)
The mod queues the game's own HUD ammo element (init/update/draw per level overlay) on NTSC-U exactly as on PAL (`hud_native_ammo_update`, `kElemByLevelNtsc`). The first table was derived by treating each level overlay blob as one flat image from its load address; that is wrong, because a blob is a list of sections (`.lit, .bss, .data, ..., .text`) placed at their own destination addresses (port `assets/disc/overlay.cpp`), so nine levels were off by 0x10..0x70 and the game logged `call to code address ... which no function of the port has`. The corrected rows are the ones in the NTSC decomp's `config/us/levels/functions.tsv` and the port's generated overlay tables. Verified at run time on levels 1-18: no such error, and the element's record (fade bytes 0x808, shown value) equals PAL's. The same section rule applies to any other flat-image pairing done with `tools/ntsc_check_overlay.py` before this fix.

## 3d. Vendor row on NTSC-U (enabled)
The vendor placement tables are at NTSC-U 0x1C8900 / 0x1C8FF0 / 0x1C9930 (PAL 0x1C8C00 / 0x1C92F0 / 0x1C9C30, all -0x300; NTSC decomp `vendor_menu.c`, port-generated `OPENRAC_LDATA(0, ...)`). Run-time check (`GC_DEBUG_L15CHECK=1`, level 1): a hash of each table's live bytes is identical on PAL and NTSC-U, and the row build log (Giant Clank + ammunition rows) is identical.

## 3e. Giant Clank's sounds on NTSC-U (enabled)
The sound code reads the same bank ids and byte-identical `SoundDef` records from the NTSC-U disc and every function and data address it uses is paired. One difference found at run time: the NTSC-U port build skips `malloc_extend_top`, so `_malloc_r` answers 0 for the definition blocks (the same limit the HUD injection works around). The blocks come from the game's own `_sbrk_r`, carved from one chunk. Run-time check on level 4: the sound log lines and the played bank ids (221, 223, 224, 226, 229, 210) equal PAL's.

## 4. What is still unpaired on NTSC-U (none of it is used by the released mod)
- `func_L00_00217718` set_race_camera, `func_L00_00299B68` start_scene, `func_00218930` alloc_part_slot: only the developer reference mode (`GC_DEBUG_NATIVESCENE` / `GC_DEBUG_MODSCENE`) and a probe read them.
- Developer-only code (`GC_DEBUG_*`, reference mode, TRIFX watches) still carries PAL constants; a release build's `dev_env` returns null so none of it runs.

## 5. PAL proof
Baseline = a build of the parent commit 76f214e (the native-pv worktree itself has moved on). Harness `node tools/run.cjs ... --level 4 --frames 1500 --press ... --env GC_OWNED=1 --env GC_DEBUG_GIVE=1 --shot 100:600`: 26 mod log lines (timings normalised) and 9 screenshots; after each commit the log lines are identical and all 9 PNGs are byte-identical. Two baseline runs are also identical to each other, so the harness is deterministic. `GC_DEBUG_DISCTABLE=1` logs both discs' resolved tables and the symbol map (80 lines) for inspection without a disc.

## 6. NTSC-U runtime bring-up (2026-11-20)
- **Port build**: `openrac-rac1-ntsc.exe` built from the OpenRAC integration branch, with a local NTSC-U extraction.
- **Crash reproduced (a headless run, exit 3, frame 1108)**:
  - `Reason: read at game address 0x40800000, which is not mapped` inside `game_FUN_L00_00259888` (`find_moby_hit.c:402`) immediately on Giant Clank's Square punch.
  - **Root cause (MIPS EABI vs host C parameter order)**: In MIPS EABI, integer registers (`$a0-$a3`) and float registers (`$f12-$f15`) are independent, so PAL and NTSC decomps sometimes place `float` parameters in different positions in the C signature. In host C, `0x40800000` (`4.0f`) was passed as `direction_vector` (`gaddr`) to `game_FUN_L00_00259888`.
- **Full 69-symbol PAL vs NTSC C signature audit (`functions.c` + `game_protos.h`)**:
  - Exactly 5 of the 69 mapped symbols in `gcnames.cpp` have swapped int/float parameter order between PAL and NTSC:
    1. `func_L00_0025A8C0` (`(I,I,I,I,F)`) vs `FUN_L00_00259888` (`(I,I,I,F,I)`) — **active on NTSC-U (`combat.cpp`, `punch_hands`) — caused the `0x40800000` crash**.
    2. `func_L00_002E9900` (`(F,F,I)`) vs `FUN_L00_002e8450` (`(I,F,F)`) — **active on NTSC-U (`mod.cpp`, `FollowCamera_ApplyOverrides`) — passed `cam_dist/cam_ease` with uninitialized `copy_slot`**.
    3. `func_L00_0026B890` (`(I*7,F,I,F)`) vs `FUN_L00_0026a9f0` (`(I*8,F,F)`) — gated off (`D.native_fx = false`).
    4. `func_L00_0026CA10` (`(I*8,F)`) vs `FUN_L00_0026bb70` (`(I*4,F,I*4)`) — gated off (`D.native_fx = false`).
    5. `func_L00_002ADBB0` (`(I*3,F,I*5)`) vs `FUN_L00_002ac910` (`(I*8,F)`) — gated off (`D.native_fx = false`).
- **Fix**: Branched both active callers (`src/combat.cpp` `punch_hands`, `src/mod.cpp` `FollowCamera_ApplyOverrides`) on `mod.version() == "ntsc"` to call with the exact NTSC C parameter order while leaving PAL calls unchanged.
- **Verification**:
  - NTSC-U full transform + 3-hit Square punch combo + Circle rockets + Triangle charge/blast + Cross jump + untransform: a headless run (1900 frames, `exit 0`, `bolts 0 -> 69`, HUD tiles injected, weapon registered, zero crashes) and a headless run (2000 frames, `exit 0`, `CAMNAT` confirmed smooth follow-camera ease to exact `14.00`-unit distance).
  - PAL A/B byte-identical check (two headless runs, level 4, 1500 frames, `--shot 200:600`): **5/5 PNGs SHA-256 byte-identical**.
