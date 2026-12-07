// Standalone check of the skinned export (SDK 1.19 prop_set_skin): gc::Model::write_skinned and gc::Model::skin_matrices.
// Not part of the mod build. Usage: skin_test [out_dir] [data dir = the launcher's active/rac1/data (its port/pal/level_15 is read)]
// Build (from giant-clank/):
//   clang++ -std=c++17 -O2 -I src tests/skin_test.cpp src/gc_model.cpp -o <scratch>/skin_test.exe
// Checks (numbers only), for Giant Clank (moby_419.glb), Clank (moby_10.glb, two skinned meshes) and Ratchet (moby_0.glb):
//   1. the derived glb reads back: the joint nodes are named joint_<j> in the order j, the vertices' joint numbers are in range, the weights sum to 1;
//   2. S_j = joint_world[j] * ibm[j] at the bind pose is the identity (max element error);
//   3. the glb's vertices skinned the way the port's mesh.vert does (sum w_k S[j_k] p, normals with the sum's upper 3x3, renormalised) with S from
//      skin_matrices equal Model::skin's positions and normals, at every clip's start, middle and a late time (max distance);
//   4. the vertex colours: body_factor multiplies the vertices whose largest-weight joint is not a bright one, nothing else.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <map>
#include <string>
#include <tuple>
#include <vector>

#include "../src/cgltf.h"
#include "../src/gc_model.hpp"

namespace fs = std::filesystem;
static int g_fail = 0;
static void Check(bool ok, const char* what) {
    std::printf("  %s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_fail;
}

struct GlbVertex { float p[3], n[3], col[4]; unsigned j[4]; float w[4]; };

static bool read_glb(const std::string& path, std::vector<GlbVertex>& out, std::vector<std::string>& joint_names, std::string& err) {
    cgltf_options opt{};
    cgltf_data* g = nullptr;
    if (cgltf_parse_file(&opt, path.c_str(), &g) != cgltf_result_success) { err = "parse"; return false; }
    if (cgltf_load_buffers(&opt, g, path.c_str()) != cgltf_result_success) { err = "buffers"; cgltf_free(g); return false; }
    if (g->skins_count != 1) { err = "skins_count"; cgltf_free(g); return false; }
    for (size_t j = 0; j < g->skins[0].joints_count; ++j) joint_names.push_back(g->skins[0].joints[j]->name ? g->skins[0].joints[j]->name : "");
    for (size_t i = 0; i < g->nodes_count; ++i) {
        const cgltf_node& n = g->nodes[i];
        if (!n.mesh) continue;
        if (n.skin != &g->skins[0]) { err = "mesh node without the skin"; cgltf_free(g); return false; }
        for (size_t pi = 0; pi < n.mesh->primitives_count; ++pi) {
            const cgltf_primitive& pr = n.mesh->primitives[pi];
            const cgltf_accessor *aP = nullptr, *aN = nullptr, *aC = nullptr, *aJ = nullptr, *aW = nullptr;
            for (size_t a = 0; a < pr.attributes_count; ++a) {
                const cgltf_attribute& at = pr.attributes[a];
                if (at.type == cgltf_attribute_type_position) aP = at.data;
                else if (at.type == cgltf_attribute_type_normal) aN = at.data;
                else if (at.type == cgltf_attribute_type_color) aC = at.data;
                else if (at.type == cgltf_attribute_type_joints) aJ = at.data;
                else if (at.type == cgltf_attribute_type_weights) aW = at.data;
            }
            if (!aP || !aN || !aC || !aJ || !aW) { err = "missing attribute"; cgltf_free(g); return false; }
            for (size_t v = 0; v < aP->count; ++v) {
                GlbVertex gv{};
                cgltf_accessor_read_float(aP, v, gv.p, 3);
                cgltf_accessor_read_float(aN, v, gv.n, 3);
                cgltf_accessor_read_float(aC, v, gv.col, 4);
                cgltf_accessor_read_float(aW, v, gv.w, 4);
                cgltf_uint js[4];
                cgltf_accessor_read_uint(aJ, v, js, 4);
                for (int k = 0; k < 4; ++k) gv.j[k] = js[k];
                out.push_back(gv);
            }
        }
    }
    cgltf_free(g);
    return true;
}

static void check_model(const char* label, const std::string& src, const fs::path& out_dir, float factor, const std::vector<int>& bright) {
    std::printf("%s (%s)\n", label, src.c_str());
    gc::Model m;
    std::string err;
    if (!m.load(src, &err)) { Check(false, ("load: " + err).c_str()); return; }
    const int nj = m.joint_count();
    const fs::path glb = out_dir / (std::string(label) + ".glb");
    Check(m.write_skinned(glb.string(), factor, bright, &err), "write_skinned");
    std::vector<GlbVertex> gv;
    std::vector<std::string> names;
    Check(read_glb(glb.string(), gv, names, err), ("read back " + err).c_str());
    if (gv.empty()) return;
    std::printf("  %d joints, %zu glb vertices, %d source vertices, glb %lld bytes\n", nj, gv.size(), m.source_vertex_count(), (long long)fs::file_size(glb));

    // 1. structure
    bool names_ok = (int)names.size() == nj;
    for (int j = 0; names_ok && j < nj; ++j) names_ok = names[j] == "joint_" + std::to_string(j);
    Check(names_ok, "joint nodes are named joint_<j> in skin order");
    bool range = true, wsum = true;
    for (const GlbVertex& v : gv) {
        float s = 0;
        for (int k = 0; k < 4; ++k) { if (v.w[k] > 0 && (int)v.j[k] >= nj) range = false; s += v.w[k]; }
        if (std::fabs(s - 1.0f) > 1e-3f) wsum = false;
    }
    Check(range, "every weighted joint number is below the joint count");
    Check(wsum, "weights sum to 1 (1e-3)");

    // 2. the bind pose gives the identity
    std::vector<gc::Mat4> jw;
    m.evaluate_bind(jw);
    std::vector<float> S;
    m.skin_matrices(jw, S);
    double ident_err = 0;
    for (int j = 0; j < nj; ++j)
        for (int k = 0; k < 16; ++k) ident_err = std::max(ident_err, (double)std::fabs(S[(size_t)j * 16 + k] - ((k % 5 == 0) ? 1.0f : 0.0f)));
    std::printf("  bind pose: max |S_j - I| = %.3g\n", ident_err);
    Check(ident_err < 1e-3, "S_j at the bind pose is the identity (1e-3)");

    // source vertex of each glb vertex, found by (position, joints, weights): exact floats, as written
    std::map<std::tuple<float, float, float, float, float, float, unsigned, unsigned, unsigned, unsigned, float, float, float, float>, std::vector<int>> by_key;
    for (int v = 0; v < m.source_vertex_count(); ++v) {
        float p[3], w[4];
        int j[4];
        m.source_position(v, p); m.source_joints(v, j); m.source_weights(v, w);
        float nn[3];
        m.source_normal(v, nn);
        by_key[{p[0], p[1], p[2], nn[0], nn[1], nn[2], (unsigned)j[0], (unsigned)j[1], (unsigned)j[2], (unsigned)j[3], w[0], w[1], w[2], w[3]}].push_back(v);
    }
    std::vector<int> srcv(gv.size(), -1);
    size_t unmatched = 0;
    for (size_t i = 0; i < gv.size(); ++i) {
        const GlbVertex& v = gv[i];
        const auto it = by_key.find({v.p[0], v.p[1], v.p[2], v.n[0], v.n[1], v.n[2], v.j[0], v.j[1], v.j[2], v.j[3], v.w[0], v.w[1], v.w[2], v.w[3]});
        if (it == by_key.end()) { ++unmatched; continue; }
        srcv[i] = it->second[0];
    }
    Check(unmatched == 0, "every glb vertex is a source vertex (position, normal, joints, weights as stored)");

    // 3. skinned like the port's shader against Model::skin, at clip times
    double worst_p = 0, worst_n = 0;
    int poses = 0;
    std::vector<float> sp, sn;
    const int nclips = std::max(1, m.clip_count());
    for (int c = 0; c < nclips; ++c) {
        const double dur = m.clip_count() ? m.clip_duration(c) : 0.0;
        for (double f : {0.0, 0.5, 0.93}) {
            m.evaluate(m.clip_count() ? c : -1, (float)(dur * f), jw);
            m.skin_matrices(jw, S);
            if (!m.skin(jw, sp, sn)) { Check(false, "Model::skin"); return; }
            for (size_t i = 0; i < gv.size(); ++i) {
                if (srcv[i] < 0) continue;
                const GlbVertex& v = gv[i];
                double ap[3] = {0, 0, 0}, an[3] = {0, 0, 0};
                for (int k = 0; k < 4; ++k) {
                    if (v.w[k] <= 0) continue;
                    const float* M = &S[(size_t)v.j[k] * 16];
                    for (int r = 0; r < 3; ++r) {
                        ap[r] += v.w[k] * (M[r] * v.p[0] + M[4 + r] * v.p[1] + M[8 + r] * v.p[2] + M[12 + r]);
                        an[r] += v.w[k] * (M[r] * v.n[0] + M[4 + r] * v.n[1] + M[8 + r] * v.n[2]);
                    }
                }
                const double len = std::sqrt(an[0] * an[0] + an[1] * an[1] + an[2] * an[2]);
                if (len > 1e-12) for (double& x : an) x /= len;
                double dp = 0, dn = 0;
                for (int r = 0; r < 3; ++r) {
                    dp += (ap[r] - sp[(size_t)srcv[i] * 3 + r]) * (ap[r] - sp[(size_t)srcv[i] * 3 + r]);
                    dn += (an[r] - sn[(size_t)srcv[i] * 3 + r]) * (an[r] - sn[(size_t)srcv[i] * 3 + r]);
                }
                worst_p = std::max(worst_p, std::sqrt(dp));
                worst_n = std::max(worst_n, std::sqrt(dn));
            }
            ++poses;
        }
    }
    std::printf("  %d clip poses: max position distance %.3g, max normal distance %.3g\n", poses, worst_p, worst_n);
    Check(worst_p < 2e-3, "skinned positions equal Model::skin's (2e-3)");
    Check(worst_n < 2e-3, "skinned normals equal Model::skin's (2e-3)");

    // 4. colours: the factor on the vertices whose largest-weight joint is not bright
    if (factor != 1.0f) {
        gc::Model plain;
        plain.load(src, &err);
        const fs::path glb1 = out_dir / (std::string(label) + "_plain.glb");
        plain.write_skinned(glb1.string(), 1.0f, {}, &err);
        std::vector<GlbVertex> g1;
        std::vector<std::string> n1;
        read_glb(glb1.string(), g1, n1, err);
        size_t dimmed = 0, kept = 0, wrong = 0;
        for (size_t i = 0; i < gv.size() && i < g1.size(); ++i) {
            int dom = 0;
            float bw = -1;
            for (int k = 0; k < 4; ++k) if (gv[i].w[k] > bw) { bw = gv[i].w[k]; dom = (int)gv[i].j[k]; }
            const bool is_bright = std::find(bright.begin(), bright.end(), dom) != bright.end();
            const float want = is_bright ? 1.0f : factor;
            for (int r = 0; r < 3; ++r) if (std::fabs(gv[i].col[r] - g1[i].col[r] * want) > 1e-5f) ++wrong;
            if (std::fabs(gv[i].col[3] - g1[i].col[3]) > 1e-6f) ++wrong;
            (is_bright ? kept : dimmed)++;
        }
        std::printf("  colours: %zu vertices dimmed by %.2f, %zu kept, %zu wrong\n", dimmed, factor, kept, wrong);
        Check(wrong == 0 && g1.size() == gv.size(), "body_factor applies to exactly the non-bright vertices");
    }
}

int main(int argc, char** argv) {
    const fs::path out = argc > 1 ? argv[1] : "skin_test_out";
    const fs::path data = argc > 2 ? argv[2] : fs::path(std::getenv("USERPROFILE") ? std::getenv("USERPROFILE") : "") / "OpenRAC/active/rac1/data";
    const fs::path level = data / "port" / "pal" / "level_15" / "mobys";
    std::error_code ec;
    fs::create_directories(out, ec);
    check_model("giant_play", (level / "moby_419.glb").string(), out, 0.72f, {11, 14, 15});
    check_model("giant_scene", (level / "moby_419.glb").string(), out, 1.0f, {});
    check_model("clank", (level / "moby_10.glb").string(), out, 1.0f, {});
    check_model("ratchet", (level / "moby_0.glb").string(), out, 1.0f, {});
    std::printf("%s (%d failed)\n", g_fail ? "FAILED" : "ALL OK", g_fail);
    return g_fail ? 1 : 0;
}
