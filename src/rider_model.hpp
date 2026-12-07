// rider_model: Ratchet (riding on Giant Clank) skinned glTF -> per-joint rigid parts + named-clip evaluation.
//
// Built on gc::Model (gc_model.hpp / gc_model.cpp), which is used unchanged. Part placement is the same as for Giant Clank:
//   drawMatrix(j) = modelMatrix * joint_world[j]     (joint_world from rider_evaluate / Model::evaluate)
// Parts are written as out_dir/part_NNN.glb, NNN = the joint index. Their material textures are referenced as
// "../textures/<name>" exactly like gc_model does; the referenced files are copied to out_dir/../textures/, so out_dir
// should be a "mobys" folder next to a "textures" folder (the layout prepare_assets() in mod.cpp uses for Giant Clank).
//
// Skinning: a triangle goes to the part of its vertices' majority dominant joint (highest-weight joint per vertex), as in
// gc_model. Vertices that are not rigid (no joint with weight >= kRigidWeight) therefore sit in the part of their
// highest-weight joint, and a triangle whose vertices disagree is placed by the majority; RiderStats reports the counts.
//
// Merging: the SDK allows few props per mod, so the per-joint parts are folded into at most max_parts kept parts. A dropped
// part's triangles move to its nearest kept ancestor joint, with their vertices expressed in that joint's local space
// (rest pose exact); during animation they follow the kept joint rigidly. See merge_rider_parts.
#pragma once
#include <string>
#include <vector>

#include "gc_model.hpp"

namespace gc {

constexpr float kRigidWeight = 0.999f;  // a vertex is rigid when one joint carries at least this weight
constexpr int kRiderMaxParts = 36;      // default budget of part files for Ratchet

struct RiderStats {
    int joints = 0;
    int source_verts = 0;
    int source_tris = 0;
    int rigid_verts = 0;         // one joint carries >= kRigidWeight
    int mixed_tris = 0;          // triangles whose three vertices do not all share one dominant joint
    int parts = 0;               // part files written
    int merged_parts = 0;        // per-joint parts folded into a kept ancestor to stay within max_parts
    float clip_duration = 0;     // of the rider clip named by kRiderClip (0 when absent)
};

// The clip Ratchet plays while clinging to Giant Clank (the game's sequence 0x81).
constexpr const char* kRiderClip = "ratchet_seq_129_loop";

// Index of the clip with this exact name, or -1.
int rider_clip_index(const Model& m, const std::string& name);

// World matrices of all joints of the named clip at `time` (seconds, looped). False when the clip does not exist.
bool rider_evaluate(const Model& m, const std::string& clip_name, float time, std::vector<Mat4>& out);

// How the kept joints are chosen when there are more parts than max_parts.
enum class RiderKeep {
    kLargestTriangles,  // the parts with the most triangles
    kGreedyPose,        // repeatedly drop the part whose merge adds the least pose error over the rider clip
};

// Folds the per-joint parts of m (m.parts()) into at most max_parts parts. Parts with no part-bearing ancestor joint have
// nothing to merge into and are always kept; with RiderKeep::kGreedyPose, when the rider clip is missing the rule falls back
// to kLargestTriangles. kept receives the kept joints in ascending order, out the merged parts in the same order. max_parts
// < 1, or at least the number of parts, keeps every part (the same geometry, one part per joint). False with err set when
// the root-most parts alone exceed max_parts.
bool merge_rider_parts(const Model& m, int max_parts, RiderKeep rule, std::vector<int>& kept, std::vector<Part>& out, std::string& err);

// Loads src_glb, writes out_dir/part_NNN.glb (kept joints only, at most max_parts) and copies the textures it names to
// out_dir/../textures/. part_joints receives the joint index of each written part, in the order written. stats is optional.
bool build_rider_parts(const std::string& src_glb, const std::string& out_dir, std::vector<int>& part_joints, std::string& err,
                       RiderStats* stats = nullptr, int max_parts = kRiderMaxParts);

}  // namespace gc
