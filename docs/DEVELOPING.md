# Developing & Building

Technical guide for building, testing, and verifying **Giant Clank Unleashed** from source. Players do not need anything on this page — see [INSTALL.md](INSTALL.md).

For architecture internals, see [DESIGN.md](DESIGN.md), [PARITY.md](PARITY.md), and [LIMITATIONS.md](LIMITATIONS.md).

---

## Prerequisites

- **CMake** 3.20+ and **Ninja**
- **C++17 compiler** (MSVC / Clang / GCC; Android NDK r26+ for `android-arm64`)
- **Python 3.12+** (for `tools/fetch_sdk.py`, `tools/parity.py`, `tools/dev.py`)
- **Node.js** (for headless runs via `tools/run.cjs`)
- **OpenRAC Mod SDK** interface **1.42 or newer** (declared in `openrac-mod.json`).

> **Note on `sdk.lock`:** `sdk.lock` is used by CI (`tools/fetch_sdk.py`) to fetch a pinned published SDK release. When building against a local OpenRAC checkout (for example `develop`), pass `-DGC_SDK_DIR=<path/to/openrac/sdk>` (or `-DOPENRAC_SDK=<path>`).

---

## Building from Source

### Desktop (Windows / Linux / macOS)

```sh
# Option A: fetch pinned SDK from sdk.lock
python3 tools/fetch_sdk.py
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build

# Option B: build against a local OpenRAC SDK checkout
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release -DGC_SDK_DIR=/path/to/openrac/sdk
cmake --build build
```

For developer builds with `GC_DEBUG_*` environment knobs compiled in (required by `tools/parity.py` and `tools/run.cjs`), add `-DGC_DEV=ON`:

```sh
cmake -S . -B build-dev -G Ninja -DCMAKE_BUILD_TYPE=Release -DGC_DEV=ON -DGC_SDK_DIR=/path/to/openrac/sdk
cmake --build build-dev
```

### Android (`arm64-v8a`)

```sh
cmake -S . -B build-android -G Ninja \
  -DCMAKE_BUILD_TYPE=Release \
  -DGC_SDK_DIR=/path/to/openrac/sdk \
  -DCMAKE_TOOLCHAIN_FILE="$ANDROID_NDK_HOME/build/cmake/android.toolchain.cmake" \
  -DANDROID_ABI=arm64-v8a \
  -DANDROID_PLATFORM=android-28 \
  -DANDROID_STL=c++_static
cmake --build build-android
```

### Packaging

```sh
python3 /path/to/openrac/sdk/tools/package_mod.py build/package/giant_clank -o dist
```

`CMakeLists.txt` enforces at configure time that `openrac-mod.json` has no `assets` field so packages always ship code only.

---

## Headless Testing & PAL / NTSC-U Parity

The mod ships two test harnesses (require a `-DGC_DEV=ON` build and local OpenRAC PAL + NTSC-U port executables and game data):

- **Single headless run (`tools/run.cjs`):**
  ```sh
  OPENRAC_EXE=/path/to/openrac-rac1-pal OPENRAC_DATA=/path/to/rac1/data \
    node tools/run.cjs my_test --level 1 --frames 1800 --pkg build-dev/package/giant_clank --env GC_OWNED=1
  ```
- **PAL vs. NTSC-U parity suite (`tools/parity.py`):**
  ```sh
  OPENRAC_PORT_DIR=/path/to/port/build/release \
  OPENRAC_PAL_DATA=/path/to/pal/data \
  OPENRAC_NTSC_DATA=/path/to/ntsc/data \
  GC_PKG=build-dev/package/giant_clank \
    python3 tools/parity.py --jobs 2
  ```
  Runs all 6 scenarios (`novalis`, `vendor`, `quartu`, `vendor_boxes`, `crates_pickup`, `explosive_crate`) side-by-side on PAL and NTSC-U and verifies that every resolved symbol, tracked event, and masked log message matches with zero refused SDK calls.
- **All-in-one helper (`tools/dev.py`):**
  ```sh
  python3 tools/dev.py build    # build dev, release, and Android targets
  python3 tools/dev.py parity   # run parallel PAL + NTSC-U parity suite
  python3 tools/dev.py deploy   # copy release package to dist/giant_clank
  python3 tools/dev.py all      # build -> parity -> deploy
  ```

---

## Hard Rules for Contributors

1. **No game assets in the repo** — everything is decoded at run time from the user's own discs.
2. **SDK interface parity** — build against the SDK interface declared in `openrac-mod.json`; no SDK additions and no fallback paths for older SDKs.
3. **PAL + NTSC-U + Android parity** — every fix must resolve and behave identically on PAL v2.00, NTSC-U v1.00, and Android ARM64.
