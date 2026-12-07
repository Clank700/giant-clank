// gc_model: Giant Clank skinned glTF -> per-joint rigid parts + animation evaluation.
//
// Self-contained (needs only cgltf.h inside gc_model.cpp). No game/SDK dependencies.
//
// HOW TO DRAW A PART
//   Part vertices are stored in the joint's BIND-LOCAL space: v_local = inverse(bindWorld[j]) * v.
//   The matrix that places part j in the model is therefore EXACTLY the animated world matrix of
//   joint j as returned by evaluate()/evaluate_bind():
//       drawMatrix(j) = modelMatrix * joint_world[j]
//   (no further inverse-bind multiplication; at bind pose joint_world[j] == bindWorld[j] and the
//   part lands back on the source mesh). Matrices are column-major float[16], glTF convention.
//
// BIND WORLD SOURCE
//   Part splitting uses bindWorld[j] = inverse(skin inverseBindMatrix[j]) (what the standard skinning
//   formula uses). evaluate_bind()/evaluate() build worlds from node TRS down the hierarchy. On load the
//   two are compared; bind_mismatch() reports the max element difference (expected ~0).
#pragma once
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace gc {

using Mat4 = std::array<float, 16>;

struct PartPrim {                 // one glTF primitive: all triangles of one source material
    int material = 0;             // source material index
    std::vector<float> pos, nrm;  // vec3, bind-local
    std::vector<float> uv;        // vec2
    std::vector<float> col;       // vec4
    std::vector<float> light;     // scalar (_LIGHT_SLOT)
    std::vector<uint32_t> src;    // source vertex index per part vertex
    std::vector<uint32_t> idx;    // triangle list
};
struct Part {
    int joint = 0;
    bool glow = false;  // triangles whose vertices all have light slot -2 (the eyes): drawn apart, as a green glow
    std::vector<PartPrim> prims;
};

struct Model {
    struct Impl;
    Model();
    ~Model();
    Model(const Model&) = delete;
    Model& operator=(const Model&) = delete;

    bool load(const std::string& glb_path, std::string* error);
    int joint_count() const;
    int clip_count() const;
    const std::string& clip_name(int c) const;
    float clip_duration(int c) const;  // seconds

    // Parts (computed in load()), ascending joint order, only joints owning >= 1 triangle.
    const std::vector<Part>& parts() const;
    // Writes out_dir/part_NNN.glb for each part; returns the joint indices (ascending).
    std::vector<int> write_parts(const std::string& out_dir, std::string* error) const;
    // The same for parts the caller built (e.g. merged parts, see rider_model.hpp); their materials are this model's.
    std::vector<int> write_parts(const std::vector<Part>& parts, const std::string& out_dir, std::string* error) const;

    // ---- Exact skinning, posed export (the transformation scenes, "baked" meshes) ----
    // Skins every source vertex with `joint_world` (one world matrix per joint, model space, as evaluate()/the scene give them):
    //   p' = sum_k w_k * (joint_world[j_k] * (inverse_bind(j_k) * p)),   n' = normalize(sum_k w_k * R(joint_world[j_k] * inverse_bind(j_k)) * n).
    // pos/nrm get 3 floats per source vertex (source_vertex_count()). False when joint_world is too short.
    bool skin(const std::vector<Mat4>& joint_world, std::vector<float>& pos, std::vector<float>& nrm) const;
    // The posed mesh as ONE glb mesh, one primitive per source material, materials/textures/colours/light slots exactly as write_parts
    // exports them (the eye vertices lit green). pos/nrm are skin()'s output. With `static_uri` empty everything is embedded; else the
    // pose-independent attributes (uv, colour, light slot, indices) are in the external buffer `static_uri` (relative to the glb), which
    // write_posed_static() writes once for the model.
    bool write_posed(const std::string& glb_path, const std::vector<float>& pos, const std::vector<float>& nrm, const std::string& static_uri,
                     std::string* error) const;
    bool write_posed_static(const std::string& bin_path, std::string* error) const;
    std::vector<std::string> texture_uris() const;  // the image uris of the materials, as the glb names them ("../textures/<name>")
    // ---- Skinned export (a prop skinned with the SDK's prop_set_skin, interface 1.33) ----
    // The whole model as ONE glb with its skin: the vertices as stored (bind pose), JOINTS_0/WEIGHTS_0, the joint nodes named joint_<j>
    // (j = this model's joint index, so the port's palette slot of joint j is j) and the inverse bind matrices; one primitive per source material,
    // materials/textures/colours/light slots exactly as write_posed exports them (eye vertices lit green, chrome opaque). `body_factor` (1: none)
    // multiplies the colour of every vertex whose largest-weight joint is not in `bright_joints`: a prop has ONE tint, the rigid parts had one per part.
    bool write_skinned(const std::string& glb_path, float body_factor, const std::vector<int>& bright_joints, std::string* error) const;
    // The matrices prop_set_skin takes for the pose `joint_world` (evaluate()'s or a scene's): joint j's S_j = joint_world[j] * inverse_bind(j), the
    // matrix that takes the stored vertex to where joint j puts it (the SDK's one convention; Model::skin uses the same product). 16 floats per joint,
    // column-major, joint j at 16 j; a joint missing from joint_world gets the identity.
    void skin_matrices(const std::vector<Mat4>& joint_world, std::vector<float>& out) const;
    // A 64-bit fingerprint of the posed vertices (to find identical poses).
    static uint64_t fingerprint(const std::vector<float>& pos, const std::vector<float>& nrm);

    // World matrices of all joints (column-major). Loops: time is wrapped modulo clip duration.
    void evaluate(int clip, float time, std::vector<Mat4>& out) const;
    void evaluate_blend(int from_clip, float from_time, int to_clip, float to_time,
                        float weight, std::vector<Mat4>& out) const;
    void evaluate_bind(std::vector<Mat4>& out) const;

    // Source data access (for verification).
    int source_triangle_count() const;
    int source_vertex_count() const;
    void source_position(int v, float out[3]) const;
    void source_normal(int v, float out[3]) const;
    void source_joints(int v, int out[4]) const;
    void source_weights(int v, float out[4]) const;
    const Mat4& inverse_bind(int joint) const;
    const Mat4& bind_world(int joint) const;  // inverse(inverseBind)
    float bind_mismatch() const;
    int parent(int joint) const;              // -1 for roots

private:
    Impl* d_;
};

}  // namespace gc
