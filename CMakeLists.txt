# Giant Clank for Ratchet & Clank, a native mod for OpenRAC (docs/port/MODS.md).
#
#   python3 tools/fetch_sdk.py                     # the SDK sdk.lock pins, into .sdk/
#   cmake -S . -B build -G Ninja                   # or -DOPENRAC_SDK=<an unpacked SDK or sdk/ of an OpenRAC checkout>
#   cmake --build build
#   python3 .sdk/openrac-mod-sdk-*/tools/package_mod.py build/package/giant_clank
cmake_minimum_required(VERSION 3.20)
project(giant_clank LANGUAGES C CXX)

# GC_SDK_DIR: the SDK to build against, a folder with include/openrac/ and cmake/ (an unpacked SDK, or sdk/ of an OpenRAC checkout; the same as OPENRAC_SDK).
# The default is the published SDK in sdk.lock. An integration SDK enables optional features
# when the port also provides them.
set(GC_SDK_DIR "" CACHE PATH "OpenRAC mod SDK folder to build against (default: the version sdk.lock pins)")
if(GC_SDK_DIR AND NOT DEFINED OPENRAC_SDK)
  set(OPENRAC_SDK "${GC_SDK_DIR}")
endif()
if(NOT OpenRACMod_DIR)
  if(DEFINED OPENRAC_SDK)
    set(OpenRACMod_DIR "${OPENRAC_SDK}/cmake")
  elseif(EXISTS "${CMAKE_CURRENT_SOURCE_DIR}/sdk.lock")
    file(READ "${CMAKE_CURRENT_SOURCE_DIR}/sdk.lock" lock)
    string(JSON sdk_version GET "${lock}" version)
    set(OpenRACMod_DIR "${CMAKE_CURRENT_SOURCE_DIR}/.sdk/openrac-mod-sdk-${sdk_version}/cmake")
    if(NOT EXISTS "${OpenRACMod_DIR}/OpenRACModConfig.cmake")
      message(FATAL_ERROR "No OpenRAC mod SDK ${sdk_version}: run python3 tools/fetch_sdk.py first "
                          "(or pass -DOPENRAC_SDK=<an unpacked SDK>)")
    endif()
  endif()
endif()
find_package(OpenRACMod 1.0 REQUIRED)

# The SDK packages any directory named by the manifest's assets field. Player-
# generated game files can live beside the installed DLL, so forbid that field.
file(READ "${CMAKE_CURRENT_SOURCE_DIR}/openrac-mod.json" mod_manifest)
string(JSON asset_field ERROR_VARIABLE asset_field_error TYPE "${mod_manifest}" assets)
if(NOT asset_field_error)
  message(FATAL_ERROR "Giant Clank packages ship code only. Remove assets from openrac-mod.json.")
endif()

# The local integration SDK has its own layout after interface 1.18. A library
# compiled with those headers must advertise that SDK's version, even when
# the same sources also compile with the public 1.20 SDK.
file(STRINGS "${OPENRAC_MOD_SDK_DIR}/include/openrac/openrac_mod.h" sdk_minor_line
     REGEX "^#define OPENRAC_MOD_API_MINOR [0-9]+")
string(REGEX REPLACE "^#define OPENRAC_MOD_API_MINOR ([0-9]+).*" "\\1" sdk_minor "${sdk_minor_line}")
set(package_manifest "${CMAKE_CURRENT_SOURCE_DIR}/openrac-mod.json")
if(sdk_minor GREATER 20)
  set(package_manifest "${CMAKE_CURRENT_BINARY_DIR}/integration-manifest/openrac-mod.json")
  string(JSON integration_manifest SET "${mod_manifest}" api "\"1.${sdk_minor}\"")
  file(WRITE "${package_manifest}" "${integration_manifest}\n")
  configure_file(README.md integration-manifest/README.md COPYONLY)
  configure_file(LICENSE integration-manifest/LICENSE COPYONLY)
endif()

openrac_add_mod(giant_clank MANIFEST "${package_manifest}" SOURCES src/mod.cpp src/gc_model.cpp src/combat.cpp src/blast_native.cpp src/circle_fx.cpp src/shop.cpp src/ammo_crates.cpp src/ammo_models.cpp src/ammo_view.cpp src/sounds.cpp src/hudgfx.cpp src/fx.cpp src/rider_model.cpp src/transform_scene.cpp src/scene_clip.cpp src/assets/disc.cpp src/assets/wad.cpp src/assets/snd.cpp src/assets/particles.cpp src/assets/hud.cpp src/hud_icons.cpp src/gamedata.cpp src/gcnames.cpp src/quick_select.cpp)

# Developer build: the GC_* environment knobs (reference mode, test wallet, debug logs) are compiled in.
option(GC_DEV "developer knobs through the environment (tools/run.cjs)" OFF)
if(GC_DEV)
  target_compile_definitions(giant_clank PRIVATE GC_DEV=1)
elseif(ANDROID AND CMAKE_STRIP)
  get_target_property(package_dir giant_clank OPENRAC_MOD_PACKAGE_DIR)
  add_custom_command(TARGET giant_clank POST_BUILD
    COMMAND "${CMAKE_STRIP}" --strip-debug "${package_dir}/lib/android-arm64/giant_clank.so"
    VERBATIM)
endif()
