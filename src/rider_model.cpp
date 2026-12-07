// See rider_model.hpp. Uses gc::Model (gc_model.cpp, which owns the cgltf implementation) and cgltf declarations for the image list.
#include "rider_model.hpp"

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <filesystem>
#include <limits>
#include <map>
#include <system_error>
#include <unordered_map>

#include "cgltf.h"  // declarations only; CGLTF_IMPLEMENTATION lives in gc_model.cpp

namespace gc {

namespace {

constexpr int kSamples = 8;  // evenly spaced times of the rider clip at which RiderKeep::kGreedyPose measures the pose error

Mat4 identity_mat() {
    Mat4 m{};
    m[0] = m[5] = m[10] = m[15] = 1.f;
    return m;
}

// column-major a * b, accumulated in double
Mat4 mul(const Mat4& a, const Mat4& b) {
    Mat4 r{};
    for (int c = 0; c < 4; ++c)
        for (int row = 0; row < 4; ++row) {
            double s = 0;
            for (int k = 0; k < 4; ++k) s += (double)a[k * 4 + row] * b[c * 4 + k];
            r[c * 4 + row] = (float)s;
        }
    return r;
}

void xform(const Mat4& m, const double p[3], double o[3]) {
    for (int i = 0; i < 3; ++i) o[i] = m[i] * p[0] + m[4 + i] * p[1] + m[8 + i] * p[2] + m[12 + i];
}

// Normal under M: inverse transpose of the upper 3x3 (cofactor matrix over the determinant), normalized.
void xform_normal(const Mat4& m, const float n[3], float o[3]) {
    const double a = m[0], b = m[4], c = m[8], d = m[1], e = m[5], f = m[9], g = m[2], h = m[6], i = m[10];
    const double det = a * (e * i - f * h) - b * (d * i - f * g) + c * (d * h - e * g);
    const double cof[3][3] = {{e * i - f * h, -(d * i - f * g), d * h - e * g},
                              {-(b * i - c * h), a * i - c * g, -(a * h - b * g)},
                              {b * f - c * e, -(a * f - c * d), a * e - b * d}};
    double r[3] = {n[0], n[1], n[2]};
    if (std::fabs(det) > 1e-12)
        for (int k = 0; k < 3; ++k) r[k] = (cof[k][0] * n[0] + cof[k][1] * n[1] + cof[k][2] * n[2]) / det;
    const double len = std::sqrt(r[0] * r[0] + r[1] * r[1] + r[2] * r[2]);
    for (int k = 0; k < 3; ++k) o[k] = (float)(len > 1e-12 ? r[k] / len : n[k]);
}

// The triangles of `members` (parts whose triangles go to joint K), with vertices in K's local space. A part vertex is stored
// as inverse(bindWorld[j]) * source position, so inverse(bindWorld[K]) * bindWorld[j] * local maps it into K exactly.
// Source vertices are unique per (joint, material) as in gc_model; here they are unique per (K, material) too.
Part fold_into(const Model& m, int K, const std::vector<const Part*>& members) {
    Part out;
    out.joint = K;
    const Mat4 ibm_k = m.inverse_bind(K);
    std::map<int, PartPrim> prims;                                // by source material, as gc_model orders them
    std::map<int, std::unordered_map<uint32_t, uint32_t>> at;    // material -> source vertex -> index in prims[material]
    for (const Part* p : members) {
        const bool own = p->joint == K;
        const Mat4 M = own ? identity_mat() : mul(ibm_k, m.bind_world(p->joint));
        for (const PartPrim& pp : p->prims) {
            PartPrim& dst = prims[pp.material];
            dst.material = pp.material;
            auto& index = at[pp.material];
            for (uint32_t li : pp.idx) {
                const uint32_t sv = pp.src[li];
                auto it = index.find(sv);
                if (it == index.end()) {
                    it = index.emplace(sv, (uint32_t)dst.src.size()).first;
                    float pos[3], nrm[3];
                    if (own) {
                        std::memcpy(pos, &pp.pos[li * 3], sizeof pos);
                        std::memcpy(nrm, &pp.nrm[li * 3], sizeof nrm);
                    } else {
                        const double q[3] = {pp.pos[li * 3], pp.pos[li * 3 + 1], pp.pos[li * 3 + 2]};
                        double o[3];
                        xform(M, q, o);
                        for (int k = 0; k < 3; ++k) pos[k] = (float)o[k];
                        xform_normal(M, &pp.nrm[li * 3], nrm);
                    }
                    dst.pos.insert(dst.pos.end(), pos, pos + 3);
                    dst.nrm.insert(dst.nrm.end(), nrm, nrm + 3);
                    dst.uv.insert(dst.uv.end(), &pp.uv[li * 2], &pp.uv[li * 2] + 2);
                    dst.col.insert(dst.col.end(), &pp.col[li * 4], &pp.col[li * 4] + 4);
                    dst.light.push_back(pp.light[li]);
                    dst.src.push_back(sv);
                }
                dst.idx.push_back(it->second);
            }
        }
    }
    for (auto& kv : prims) out.prims.push_back(std::move(kv.second));
    return out;
}

// Pose error of every source vertex when rigidly placed in joint K, against its true skinned position, at kSamples times
// of the clip: e[(K * kSamples + s) * nv + v]. Only joints that own a part are filled.
struct PoseErrors {
    int nv = 0;
    std::vector<float> e;
    float at(int K, int s, int v) const { return e[((size_t)K * kSamples + s) * nv + v]; }
};

PoseErrors pose_errors(const Model& m, int clip, const std::vector<int>& part_of) {
    PoseErrors pe;
    const int nj = m.joint_count(), nv = m.source_vertex_count();
    pe.nv = nv;
    pe.e.assign((size_t)nj * kSamples * nv, 0.f);
    std::vector<double> sp(3 * (size_t)nv);
    std::vector<int> sj(4 * (size_t)nv);
    std::vector<float> sw(4 * (size_t)nv);
    for (int v = 0; v < nv; ++v) {
        float p[3];
        m.source_position(v, p);
        for (int k = 0; k < 3; ++k) sp[3 * (size_t)v + k] = p[k];
        m.source_joints(v, &sj[4 * (size_t)v]);
        m.source_weights(v, &sw[4 * (size_t)v]);
    }
    std::vector<Mat4> jw;
    std::vector<double> skinned(3 * (size_t)nv);
    const double dur = m.clip_duration(clip);
    for (int s = 0; s < kSamples; ++s) {
        m.evaluate(clip, (float)(dur * s / kSamples), jw);
        for (int v = 0; v < nv; ++v) {
            double acc[3] = {0, 0, 0};
            for (int k = 0; k < 4; ++k) {
                const size_t idx = 4 * (size_t)v + k;
                if (sw[idx] <= 0) continue;
                const int j = sj[idx];
                double loc[3], world[3];
                xform(m.inverse_bind(j), &sp[3 * (size_t)v], loc);
                xform(jw[j], loc, world);
                for (int i = 0; i < 3; ++i) acc[i] += sw[idx] * world[i];
            }
            for (int i = 0; i < 3; ++i) skinned[3 * (size_t)v + i] = acc[i];
        }
        for (int K = 0; K < nj; ++K) {
            if (part_of[K] < 0) continue;
            for (int v = 0; v < nv; ++v) {
                double loc[3], posed[3];
                xform(m.inverse_bind(K), &sp[3 * (size_t)v], loc);
                xform(jw[K], loc, posed);
                const double dx = posed[0] - skinned[3 * (size_t)v], dy = posed[1] - skinned[3 * (size_t)v + 1],
                             dz = posed[2] - skinned[3 * (size_t)v + 2];
                pe.e[((size_t)K * kSamples + s) * nv + v] = (float)std::sqrt(dx * dx + dy * dy + dz * dz);
            }
        }
    }
    return pe;
}

}  // namespace

int rider_clip_index(const Model& m, const std::string& name) {
    for (int c = 0; c < m.clip_count(); ++c)
        if (m.clip_name(c) == name) return c;
    return -1;
}

bool rider_evaluate(const Model& m, const std::string& clip_name, float time, std::vector<Mat4>& out) {
    const int c = rider_clip_index(m, clip_name);
    if (c < 0) return false;
    m.evaluate(c, time, out);
    return true;
}

bool merge_rider_parts(const Model& m, int max_parts, RiderKeep rule, std::vector<int>& kept, std::vector<Part>& out, std::string& err) {
    kept.clear();
    out.clear();
    const std::vector<Part>& parts = m.parts();
    const int np = (int)parts.size();
    const int nj = m.joint_count();
    if (np == 0) { err = "no parts to merge"; return false; }
    std::vector<int> part_of(nj, -1);  // part index of each joint, -1 when the joint owns no triangles
    for (int p = 0; p < np; ++p) part_of[parts[p].joint] = p;
    std::vector<int> tris(np, 0);
    for (int p = 0; p < np; ++p)
        for (const PartPrim& pp : parts[p].prims) tris[p] += (int)(pp.idx.size() / 3);

    // a part whose joint has no part-bearing ancestor has nothing to merge into: always kept (the root-most parts)
    std::vector<char> forced(np, 0);
    int nforced = 0;
    for (int p = 0; p < np; ++p) {
        bool has = false;
        for (int j = m.parent(parts[p].joint); j >= 0 && !has; j = m.parent(j)) has = part_of[j] >= 0;
        forced[p] = !has;
        nforced += forced[p];
    }
    // index of the kept part that takes part p's triangles: p itself when kept, else its nearest kept ancestor; -1 if none
    auto target = [&](int p, const std::vector<char>& keep) {
        for (int j = parts[p].joint; j >= 0; j = m.parent(j))
            if (part_of[j] >= 0 && keep[part_of[j]]) return part_of[j];
        return -1;
    };

    std::vector<char> keep(np, 1);
    if (max_parts >= 1 && max_parts < np) {
        if (nforced > max_parts) { err = "the root-most parts alone exceed max_parts"; return false; }
        const int clip = rider_clip_index(m, kRiderClip);
        const bool greedy = rule == RiderKeep::kGreedyPose && clip >= 0;
        std::fill(keep.begin(), keep.end(), 0);
        for (int p = 0; p < np; ++p) keep[p] = forced[p];
        if (!greedy) {
            std::vector<int> order;
            for (int p = 0; p < np; ++p)
                if (!forced[p]) order.push_back(p);
            std::stable_sort(order.begin(), order.end(), [&](int a, int b) { return tris[a] > tris[b]; });
            int n = nforced;
            for (int p : order) {
                if (n >= max_parts) break;
                keep[p] = 1;
                ++n;
            }
        } else {
            // greedy: start from every part and drop, one at a time, the droppable part whose merge adds the least total pose
            // error (sum over distinct (kept joint, source vertex) pairs and kSamples clip times)
            const PoseErrors pe = pose_errors(m, clip, part_of);
            const int nv = pe.nv;
            std::vector<std::vector<uint32_t>> verts(np);
            for (int p = 0; p < np; ++p) {
                for (const PartPrim& pp : parts[p].prims) verts[p].insert(verts[p].end(), pp.src.begin(), pp.src.end());
                std::sort(verts[p].begin(), verts[p].end());
                verts[p].erase(std::unique(verts[p].begin(), verts[p].end()), verts[p].end());
            }
            std::vector<uint32_t> stamp((size_t)nj * nv, 0);
            uint32_t gen = 0;
            auto cost = [&](const std::vector<char>& k) {
                ++gen;
                double sum = 0;
                for (int p = 0; p < np; ++p) {
                    const int q = target(p, k);
                    if (q < 0) return std::numeric_limits<double>::infinity();
                    const int K = parts[q].joint;
                    for (uint32_t v : verts[p]) {
                        uint32_t& st = stamp[(size_t)K * nv + v];
                        if (st == gen) continue;
                        st = gen;
                        for (int s = 0; s < kSamples; ++s) sum += pe.at(K, s, (int)v);
                    }
                }
                return sum;
            };
            std::fill(keep.begin(), keep.end(), 1);
            int n = np;
            while (n > max_parts) {
                int best = -1;
                double best_cost = std::numeric_limits<double>::infinity();
                for (int p = 0; p < np; ++p) {
                    if (!keep[p] || forced[p]) continue;
                    keep[p] = 0;
                    const double c = cost(keep);
                    keep[p] = 1;
                    if (c < best_cost) { best_cost = c; best = p; }
                }
                if (best < 0) { err = "cannot merge further"; return false; }
                keep[best] = 0;
                --n;
            }
        }
    }

    // fold every part into its target and emit the kept joints in ascending order
    std::map<int, std::vector<const Part*>> members;  // kept joint -> parts folded into it
    for (int p = 0; p < np; ++p) {
        const int q = target(p, keep);
        if (q < 0) { err = "a part has no kept ancestor"; return false; }
        members[parts[q].joint].push_back(&parts[p]);
    }
    for (int j = 0; j < nj; ++j) {
        const auto it = members.find(j);
        if (it == members.end()) continue;
        kept.push_back(j);
        out.push_back(fold_into(m, j, it->second));
    }
    return true;
}

bool build_rider_parts(const std::string& src_glb, const std::string& out_dir, std::vector<int>& part_joints, std::string& err, RiderStats* stats,
                       int max_parts) {
    part_joints.clear();
    Model m;
    if (!m.load(src_glb, &err)) return false;

    RiderStats st;
    st.joints = m.joint_count();
    st.source_verts = m.source_vertex_count();
    st.source_tris = m.source_triangle_count();
    for (int v = 0; v < st.source_verts; ++v) {
        float w[4];
        int j[4];
        m.source_weights(v, w);
        m.source_joints(v, j);
        int best = 0;
        for (int k = 1; k < 4; ++k) if (w[k] > w[best]) best = k;
        if (w[best] >= kRigidWeight) ++st.rigid_verts;
    }
    // dominant joint per vertex, the same rule gc::Model uses for its split (first largest weight)
    std::vector<int> dom(st.source_verts);
    for (int v = 0; v < st.source_verts; ++v) {
        float w[4];
        int j[4];
        m.source_weights(v, w);
        m.source_joints(v, j);
        int best = 0;
        for (int k = 1; k < 4; ++k) if (w[k] > w[best]) best = k;
        dom[v] = j[best];
    }
    // the triangles are not exposed by gc::Model; count mixed triangles through the parts' source vertices instead:
    // a part vertex belongs to its part's joint, so a source vertex with another dominant joint appears in a foreign part.
    for (const Part& p : m.parts())
        for (const PartPrim& pp : p.prims)
            for (size_t i = 0; i + 2 < pp.idx.size(); i += 3) {
                const int a = dom[pp.src[pp.idx[i]]], b = dom[pp.src[pp.idx[i + 1]]], c = dom[pp.src[pp.idx[i + 2]]];
                if (a != b || b != c) ++st.mixed_tris;
            }
    st.clip_duration = 0;
    if (const int c = rider_clip_index(m, kRiderClip); c >= 0) st.clip_duration = m.clip_duration(c);

    // merge into the part budget: kept joints and their merged parts
    std::vector<int> kept;
    std::vector<Part> merged;
    if (!merge_rider_parts(m, max_parts, RiderKeep::kGreedyPose, kept, merged, err)) return false;
    st.merged_parts = (int)m.parts().size() - (int)kept.size();

    // parts: remove stale part files of an earlier run, then write
    std::error_code ec;
    std::filesystem::path dir = std::filesystem::u8path(out_dir);
    std::filesystem::create_directories(dir, ec);
    for (const auto& e : std::filesystem::directory_iterator(dir, ec)) {
        const std::string fn = e.path().filename().string();
        if (fn.size() > 9 && fn.rfind("part_", 0) == 0 && fn.substr(fn.size() - 4) == ".glb") std::filesystem::remove(e.path(), ec);
    }
    part_joints = m.write_parts(merged, out_dir, &err);
    if (part_joints.empty() || !err.empty()) { if (err.empty()) err = "no parts written"; return false; }
    st.parts = (int)part_joints.size();

    // textures named by the source's images, copied next to the mobys folder (uris stay "../textures/<name>")
    const std::filesystem::path src_dir = std::filesystem::u8path(src_glb).parent_path();
    cgltf_options opt{};
    cgltf_data* g = nullptr;
    if (cgltf_parse_file(&opt, src_glb.c_str(), &g) != cgltf_result_success) { err = "cgltf_parse_file failed: " + src_glb; return false; }
    struct Guard { cgltf_data* g; ~Guard() { cgltf_free(g); } } guard{g};
    const std::filesystem::path tex_dir = dir.parent_path() / "textures";
    std::filesystem::create_directories(tex_dir, ec);
    const char* kPrefix = "../textures/";
    for (size_t i = 0; i < g->images_count; ++i) {
        const char* uri = g->images[i].uri;
        if (!uri) continue;
        if (std::strncmp(uri, kPrefix, std::strlen(kPrefix)) != 0) { err = std::string("texture uri not under ../textures/: ") + uri; return false; }
        const std::string name = uri + std::strlen(kPrefix);
        std::filesystem::copy_file(src_dir / std::filesystem::u8path("../textures") / std::filesystem::u8path(name), tex_dir / std::filesystem::u8path(name),
                                   std::filesystem::copy_options::overwrite_existing, ec);
        if (ec) { err = "cannot copy texture " + name + ": " + ec.message(); return false; }
    }

    if (stats) *stats = st;
    return true;
}

}  // namespace gc
