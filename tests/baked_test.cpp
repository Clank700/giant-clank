// Standalone check for the baked scenes (exact skinning): gc::Model::skin / write_posed and TransformScene::bake_scene.
// Not part of the mod build. Usage: baked_test [out_dir] [data dir = the launcher's active/rac1/data] [scene ...]
// Build (from giant-clank/):
//   clang++ -std=c++17 -O2 -I src -I .sdk/openrac-mod-sdk-1.14.0/include tests/baked_test.cpp src/transform_scene.cpp src/scene_clip.cpp
//           src/gc_model.cpp src/rider_model.cpp src/assets/disc.cpp src/assets/wad.cpp -o <scratch>/baked_test.exe
// Checks (numbers only):
//   1. skinning with the bind pose gives the source positions (max error, 1e-4 wanted), for Giant Clank and Clank;
//   2. at a scene tick, every vertex that has ONE joint (weight 1) equals the rigid part's reconstruction joint_world[j] * part_pos;
//   3. bake_scene writes the files; sizes, counts, duplicate poses, time; the glb of a tick read back with cgltf equals skin()'s output.
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <filesystem>
#include <string>
#include <vector>

#include "../src/cgltf.h"
#include "../src/gc_model.hpp"
#include "../src/transform_scene.hpp"

namespace fs = std::filesystem;
using Clock = std::chrono::steady_clock;

static int g_fail = 0;
static void Check(bool ok, const char* what) {
    std::printf("  %s: %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_fail;
}

static void xf(const gc::Mat4& m, const float p[3], float o[3]) {
    for (int i = 0; i < 3; ++i) o[i] = m[i] * p[0] + m[4 + i] * p[1] + m[8 + i] * p[2] + m[12 + i];
}

static double BindCheck(const gc::Model& m, const char* name) {
    std::vector<gc::Mat4> w;
    m.evaluate_bind(w);
    std::vector<float> pos, nrm;
    m.skin(w, pos, nrm);
    double worst = 0;
    for (int v = 0; v < m.source_vertex_count(); ++v) {
        float p[3];
        m.source_position(v, p);
        for (int i = 0; i < 3; ++i) worst = std::max(worst, (double)std::fabs(pos[size_t(v) * 3 + i] - p[i]));
    }
    std::printf("  %s: %d vertices, bind pose skin vs source: max error %.3g\n", name, m.source_vertex_count(), worst);
    return worst;
}

// single-joint vertices against the rigid parts at a pose
static void RigidCheck(const gc::Model& m, const std::vector<gc::Mat4>& jw, const std::vector<float>& skinned, const char* name) {
    double worst = 0;
    long n = 0;
    for (const gc::Part& part : m.parts())
        for (const gc::PartPrim& pp : part.prims)
            for (size_t i = 0; i < pp.src.size(); ++i) {
                const uint32_t sv = pp.src[i];
                float w[4];
                int j[4];
                m.source_weights((int)sv, w);
                m.source_joints((int)sv, j);
                int nz = 0, jj = -1;
                for (int k = 0; k < 4; ++k) if (w[k] > 0) { ++nz; jj = j[k]; }
                if (nz != 1 || jj != part.joint || std::fabs(w[0] + w[1] + w[2] + w[3] - 1.0f) > 1e-3f) continue;
                float o[3];
                xf(jw[part.joint], &pp.pos[i * 3], o);
                for (int c = 0; c < 3; ++c) worst = std::max(worst, (double)std::fabs(o[c] - skinned[size_t(sv) * 3 + c]));
                ++n;
            }
    std::printf("  %s: %ld single-joint part vertices, rigid reconstruction vs skinned: max error %.3g\n", name, n, worst);
    Check(worst < 1e-3, "single-joint vertices equal the rigid parts (1e-3)");
}

static bool ReadBack(const std::string& path, std::vector<std::vector<float>>& posByPrim) {
    cgltf_options opt{};
    cgltf_data* g = nullptr;
    if (cgltf_parse_file(&opt, path.c_str(), &g) != cgltf_result_success) return false;
    if (cgltf_load_buffers(&opt, g, path.c_str()) != cgltf_result_success) { cgltf_free(g); return false; }
    for (size_t p = 0; p < g->meshes[0].primitives_count; ++p)
        for (size_t a = 0; a < g->meshes[0].primitives[p].attributes_count; ++a)
            if (g->meshes[0].primitives[p].attributes[a].type == cgltf_attribute_type_position) {
                const cgltf_accessor* acc = g->meshes[0].primitives[p].attributes[a].data;
                std::vector<float> v(acc->count * 3);
                cgltf_accessor_unpack_floats(acc, v.data(), v.size());
                posByPrim.push_back(v);
            }
    cgltf_free(g);
    return true;
}

int main(int argc, char** argv) {
    const char* home = std::getenv("USERPROFILE");
    const std::string data = argc > 2 ? argv[2] : std::string(home ? home : "") + "/OpenRAC/active/rac1/data";
    const fs::path level = fs::path(data) / "port" / "pal" / "level_15";
    const std::string out = argc > 1 ? argv[1] : "baked_out/mobys";
    const std::string iso = (fs::path(data) / "iso_data" / "rac1" / "disc.iso").string();
    gc::Model giant;
    std::string err;
    if (!giant.load((level / "mobys" / "moby_419.glb").string(), &err)) { std::printf("giant: %s\n", err.c_str()); return 2; }
    gcmod::TransformScene ts;
    if (!ts.load(iso, giant, (level / "mobys" / "moby_10.glb").string(), (fs::path(out).parent_path() / "plugin").string(), err)) { std::printf("scene load: %s\n", err.c_str()); return 2; }
    std::printf("scenes: 8 %d, 9 %d, clank %d\n", ts.has_scene(8), ts.has_scene(9), ts.clank_ready());

    std::printf("1. bind pose\n");
    Check(BindCheck(giant, "Giant Clank") < 1e-4, "Giant Clank bind skin == source (1e-4)");
    gc::Model clank;
    clank.load((level / "mobys" / "moby_10.glb").string(), &err);
    Check(BindCheck(clank, "Clank") < 1e-4, "Clank bind skin == source (1e-4)");

    std::printf("2. rigid reconstruction at scene ticks\n");
    for (int tick : {40, 100}) {
        std::vector<gc::Mat4> gw, cw;
        ts.joints_at(8, tick, gw, cw);
        std::vector<float> p, n;
        giant.skin(gw, p, n);
        std::printf(" scene 8 tick %d\n", tick);
        RigidCheck(giant, gw, p, "Giant Clank");
        if (!cw.empty()) { clank.skin(cw, p, n); RigidCheck(clank, cw, p, "Clank"); }
        else std::printf("  (no Clank in this scene)\n");
    }

    std::printf("3. bake\n");
    std::vector<int> scenes;
    for (int i = 3; i < argc; ++i) scenes.push_back(std::atoi(argv[i]));
    if (scenes.empty()) scenes = {8, 9};
    fs::remove_all(fs::u8path(out));
    std::uint64_t total = 0;
    for (int sc : scenes) {
        gcmod::BakeStats st;
        const auto t0 = Clock::now();
        const bool ok = ts.bake_scene(sc, out, (level / "textures").string(), nullptr, st, err);
        const double sec = std::chrono::duration<double>(Clock::now() - t0).count();
        std::printf(" scene %d: %s %s  ticks(actor-ticks) %d files %d duplicates %d bytes %.1f MB  %.2f s (skin %.0f ms, write %.0f ms)\n", sc, ok ? "ok" : "FAIL", err.c_str(), st.ticks, st.files,
                    st.duplicates, st.bytes / 1048576.0, sec, st.skin_ms, st.write_ms);
        Check(ok, "bake_scene");
        total += st.bytes;
        for (bool isg : {true, false}) {
            std::vector<int> rep;
            if (!gcmod::TransformScene::read_baked_index(out, sc, isg, rep)) { std::printf("  no %s index\n", isg ? "giant" : "clank"); continue; }
            const int tick = (int)rep.size() / 2;
            std::vector<gc::Mat4> gw, cw;
            ts.joints_at(sc, tick, gw, cw);
            std::vector<float> p, n;
            (isg ? giant : clank).skin(isg ? gw : cw, p, n);
            std::vector<std::vector<float>> prims;
            const std::string f = (fs::path(out) / gcmod::TransformScene::baked_file_name(sc, isg, rep[tick])).string();
            const bool rb = ReadBack(f, prims);
            double worst = 0;
            size_t checked = 0;
            if (rb && rep[tick] == tick) {
                // every glb position must be a skinned position of the same vertex set: compare as multisets by sorting is heavy; use the max of min distances on a sample
                for (const auto& pv : prims) for (size_t i = 0; i < pv.size(); i += 3 * 97) {
                    double best = 1e30;
                    for (int v = 0; v < (isg ? giant : clank).source_vertex_count(); ++v) {
                        const double dx = pv[i] - p[size_t(v) * 3], dy = pv[i + 1] - p[size_t(v) * 3 + 1], dz = pv[i + 2] - p[size_t(v) * 3 + 2];
                        best = std::min(best, std::sqrt(dx * dx + dy * dy + dz * dz));
                    }
                    worst = std::max(worst, best);
                    ++checked;
                }
            }
            std::printf("  %s tick %d (file of tick %d): read back %s, %zu sampled vertices, max distance to the skinned set %.3g\n", isg ? "giant" : "clank", tick, rep[tick], rb ? "ok" : "FAILED", checked, worst);
            Check(rb, "the glb reads back with cgltf (external static buffer)");
            if (checked) Check(worst < 1e-5, "glb vertices equal the skinned vertices");
        }
    }
    std::uint64_t disk = 0;
    for (auto& e : fs::recursive_directory_iterator(fs::u8path(out))) if (e.is_regular_file()) disk += e.file_size();
    std::printf("total on disk: %.1f MB (counted %.1f MB)\n", disk / 1048576.0, total / 1048576.0);
    std::printf("%s (%d failures)\n", g_fail ? "FAIL" : "ALL OK", g_fail);
    return g_fail ? 1 : 0;
}
