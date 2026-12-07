## Bug Fix Summary
- **Issue fixed:** #
- **Root cause:**
- **Fix:**

## Parity & Testing
- **Discs tested:**
  - [ ] RAC1 PAL v2.00 (`SCES-50916`)
  - [ ] RAC1 NTSC-U v1.00 (`SCUS-97199`)
- **Platforms tested:**
  - [ ] Windows (`x86_64`)
  - [ ] Android (`arm64-v8a`)
- **Checks run:**
  - [ ] Release build succeeds (`cmake --build build --config Release`)
  - [ ] `python3 tools/parity.py` passes (0 unexpected diffs, 0 refused SDK calls)
  - [ ] Headless repro via `tools/run.cjs` verified

## Checklist
- [ ] This PR is a **bug fix only** (no new features).
- [ ] Uses only the game's own routines/assets at run time (zero bundled game assets).
- [ ] Builds against the SDK interface declared in `openrac-mod.json` (no SDK additions, no old-SDK fallbacks).
- [ ] No local machine paths, usernames, or metadata added.
