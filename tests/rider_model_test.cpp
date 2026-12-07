// Standalone check of src/rider_model.* on Ratchet's moby_0.glb (not part of the CMake build).
// Usage: rider_model_test <moby_0.glb> <out_dir/mobys> <report.txt> [max_parts=36]
// Build (from the giant-clank folder):
//   clang++ -std=c++17 -O2 -Wall tests/rider_model_test.cpp src/rider_model.cpp src/gc_model.cpp -o <scratch>/rider_model_test.exe
// Returns non-zero on failure.
#include "../src/rider_model.hpp"
#include "../src/cgltf.h"  // declarations only; the implementation lives in gc_model.cpp

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

using gc::Mat4;

static int g_fail = 0;
#define CHECK(cond, ...) do { if (!(cond)) { ++g_fail; std::printf("FAIL: "); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

static void xf(const Mat4& m, const double p[3], double o[3]) {
    for (int i = 0; i < 3; ++i) o[i] = m[i] * p[0] + m[4 + i] * p[1] + m[8 + i] * p[2] + m[12 + i];
}

// true skinned position (model space) of every source vertex, for the joint world matrices jw
static void skin(const gc::Model& m, const std::vector<Mat4>& jw, std::vector<double>& out) {
    const int nv = m.source_vertex_count();
    out.assign(3 * (size_t)nv, 0.0);
    for (int v = 0; v < nv; ++v) {
        float p0[3], w[4];
        int jn[4];
        m.source_position(v, p0);
        m.source_weights(v, w);
        m.source_joints(v, jn);
        const double src3[3] = {p0[0], p0[1], p0[2]};
        for (int k = 0; k < 4; ++k) {
            if (w[k] <= 0) continue;
            double t1[3], t2[3];
            xf(m.inverse_bind(jn[k]), src3, t1);
            xf(jw[jn[k]], t1, t2);
            for (int i = 0; i < 3; ++i) out[(size_t)v * 3 + i] += w[k] * t2[i];
        }
    }
}

// distance of every part vertex (one per distinct source vertex of each part) from its true skinned position
static void collect_errors(const std::vector<gc::Part>& parts, const std::vector<Mat4>& jw, const std::vector<double>& skinned, std::vector<double>& errs) {
    for (const gc::Part& p : parts)
        for (const auto& pr : p.prims)
            for (size_t v = 0; v < pr.src.size(); ++v) {
                const double loc[3] = {pr.pos[v * 3], pr.pos[v * 3 + 1], pr.pos[v * 3 + 2]};
                double o[3];
                xf(jw[p.joint], loc, o);
                const size_t sv = pr.src[v];
                const double dx = o[0] - skinned[sv * 3], dy = o[1] - skinned[sv * 3 + 1], dz = o[2] - skinned[sv * 3 + 2];
                errs.push_back(std::sqrt(dx * dx + dy * dy + dz * dz));
            }
}

struct ErrStats { double mean = 0, p99 = 0, max = 0; size_t n = 0; };
static ErrStats stats_of(std::vector<double>& errs) {
    ErrStats s;
    s.n = errs.size();
    if (errs.empty()) return s;
    std::sort(errs.begin(), errs.end());
    double sum = 0;
    for (double e : errs) sum += e;
    s.mean = sum / errs.size();
    s.p99 = errs[(size_t)(0.99 * (errs.size() - 1))];
    s.max = errs.back();
    return s;
}

int main(int argc, char** argv) {
    if (argc < 4) { std::printf("usage: %s <moby_0.glb> <out_dir/mobys> <report.txt> [max_parts=36]\n", argv[0]); return 2; }
    const std::string src = argv[1], out_dir = argv[2], report_path = argv[3];
    const int max_parts = argc > 4 ? std::atoi(argv[4]) : gc::kRiderMaxParts;
    std::FILE* rep = std::fopen(report_path.c_str(), "w");
    if (!rep) { std::printf("cannot write %s\n", report_path.c_str()); return 1; }
#define OUT(...) do { std::printf(__VA_ARGS__); std::fprintf(rep, __VA_ARGS__); } while (0)

    // (1) build, as the mod does (with the given part budget)
    std::vector<int> part_joints;
    std::string err;
    gc::RiderStats st;
    const bool built = gc::build_rider_parts(src, out_dir, part_joints, err, &st, max_parts);
    CHECK(built, "build_rider_parts: %s", err.c_str());
    if (!built) { std::fclose(rep); return 1; }
    OUT("Ratchet rider parts (source %s), max_parts=%d\n", src.c_str(), max_parts);
    OUT("joints=%d source_verts=%d source_tris=%d\n", st.joints, st.source_verts, st.source_tris);
    OUT("rigid_verts=%d (%.2f%%) non_rigid_verts=%d (%.2f%%) rigid threshold=%.3f\n", st.rigid_verts,
        100.0 * st.rigid_verts / st.source_verts, st.source_verts - st.rigid_verts, 100.0 * (st.source_verts - st.rigid_verts) / st.source_verts, gc::kRigidWeight);
    OUT("mixed_tris (vertices with different dominant joints)=%d\n", st.mixed_tris);
    OUT("per-joint parts=%d, folded into a kept ancestor=%d, kept parts written=%d in %s\n", st.parts + st.merged_parts, st.merged_parts, st.parts,
        out_dir.c_str());
    OUT("clip %s duration=%.4fs\n", gc::kRiderClip, st.clip_duration);

    // (2) the model and its clips
    gc::Model m;
    if (!m.load(src, &err)) { std::printf("load failed: %s\n", err.c_str()); std::fclose(rep); return 1; }
    const int clip = gc::rider_clip_index(m, gc::kRiderClip);
    CHECK(clip >= 0, "clip %s not found", gc::kRiderClip);
    CHECK(m.joint_count() == 113, "expected 113 joints, got %d", m.joint_count());
    CHECK(m.bind_mismatch() < 1e-3f, "bind pose mismatch %g", m.bind_mismatch());
    OUT("clips=%d bind_mismatch=%.3g\n", m.clip_count(), m.bind_mismatch());

    // (3) the merged parts: the same as the files, budget respected, every triangle present once
    std::vector<int> kept;
    std::vector<gc::Part> parts;
    CHECK(gc::merge_rider_parts(m, max_parts, gc::RiderKeep::kGreedyPose, kept, parts, err), "merge_rider_parts: %s", err.c_str());
    CHECK(kept == part_joints, "kept joints differ from the part files written");
    CHECK(max_parts < 1 || (int)parts.size() <= max_parts, "%zu parts exceed max_parts %d", parts.size(), max_parts);
    size_t part_verts = 0, part_tris = 0;
    for (const gc::Part& p : parts)
        for (const auto& pr : p.prims) { part_verts += pr.src.size(); part_tris += pr.idx.size() / 3; }
    CHECK(part_tris == (size_t)st.source_tris, "merged triangles %zu != source %d", part_tris, st.source_tris);

    // the part files: reload with cgltf, vertex/triangle counts against the merged parts
    size_t file_verts = 0, file_tris = 0;
    int reloaded = 0;
    for (int j : part_joints) {
        char fn[64];
        std::snprintf(fn, sizeof fn, "/part_%03d.glb", j);
        const std::string path = out_dir + fn;
        cgltf_options o{};
        cgltf_data* g = nullptr;
        const bool ok = cgltf_parse_file(&o, path.c_str(), &g) == cgltf_result_success && cgltf_load_buffers(&o, g, path.c_str()) == cgltf_result_success &&
                        cgltf_validate(g) == cgltf_result_success;
        CHECK(ok, "cgltf could not parse/validate %s", path.c_str());
        if (!ok) continue;
        ++reloaded;
        CHECK(g->meshes_count == 1 && g->nodes_count == 1, "unexpected structure in %s", path.c_str());
        size_t pv = 0, pt = 0;
        for (size_t i = 0; i < g->meshes[0].primitives_count; ++i) {
            const cgltf_primitive& pr = g->meshes[0].primitives[i];
            for (size_t a = 0; a < pr.attributes_count; ++a)
                if (pr.attributes[a].type == cgltf_attribute_type_position) pv += pr.attributes[a].data->count;
            if (pr.indices) pt += pr.indices->count / 3;
            if (pr.material && pr.material->pbr_metallic_roughness.base_color_texture.texture) {
                const char* u = pr.material->pbr_metallic_roughness.base_color_texture.texture->image->uri;
                CHECK(u && std::string(u).rfind("../textures/", 0) == 0, "texture uri in %s not preserved", path.c_str());
            }
        }
        file_verts += pv;
        file_tris += pt;
        cgltf_free(g);
    }
    CHECK(reloaded == (int)part_joints.size(), "only %d of %zu parts reloaded", reloaded, part_joints.size());
    CHECK(file_verts == part_verts, "part file vertices %zu != merged parts %zu", file_verts, part_verts);
    CHECK(file_tris == part_tris, "part file triangles %zu != merged parts %zu", file_tris, part_tris);
    OUT("part files reloaded=%d part_verts=%zu part_tris=%zu (source tris %d)\n", reloaded, file_verts, file_tris, st.source_tris);
    {
        // every image the source names must have been copied to <out_dir>/../textures
        cgltf_options o{};
        cgltf_data* g = nullptr;
        if (cgltf_parse_file(&o, src.c_str(), &g) == cgltf_result_success) {
            int copied = 0;
            for (size_t i = 0; i < g->images_count; ++i) {
                const std::string u = g->images[i].uri ? g->images[i].uri : "";
                const std::string name = u.substr(std::string("../textures/").size());
                const std::string dst = out_dir + "/../textures/" + name;
                if (std::FILE* f = std::fopen(dst.c_str(), "rb")) { std::fclose(f); ++copied; }
                else CHECK(false, "texture %s not copied", dst.c_str());
            }
            OUT("textures copied=%d of %zu\n", copied, g->images_count);
            cgltf_free(g);
        }
    }

    // triangle share of every kept part, and how many per-joint parts were folded into it (the part itself included)
    std::vector<char> is_kept(m.joint_count(), 0);
    for (int j : kept) is_kept[j] = 1;
    std::vector<int> folded(m.joint_count(), 0);
    for (const gc::Part& op : m.parts()) {
        int j = op.joint;
        while (j >= 0 && !is_kept[j]) j = m.parent(j);
        if (j >= 0) ++folded[j];
    }
    OUT("\nkept parts (joint, parent, per-joint parts folded in, verts, tris, triangle share):\n");
    for (const gc::Part& p : parts) {
        size_t nv = 0, nt = 0;
        for (const auto& pr : p.prims) { nv += pr.src.size(); nt += pr.idx.size() / 3; }
        OUT("  part_%03d parent=%3d folded=%3d verts=%5zu tris=%5zu share=%6.2f%%\n", p.joint, m.parent(p.joint), folded[p.joint], nv, nt,
            100.0 * nt / st.source_tris);
    }

    // rest pose: the merged parts placed at bind must land exactly on the source vertices
    std::vector<Mat4> bind;
    m.evaluate_bind(bind);
    double bind_err = 0;
    for (const gc::Part& p : parts)
        for (const auto& pr : p.prims)
            for (size_t v = 0; v < pr.src.size(); ++v) {
                const double loc[3] = {pr.pos[v * 3], pr.pos[v * 3 + 1], pr.pos[v * 3 + 2]};
                double o[3];
                xf(bind[p.joint], loc, o);
                float sp[3];
                m.source_position((int)pr.src[v], sp);
                for (int i = 0; i < 3; ++i) bind_err = std::max(bind_err, std::fabs(o[i] - (double)sp[i]));
            }
    CHECK(bind_err < 1e-3, "rest pose not exact: max error %g", bind_err);
    OUT("rest pose of the merged parts vs source vertices: max error %.3g\n", bind_err);

    // the cling pose at t=0 : joint world positions (model space, Z up)
    std::vector<Mat4> jw;
    CHECK(gc::rider_evaluate(m, gc::kRiderClip, 0.f, jw), "rider_evaluate failed");
    OUT("\njoint positions at %s t=0 (model space, x y z) and bind:\n", gc::kRiderClip);
    for (int j = 0; j < m.joint_count(); ++j) {
        const Mat4& w = jw[j];
        const Mat4& b = bind[j];
        OUT("  j%03d parent=%3d  pose (%8.3f %8.3f %8.3f)  bind (%8.3f %8.3f %8.3f)\n", j, m.parent(j), w[12], w[13], w[14], b[12], b[13], b[14]);
    }

    // true skinned pose vs the rigid parts, at t=0
    std::vector<double> skinned;
    skin(m, jw, skinned);
    {
        double sx0 = 1e30, sy0 = 1e30, sz0 = 1e30, sx1 = -1e30, sy1 = -1e30, sz1 = -1e30;
        for (int v = 0; v < st.source_verts; ++v) {
            const double* s = &skinned[(size_t)v * 3];
            sx0 = std::min(sx0, s[0]); sx1 = std::max(sx1, s[0]);
            sy0 = std::min(sy0, s[1]); sy1 = std::max(sy1, s[1]);
            sz0 = std::min(sz0, s[2]); sz1 = std::max(sz1, s[2]);
        }
        double px0 = 1e30, py0 = 1e30, pz0 = 1e30, px1 = -1e30, py1 = -1e30, pz1 = -1e30;
        for (const gc::Part& p : parts)
            for (const auto& pr : p.prims)
                for (size_t v = 0; v < pr.src.size(); ++v) {
                    const double loc[3] = {pr.pos[v * 3], pr.pos[v * 3 + 1], pr.pos[v * 3 + 2]};
                    double o[3];
                    xf(jw[p.joint], loc, o);
                    px0 = std::min(px0, o[0]); px1 = std::max(px1, o[0]);
                    py0 = std::min(py0, o[1]); py1 = std::max(py1, o[1]);
                    pz0 = std::min(pz0, o[2]); pz1 = std::max(pz1, o[2]);
                }
        OUT("\nbounding box, true skinned pose: x[%.3f..%.3f] y[%.3f..%.3f] z[%.3f..%.3f]  size (%.3f %.3f %.3f)\n", sx0, sx1, sy0, sy1, sz0, sz1,
            sx1 - sx0, sy1 - sy0, sz1 - sz0);
        OUT("bounding box, rigid parts posed: x[%.3f..%.3f] y[%.3f..%.3f] z[%.3f..%.3f]  size (%.3f %.3f %.3f)\n", px0, px1, py0, py1, pz0, pz1,
            px1 - px0, py1 - py0, pz1 - pz0);
    }
    std::vector<double> errs0;
    collect_errors(parts, jw, skinned, errs0);
    const ErrStats e0 = stats_of(errs0);
    OUT("part vertex error vs true skinning, t=0: mean=%.4f p99=%.4f max=%.4f (model units; over %zu part vertices)\n", e0.mean, e0.p99, e0.max, e0.n);
    CHECK(e0.mean < 1.0, "mean part error %.4f too large", e0.mean);

    // (4) the same measures for the unmerged 96-part split, the largest-triangle rule and the greedy rule. Over the clip: 32
    // times at the centres of equal slices, which the greedy rule does not see (it measures 8 times at the slice starts).
    const double dur = m.clip_duration(clip);
    struct Variant { const char* name; int max; gc::RiderKeep rule; };
    const Variant variants[] = {{"unmerged (per joint)", 0, gc::RiderKeep::kGreedyPose},
                                {"largest triangles", max_parts, gc::RiderKeep::kLargestTriangles},
                                {"greedy pose", max_parts, gc::RiderKeep::kGreedyPose}};
    OUT("\npose error vs true skinning (model units): t=0 mean/p99/max, then over the clip (32 times) mean/p99/max\n");
    for (const Variant& vr : variants) {
        std::vector<int> vk;
        std::vector<gc::Part> vp;
        std::string verr;
        if (!gc::merge_rider_parts(m, vr.max, vr.rule, vk, vp, verr)) { OUT("  %s: %s\n", vr.name, verr.c_str()); continue; }
        std::vector<double> e_t0;
        collect_errors(vp, jw, skinned, e_t0);
        const ErrStats a = stats_of(e_t0);
        std::vector<double> e_clip;
        const int nsamp = 32;
        std::vector<Mat4> jt;
        std::vector<double> sk;
        for (int k = 0; k < nsamp; ++k) {
            m.evaluate(clip, (float)(dur * (k + 0.5) / nsamp), jt);
            skin(m, jt, sk);
            collect_errors(vp, jt, sk, e_clip);
        }
        const ErrStats b = stats_of(e_clip);
        std::size_t tri_max = 0;
        for (const gc::Part& p : vp) {
            std::size_t t = 0;
            for (const auto& pr : p.prims) t += pr.idx.size() / 3;
            tri_max = std::max(tri_max, t);
        }
        OUT("  %-22s parts=%3zu  t0 %.4f / %.4f / %.4f   clip %.4f / %.4f / %.4f   largest part %.2f%% of tris\n", vr.name, vp.size(), a.mean, a.p99,
            a.max, b.mean, b.p99, b.max, 100.0 * tri_max / st.source_tris);
    }

    OUT("\nRESULT: %s (%d failures)\n", g_fail ? "FAIL" : "PASS", g_fail);
    std::fclose(rep);
    return g_fail ? 1 : 0;
}
