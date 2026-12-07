// scene_clip: RAC1's Quartu / Veldin II transformation scene (Giant Clank), read from the player's own disc at
// run time and evaluated without the game's scene engine. Namespace gcmod. Implementation: scene_clip.cpp.
//
// WHAT IS LOADED (PAL only; level 15 = Quartu, scenes 8 = transform in, 9 = transform out; level 18 = Veldin II, scene 6)
//   - the scene's camera track, one SceneCam per tick 0..end_tick (165 entries for scene 8);
//   - the class 419 (Giant Clank) actor: decoded keyframes per chunk, and its position track;
//   - the class 10 actor (75 joints, identity not known): decoded keyframes per chunk, and its position track.
// Playback rule (decomp cutscene_and_movie_playback.c:821-830, findings/03b section 1): a chunk holds 80 ticks; at
// chunk tick i the pose is key k = i >> 1 blended with key k + 1 by (i & 1) * 0.5. Keys are clamped to the last key.
// Each chunk has its own key array; the chunk for tick t is min(t / 80, chunks - 1), its chunk tick t - 80 * chunk.
//
// CONVENTIONS (checked by tests/scene_clip_test.cpp against moby_419.glb and the research CSVs)
//   - A joint key is a local TRS in gc::Model's clip convention: rotation quaternion xyzw (glTF; stored conjugate on
//     disc, negated xyz here, as gc_model's clips), translation and scale in model units (translation /1024, scale 4.12).
//     Joints without a translation or inherited-scale record in a key take their bind value (the rest translation
//     and the bind scale: the parts are drawn in bind-local space, so the rest pose must carry the bind scale).
//     editor/moby_anim.py keys() uses ONE for a missing scale; the bind scale is the same for Giant Clank (ONE) and
//     differs only where the class has a bind scale (Clank's joints 23 and 30, which have records in every key).
//   - Two kinds of scale records (flags byte, moby_anim.py keys()): flag 0x80 = the scale is part of the joint's local
//     matrix (children inherit it, SceneKey::scale); flag 0x00 = a post-scale that scales only this joint's own geometry
//     after its parent chain, children do not inherit it (SceneKey::post, JointLocal::p). Class 10 (Clank) has both
//     kinds; class 419 has only inherited ones.
//   - Camera angles: the record's three angles are used as the view is built: Rx, then Ry, then Rz, from identity, with
//     the port's row-vector rotation (game_lib/vu0.c rotate), mirroring cutscene_and_movie_playback.c:599-611 and
//     port/game/rac1/host/camera_override.c:8-18 (rows: forward, left, up). See CameraRows().
//   - Blend of keys A and B at t (finding 28; port moby_animation.cpp evaluate_keys): t = 0 is the single-key path (A only).
//     Otherwise consecutive keys (B = A + 1) blend their quaternions with a PLAIN lerp, not normalised and not flipped
//     (line 855), and FromTRS does not normalise the result. The post-scale is the game's list (PostScaleList): it names the
//     joints that get a post-scale, in record order, and a joint B lists again cuts off what followed it.
//   - Time: a key's stored time (SceneKey::time) is in 1/480 s units; the GLB clips use time / 480 seconds.
//   - Position: the actor's position track is the moby's world position. The joint poses are in the moby's model space,
//     so a joint's world position is position + joint_world (the moby orientation is not on disc; assumed identity).
//
// ACCESSOR NOTES (gc_model.hpp; gc_model was not edited)
//   gc::Model gives joint_count(), parent(j), bind_world(j) (= inverse of the skin's inverse-bind matrix) and evaluate().
//   Not public: the bind local TRS of each joint, and rootBase (the world matrix of the nearest non-joint ancestor of a
//   root joint). BindLocalFromModel() derives the bind local TRS from bind_world and parent() (parent's world inverted
//   times the joint's world), and treats a root joint's rootBase as identity. That is exact for moby_419.glb: joint_000
//   is a root with no parent node (the only other root is the mesh node 84), and the test checks it against
//   gc::Model::evaluate() for all 13 clips. If a model ever has a non-joint parent above a root joint, add to gc::Model:
//       const Mat4& root_base(int joint) const;   // world of the nearest non-joint ancestor, or identity
//   and use it as the parent matrix of roots in BindLocalFromModel() and LocalsToWorld().
//
// FAILURE: every function returns false (with an error string when given) on bad or missing data; nothing throws.
#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "gc_model.hpp"

namespace gcassets {
class Disc;
}

namespace gcmod {

// The scene clock of the disc (set once at load from gcmod::D, mod.cpp): PAL 50 ticks a second and 80 ticks per audio chunk, NTSC-U 60 and 96
// (update_cutscene_playback.c:770, audio_chunk_frame_threshold = pal_mode ? 0x50 : 0x60: the same 1.6 seconds a chunk).
inline int g_scene_ticks_per_second = 50;
inline int g_scene_ticks_per_chunk = 80;
inline bool g_scene_ntsc_list = false;   // the scene record keeps a chunk list per region (ntsc[71] then pal[71]): NTSC-U plays the first

// One camera record per tick (cutscene record 0x20 bytes: eye f32[3], cut u32, angles f32[3], tan_half_fov f32).
struct SceneCam {
    float eye[3];
    // The record's angles, in order, as the game applies them: yaw = values[0] (about X), pitch = values[1] (about Y),
    // roll = values[2] (about Z). The names follow the spec; they are not yaw/pitch/roll in the usual sense.
    float yaw, pitch, roll;
    float tan_half_fov;       // vertical fov = 2 * atan(tan_half_fov) (45 degrees in scene 8)
    bool cut;                 // the record's cut flag (low byte of cut)
    float forward[3];         // unit rows of the view, as openrac_camera's forward / left / up
    float left[3];
    float up[3];
};

// One decoded moby frame (key) of a sequence: every joint's rotation, and translation / scale where the frame has a record.
struct SceneKey {
    int16_t time = 0;                 // stored frame time, 1/480 s units
    std::vector<float> quat;          // 4 per joint, xyzw, normalised
    std::vector<float> trans;         // 3 per joint (valid where has_trans)
    std::vector<uint8_t> has_trans;   // 1 per joint
    std::vector<float> scale;         // 3 per joint (valid where has_scale): inherited scale (record flag 0x80)
    std::vector<uint8_t> has_scale;   // 1 per joint
    std::vector<float> post;          // 3 per joint (valid where has_post): post-scale (record flag 0x00), not inherited
    std::vector<uint8_t> has_post;    // 1 per joint
    std::vector<uint8_t> post_order;  // the joint of each post-scale record, in record order (duplicates kept): the game's list reads it
    int joints() const { return int(quat.size() / 4); }
};

// One actor (class) across the chunks of a scene.
struct SceneActor {
    bool present = false;
    int klass = 0;
    int joints = 0;
    std::vector<std::vector<SceneKey>> keys;                   // [chunk][key]
    std::vector<std::vector<std::array<float, 3>>> positions;  // [chunk][key]: the position track (w dropped)
};

// A whole scene: camera per tick, and the two actors.
struct SceneClip {
    uint32_t level = 0;
    uint32_t scene = 0;
    int end_tick = 0;                 // the scene's end tick; ticks run 0..end_tick
    std::uint32_t speech_sectors[6] = {};  // level header: game-language indexed
    int chunk_count = 0;
    std::vector<SceneCam> camera;     // [tick], size end_tick + 1
    SceneActor giant;                 // class 419, MOBY_CLASS_GIANT_CLANK
    SceneActor clank10;               // class 10 (identity not known)
    int ticks() const { return int(camera.size()); }
};

// One joint's local transform (glTF node convention): translation, rotation quaternion xyzw, scale. `p` is the post-scale
// (not inherited by children; see LocalsToWorld), ONE when absent.
struct JointLocal {
    float t[3] = {0, 0, 0};
    float r[4] = {0, 0, 0, 1};
    float s[3] = {1, 1, 1};
    float p[3] = {1, 1, 1};
};

// Loads scene `scene` of `level` from an open disc (gcassets::Disc). Reads the level header's scene table at +0x184,
// the PAL chunk sectors, WAD-decompresses each chunk and parses it. A missing actor sets its `present` to false.
bool LoadScene(gcassets::Disc& disc, uint32_t level, uint32_t scene, SceneClip& out, std::string& err);
// Same, opening the image at `disc_path` first.
bool LoadSceneFromDisc(const std::string& disc_path, uint32_t level, uint32_t scene, SceneClip& out, std::string& err);

// Chunk index and chunk tick for a scene tick.
void ChunkOfTick(const SceneClip& s, int tick, int& chunk, int& chunk_tick);

// The camera at a tick (false outside 0..end_tick).
bool CameraAt(const SceneClip& s, int tick, SceneCam& out);

// The actor's world position at a tick (the scene's track rule: lerp of keys k and k+1). klass is 419 or 10.
bool PositionAt(const SceneClip& s, int klass, int tick, float out[3], std::string* err = nullptr);

// The bind local TRS of every joint of a loaded gc::Model (see ACCESSOR NOTES).
bool BindLocalFromModel(const gc::Model& m, std::vector<JointLocal>& bind, std::string* err = nullptr);

// The scene pose at a tick: per joint local TRS for `klass`. `bind` gives the translation and scale for joints a key has no
// record for; an empty `bind` means translation 0 and scale 1 (the right choice only where the skeleton is not known).
bool PoseLocalAt(const SceneClip& s, int klass, int tick, const std::vector<JointLocal>& bind,
                 std::vector<JointLocal>& out, std::string* err = nullptr);

// The game's post-scale list for a blended pair of keys, from their records' joints in record order (the port's
// post_scale_list, moby_animation.cpp:525): the joints whose post-scale applies, in the order the game applies them.
std::vector<uint8_t> GamePostScaleList(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b);

// A single key with no blend (the pose the clip holds at that key's frame).
void KeyToLocal(const SceneKey& key, const std::vector<JointLocal>& bind, std::vector<JointLocal>& out);

// Local TRS -> world matrices (column-major, as gc::Mat4), given each joint's parent index (-1 for roots). A joint's
// world is its parent chain times its own TRS (with the inherited scale), then times the post-scale p (columns scaled):
// the matrix that draws the joint's geometry. Children are built from the chain without p.
void LocalsToWorld(const std::vector<int>& parent, const std::vector<JointLocal>& local, std::vector<gc::Mat4>& world);

// Giant Clank's joint world matrices at a tick, from a loaded gc::Model (the skeleton is the model's own). Model space:
// add PositionAt(419) for the world position of the moby.
bool PoseWorldAt(const gc::Model& m, const SceneClip& s, int tick, std::vector<gc::Mat4>& world, std::string* err = nullptr);

// The view rows of the camera from the record's three angles (forward, left, up), as the game builds them.
void CameraRows(float yaw, float pitch, float roll, float forward[3], float left[3], float up[3]);

// Frame and sequence reader (the moby frame format of editor/moby_anim.py keys(); scene_clip.cpp). `seq_at` is the
// sequence header (frame count u8 at +0x10, frame offsets u32[] at +0x1c) and frame offsets are relative to `frame_base`.
// For a scene actor: seq_at = frame_base = actor + 0x10. For a class blob: seq_at = slot offset, frame_base = 0.
bool ReadSequence(const uint8_t* base, size_t size, size_t seq_at, size_t frame_base, std::vector<SceneKey>& keys,
                  std::string& err);

}  // namespace gcmod
