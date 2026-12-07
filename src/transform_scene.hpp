// transform_scene: plays RAC1's Quartu / Veldin II transformation scenes (Clank -> Giant Clank and back) in any level,
// without the game's scene engine. Namespace gcmod. Implementation: transform_scene.cpp. Built on scene_clip (the scene
// reader, read from the player's disc at run time) and gc::Model. Nothing of the game is shipped.
//
// SCENES
//   8  Quartu, Clank -> Giant Clank (level 15, PAL, 165 ticks)
//   9  Quartu, Giant Clank -> exit (level 15, 161 ticks)
//   6  Veldin II, the way in (level 18, 165 ticks); used only when the disc has it (has_scene(6))
//   The scene clock is PAL: 50 ticks per second, one scene tick per logic tick.
//
// WHAT step() RETURNS PER TICK (TransformFrame)
//   Every position is in the world, after the mapping that puts the scene's Giant Clank track point at the hero's feet
//   and turns the scene's yaw into the hero's yaw (findings/15-transformation-spec.md sections 3, 4, 6):
//       p' = H + Rz(Dt) (p - A(t)),   Dt = hero_yaw - scene_yaw,   camera rows' = Rz(Dt) rows
//   with H the hero's feet, A(t) the scene's Giant Clank track at the tick, Rz a rotation about world Z.
//   The scene yaw is a hypothesis (kQuartuGiantYaw, kVeldinGiantYaw below); findings section 3 gives the test that decides it.
//
// HOW THE CALLER DRAWS IT
//   Giant Clank, part j (the parts of the caller's gc::Model, the same ones the mod draws now):
//       M_j = Translate(giant_origin) * Rz(models_yaw) * Scale(kGiantScale) * giant_joint_world[j]
//   Clank, part j (the parts written by load(), prop path clank_part_prop_path(j)):
//       M_j = Translate(clank_origin) * Rz(models_yaw) * Scale(kClank10Scale) * clank_joint_world[j]
//   Both joint matrices are model space (column-major gc::Mat4); drawMatrix(j) = modelMatrix * joint_world[j] as in
//   gc_model.hpp. Scale(s) is uniform. Post-scale joints (Clank) are already inside clank_joint_world.
//   Camera: frame.camera (eye and the three unit rows, the openrac_camera of the SDK) with frame.camera_valid. The SDK's
//   openrac_camera has no field of view, so the scene's vertical fov is returned as tan_half_fov (0.414112 = 45 degrees in
//   scene 8); the caller decides what to do with it (camera_set cannot take it: the game's own fov stays).
//
// DATA
//   disc image (the player's): level 15 scenes 8 and 9, level 18 scene 6 when present (scene_clip LoadScene).
//   Giant Clank: the caller's loaded gc::Model (moby_419.glb, 84 joints, the scene's class 419).
//   Clank: moby_10.glb (class 10, 75 joints; the port export). load() writes it as rigid parts under
//   <plugin>/gc/clank10/mobys (textures under <plugin>/gc/clank10/textures), like gc::build_rider_parts does.
//
// KNOWN GAPS (see the report in the test and findings 15)
//   - The scene's class 10 is taken to face the same way as Giant Clank in the scene (no yaw on disc for it).
//   - moby_10.glb's second skinned mesh (moby_10_metal, the chrome packets, 508 vertices, 126 on the head's joint 9) is read
//     by gc::Model since finding 28 (every skinned mesh node). Giant Clank's model has one mesh node: its output is unchanged.
//   - The scene's joint 0 of Giant Clank carries an inherited scale of 0.667 in every key (finding 28); not explained.
//   - The Clank size: the export at 0.2083 (kClank10Scale) gives a Clank 0.83 times the level 6 Clank's height. Unverified.
//   - Nothing was rendered; the checks are numeric (the test prints them).
//
// FAILURE: nothing throws. load() returns false only when scene 8 or 9 cannot be read; a Clank or scene 6 problem is
// reported in err and clank_ready() / has_scene() say so. begin() returns false for a scene that is not loaded. step()
// returns false when there is no active scene or it has already reported its last tick.
#pragma once

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include "gc_model.hpp"
#include "openrac/openrac_mod.h"
#include "scene_clip.hpp"

namespace gcmod {

constexpr float kGiantScale = 0.75f;      // Giant Clank's model scale (class 419 blob header, mod.cpp)
constexpr float kClank10Scale = 0.2083f;  // class 10's model scale (blob header and manifest.json)
// the scene's tick rate: g_scene_ticks_per_second (scene_clip.hpp): PAL 50, NTSC-U 60
// Scene yaw of Giant Clank (the world angle its model is turned by in the scene). Hypotheses, not verified:
// Quartu = the placement yaw of the level's class 419 (placement 433, rotation z -5.70966 rad, mod 2 pi = 0.57353);
// Veldin II = the target's own placement yaw (0). findings/15 section 3: the camera offset is the same in world axes in both
// levels, which the two yaws do not explain; a render decides it.
constexpr float kQuartuGiantYaw = 0.57353f;   // the yaw Ratchet has on the pad when the game plays the scene (set_race_camera): -5.70966 rad = 0.57353 mod 2 pi. The scene actors' own rotation is 0 (world); the scene is authored for a hero facing this way, so the mapping turns it by hero yaw - this. Verified against the game's own run: the camera and Clank differ from the native by 0.571-0.574 rad when it is 0 (research/findings/33)
constexpr float kVeldinGiantYaw = 0.0f;

struct TransformFrame {
    int tick = 0;                         // scene tick (0 at the first step after begin)
    bool finished = false;                // true on the scene's last tick (the frame is still valid)
    openrac_camera camera{};              // eye and rows in the world; size is set
    bool camera_valid = false;
    float tan_half_fov = 0.0f;            // the scene's; vertical fov = 2 * atan(tan_half_fov)
    std::vector<gc::Mat4> giant_joint_world;  // Giant Clank, model space (84 joints of the caller's model)
    std::vector<gc::Mat4> clank_joint_world;  // Clank (class 10), model space (75 joints); empty when not in this scene
    bool clank_valid = false;
    float giant_origin[3] = {0, 0, 0};    // world position of Giant Clank's origin: the hero's feet (the mapping's fixed point)
    float clank_origin[3] = {0, 0, 0};    // world position of Clank's origin: H + Rz(Dt) (scene clank track - A(t))
    float models_yaw = 0.0f;              // the yaw both models are drawn with (the hero's yaw)
};

// What bake_scene() wrote (counted over both actors).
struct BakeStats {
    int ticks = 0;            // poses computed (ticks x actors)
    int files = 0;            // distinct glb files written
    int duplicates = 0;       // poses identical to an earlier tick of the same actor (no file)
    std::uint64_t bytes = 0;  // bytes of the glb files and the static buffers
    double skin_ms = 0, write_ms = 0;
};

class TransformScene {
public:
    TransformScene();
    ~TransformScene();
    TransformScene(const TransformScene&) = delete;
    TransformScene& operator=(const TransformScene&) = delete;

    // Reads the scenes from the disc image, the Giant Clank model's bind pose from `giant` (its joint count must be the
    // scene's, 84), and Clank: moby_10.glb `clank_glb` is read and written as parts under `plugin_dir`/gc/clank10.
    // Returns false only when scene 8 or 9 cannot be read; other problems are reported in err.
    bool load(const std::string& disc_path, const gc::Model& giant, const std::string& clank_glb,
              const std::string& plugin_dir, std::string& err);

    bool ready() const;                   // scenes 8 and 9 are loaded
    bool has_scene(int scene) const;
    std::uint32_t speech_sector(int scene, int language) const;      // 8, 9 or 6 is loaded and usable
    bool clank_ready() const;             // Clank's model and parts are ready (the scenes use them when they have class 10)

    // Clank's parts: the joint index of each part file, in order; and the prop path (relative to the plugin folder) of part j.
    const std::vector<int>& clank_part_joints() const;
    std::string clank_part_prop_path(int joint) const;
    // Clank's own model (moby_10.glb, 75 joints), when clank_ready(): for its skinned prop (the scenes' clank_joint_world are this model's joints).
    const gc::Model* clank_model() const;

    // Starts scene 8, 9 or 6 with the hero's feet and yaw (radians). err is optional.
    bool begin(int scene, const float hero_feet[3], float hero_yaw, std::string* err = nullptr);
    // Updates the hero's feet and yaw (the mapping follows them from the next step).
    void set_hero(const float hero_feet[3], float hero_yaw);
    // Ends the scene at once (no more frames).
    void end();
    bool active() const;
    int active_scene() const;             // 0 when none
    int end_tick() const;                 // the active scene's last tick (0 when none)

    // Advances the scene clock by dt_seconds and fills `out` for the tick the clock is on (the first call after begin is
    // tick 0). Returns false when no scene is active or its last tick has been reported already.
    bool step(float dt_seconds, TransformFrame& out);

    // ---- Baked scenes (exact skinning, findings/48) ----------------------------------------------------------------------------
    // The model-space joint world matrices of both actors at a tick of a loaded scene (8, 9 or 6), what step() puts in the frame
    // without the hero mapping: `clank` is empty when the scene has no usable Clank. False when the scene or tick does not exist.
    bool joints_at(int scene, int tick, std::vector<gc::Mat4>& giant, std::vector<gc::Mat4>& clank) const;
    // Skins both actors at every tick 0..end_tick of the scene on the CPU and writes each pose as ONE glb mesh into out_dir:
    //   <out_dir>/s<scene>_<giant|clank>_<tick>.glb   (poses identical to an earlier tick get no file),
    //   <out_dir>/s<scene>_<giant|clank>.idx          (text: the tick count, then for each tick the tick whose file shows its pose; that tick's own entry names itself),
    //   <out_dir>/<giant|clank>_static.bin            (the attributes every pose shares: uv, colour, light slot, indices; once per actor),
    // and the textures the models name into <out_dir>/../textures (copied from textures_src). Files are written under a temporary
    // name and renamed. `step` 2 poses only every second tick (the scene's own keys are every two ticks): the others show the nearest. `stop` (optional) aborts early. False (with err) on a write error or an abort.
    bool bake_scene(int scene, const std::string& out_dir, const std::string& textures_src, const std::atomic<bool>* stop, BakeStats& st,
                    std::string& err, int step = 1) const;
    static std::string baked_file_name(int scene, bool giant, int tick);                     // "s8_giant_12.glb"
    static bool read_baked_index(const std::string& out_dir, int scene, bool giant, std::vector<int>& rep);   // false when absent or malformed

    // The frame at a given scene tick without moving the clock (for tests and previews). false outside the scene.
    bool frame_at(int tick, TransformFrame& out) const;

private:
    struct Impl;
    std::unique_ptr<Impl> d_;
};

}  // namespace gcmod
