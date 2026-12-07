// Usage: gc_model_test <moby_419.glb> <out_dir>
// Returns non-zero on failure. Build: see report / scratch CMake (links src/gc_model.cpp, C++17).
#include "../src/gc_model.hpp"
#include "../src/cgltf.h"  // declarations only; the implementation lives in gc_model.cpp

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

using gc::Mat4;

static int g_fail = 0;
#define CHECK(cond, ...) do { if (!(cond)) { ++g_fail; std::printf("FAIL: "); std::printf(__VA_ARGS__); std::printf("\n"); } } while (0)

static void xf(const Mat4& m, const double p[3], double o[3]) {
    for (int i = 0; i < 3; ++i) o[i] = m[i] * p[0] + m[4 + i] * p[1] + m[8 + i] * p[2] + m[12 + i];
}

struct Stats {
    std::vector<double> d;
    void add(double x) { d.push_back(x); }
    double max() const { return d.empty() ? 0 : *std::max_element(d.begin(), d.end()); }
    double pct(double p) const {
        if (d.empty()) return 0;
        std::vector<double> s = d;
        std::sort(s.begin(), s.end());
        return s[std::min(s.size() - 1, (size_t)(p * (s.size() - 1) + 0.5))];
    }
};

int main(int argc, char** argv) {
    if (argc < 3) { std::printf("usage: %s <glb> <out_dir>\n", argv[0]); return 2; }
    gc::Model m;
    std::string err;
    if (!m.load(argv[1], &err)) { std::printf("load failed: %s\n", err.c_str()); return 1; }

    // (a)
    std::printf("(a) joints=%d clips=%d bind_mismatch(TRS vs inverse(IBM))=%.3g\n", m.joint_count(), m.clip_count(), m.bind_mismatch());
    for (int c = 0; c < m.clip_count(); ++c) std::printf("    clip %2d %-12s %.4fs\n", c, m.clip_name(c).c_str(), m.clip_duration(c));
    CHECK(m.joint_count() > 0 && m.clip_count() > 0, "no joints/clips");
    CHECK(m.bind_mismatch() < 1e-3f, "node-TRS bind pose differs from inverse(IBM): %g", m.bind_mismatch());

    // (b)
    std::vector<int> joints = m.write_parts(argv[2], &err);
    if (!err.empty()) std::printf("write error: %s\n", err.c_str());
    size_t tris = 0, verts = 0;
    for (const auto& p : m.parts()) for (const auto& pr : p.prims) { tris += pr.idx.size() / 3; verts += pr.src.size(); }
    std::printf("(b) parts=%zu (files=%zu) source_tris=%d part_tris=%zu part_verts=%zu source_verts=%d\n", m.parts().size(), joints.size(),
                m.source_triangle_count(), tris, verts, m.source_vertex_count());
    CHECK(tris == (size_t)m.source_triangle_count(), "triangle count mismatch");
    CHECK(tris == 6070, "expected 6070 triangles, got %zu", tris);
    CHECK(joints.size() == m.parts().size() && std::is_sorted(joints.begin(), joints.end()), "write_parts return value");

    // (c)
    const int clips[3] = {0, 3, 5};
    Stats s1, s2, s1own;
    for (int ci : clips) {
        if (ci >= m.clip_count()) continue;
        float dur = m.clip_duration(ci);
        const float times[3] = {0.f, 0.37f, dur * 0.9f};
        for (float t : times) {
            std::vector<Mat4> jw;
            m.evaluate(ci, t, jw);
            Stats a, b, ao;
            for (const auto& part : m.parts())
                for (const auto& pr : part.prims)
                    for (size_t v = 0; v < pr.src.size(); ++v) {
                        int sv = (int)pr.src[v];
                        float w[4]; int jn[4], nz = 0, nzj = -1; float p0[3];
                        m.source_weights(sv, w); m.source_joints(sv, jn); m.source_position(sv, p0);
                        for (int k = 0; k < 4; ++k) if (w[k] > 0) { ++nz; nzj = jn[k]; }
                        double src[3] = {p0[0], p0[1], p0[2]}, skin[3] = {0, 0, 0};
                        for (int k = 0; k < 4; ++k) {
                            if (w[k] <= 0) continue;
                            double t1[3], t2[3];
                            xf(m.inverse_bind(jn[k]), src, t1);
                            xf(jw[jn[k]], t1, t2);
                            for (int i = 0; i < 3; ++i) skin[i] += w[k] * t2[i];
                        }
                        double loc[3] = {pr.pos[v * 3], pr.pos[v * 3 + 1], pr.pos[v * 3 + 2]}, rig[3];
                        xf(jw[part.joint], loc, rig);  // placement matrix == jointWorld[j]
                        double dist = std::sqrt((rig[0]-skin[0])*(rig[0]-skin[0]) + (rig[1]-skin[1])*(rig[1]-skin[1]) + (rig[2]-skin[2])*(rig[2]-skin[2]));
                        if (nz == 1) { a.add(dist); s1.add(dist); if (nzj == part.joint) { ao.add(dist); s1own.add(dist); } }
                        else if (nz >= 2) { b.add(dist); s2.add(dist); }
                    }
            std::printf("(c) clip %d t=%.3f  single-weight: n=%zu max=%.5f p99=%.5f | multi-weight: n=%zu max=%.4f p99=%.4f\n", ci, t, a.d.size(),
                        a.max(), a.pct(0.99), b.d.size(), b.max(), b.pct(0.99));
        }
    }
    std::printf("(c) overall single-weight: max=%.6f p99=%.6f | own-joint single-weight: max=%.3g p99=%.3g | multi-weight: max=%.4f p99=%.4f\n", s1.max(), s1.pct(0.99), s1own.max(), s1own.pct(0.99), s2.max(), s2.pct(0.99));
    // single-weight vertices in a part owned by a different joint legitimately deviate; they should be rare.
    size_t offJoint = 0, singles = 0;
    for (const auto& part : m.parts()) for (const auto& pr : part.prims) for (uint32_t sv : pr.src) {
        float w[4]; int jn[4], nz = 0, nzj = -1; m.source_weights((int)sv, w); m.source_joints((int)sv, jn);
        for (int k = 0; k < 4; ++k) if (w[k] > 0) { ++nz; nzj = jn[k]; }
        if (nz == 1) { ++singles; if (nzj != part.joint) ++offJoint; }
    }
    std::printf("    single-weight part vertices owned by a different joint: %zu of %zu\n", offJoint, singles);
    CHECK(s1own.max() < 1e-3, "single-weight (own joint) error unexpectedly large: %g", s1own.max());

    // (e) bind pose reproduces the source mesh
    {
        std::vector<Mat4> jw;
        m.evaluate_bind(jw);
        double worst = 0;
        for (const auto& part : m.parts())
            for (const auto& pr : part.prims)
                for (size_t v = 0; v < pr.src.size(); ++v) {
                    float p0[3]; m.source_position((int)pr.src[v], p0);
                    double loc[3] = {pr.pos[v * 3], pr.pos[v * 3 + 1], pr.pos[v * 3 + 2]}, r[3];
                    xf(jw[part.joint], loc, r);
                    double dd = std::sqrt((r[0]-p0[0])*(r[0]-p0[0]) + (r[1]-p0[1])*(r[1]-p0[1]) + (r[2]-p0[2])*(r[2]-p0[2]));
                    worst = std::max(worst, dd);
                }
        std::printf("(e) bind pose max distance to source mesh = %.3g\n", worst);
        CHECK(worst < 1e-3, "bind pose mismatch %g", worst);
    }

    // (d) reload a written part with cgltf
    {
        const gc::Part* big = nullptr;
        for (const auto& p : m.parts()) {
            size_t n = 0, bn = 0;
            for (auto& pr : p.prims) n += pr.src.size();
            if (big) for (auto& pr : big->prims) bn += pr.src.size();
            if (!big || n > bn) big = &p;
        }
        if (big) {
            char fn[64]; std::snprintf(fn, sizeof fn, "/part_%03d.glb", big->joint);
            std::string path = std::string(argv[2]) + fn;
            cgltf_options o{}; cgltf_data* g = nullptr;
            bool ok = cgltf_parse_file(&o, path.c_str(), &g) == cgltf_result_success && cgltf_load_buffers(&o, g, path.c_str()) == cgltf_result_success &&
                      cgltf_validate(g) == cgltf_result_success;
            CHECK(ok, "cgltf could not parse/validate %s", path.c_str());
            if (ok) {
                size_t pv = 0, ev = 0; bool uriOk = true;
                CHECK(g->meshes_count == 1 && g->nodes_count == 1 && g->skins_count == 0 && g->animations_count == 0, "unexpected structure");
                for (size_t i = 0; i < g->meshes[0].primitives_count; ++i) {
                    const cgltf_primitive& pr = g->meshes[0].primitives[i];
                    for (size_t a = 0; a < pr.attributes_count; ++a) if (pr.attributes[a].type == cgltf_attribute_type_position) pv += pr.attributes[a].data->count;
                    if (pr.material && pr.material->pbr_metallic_roughness.base_color_texture.texture) {
                        const char* u = pr.material->pbr_metallic_roughness.base_color_texture.texture->image->uri;
                        uriOk = uriOk && u && std::string(u).rfind("../textures/moby_", 0) == 0;
                    }
                }
                for (auto& pr : big->prims) ev += pr.src.size();
                std::printf("(d) %s: nodes=%zu prims=%zu verts=%zu (expected %zu) node=%s uri_ok=%d\n", fn + 1, g->nodes_count, g->meshes[0].primitives_count,
                            pv, ev, g->nodes[0].name, (int)uriOk);
                CHECK(pv == ev, "vertex count mismatch after reload");
                CHECK(uriOk, "texture uri not preserved");
                cgltf_free(g);
            }
        }
    }

    std::printf(g_fail ? "RESULT: FAIL (%d)\n" : "RESULT: PASS\n", g_fail);
    return g_fail ? 1 : 0;
}
