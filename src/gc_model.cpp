// See gc_model.hpp. Uses cgltf (MIT) for reading; a tiny hand-written GLB writer for output.
#define CGLTF_IMPLEMENTATION
#include "cgltf.h"
#include "gc_model.hpp"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <map>
#include <unordered_map>

namespace gc {

namespace {

// ---------- matrix helpers (column-major) ----------
Mat4 identity() { Mat4 m{}; m[0] = m[5] = m[10] = m[15] = 1.f; return m; }

Mat4 mul(const Mat4& a, const Mat4& b) {
    Mat4 r{};
    for (int c = 0; c < 4; ++c)
        for (int rr = 0; rr < 4; ++rr) {
            double s = 0;
            for (int k = 0; k < 4; ++k) s += (double)a[k * 4 + rr] * b[c * 4 + k];
            r[c * 4 + rr] = (float)s;
        }
    return r;
}

Mat4 inverse(const Mat4& mf) {
    double m[16], inv[16];
    for (int i = 0; i < 16; ++i) m[i] = mf[i];
    inv[0] = m[5]*m[10]*m[15] - m[5]*m[11]*m[14] - m[9]*m[6]*m[15] + m[9]*m[7]*m[14] + m[13]*m[6]*m[11] - m[13]*m[7]*m[10];
    inv[4] = -m[4]*m[10]*m[15] + m[4]*m[11]*m[14] + m[8]*m[6]*m[15] - m[8]*m[7]*m[14] - m[12]*m[6]*m[11] + m[12]*m[7]*m[10];
    inv[8] = m[4]*m[9]*m[15] - m[4]*m[11]*m[13] - m[8]*m[5]*m[15] + m[8]*m[7]*m[13] + m[12]*m[5]*m[11] - m[12]*m[7]*m[9];
    inv[12] = -m[4]*m[9]*m[14] + m[4]*m[10]*m[13] + m[8]*m[5]*m[14] - m[8]*m[6]*m[13] - m[12]*m[5]*m[10] + m[12]*m[6]*m[9];
    inv[1] = -m[1]*m[10]*m[15] + m[1]*m[11]*m[14] + m[9]*m[2]*m[15] - m[9]*m[3]*m[14] - m[13]*m[2]*m[11] + m[13]*m[3]*m[10];
    inv[5] = m[0]*m[10]*m[15] - m[0]*m[11]*m[14] - m[8]*m[2]*m[15] + m[8]*m[3]*m[14] + m[12]*m[2]*m[11] - m[12]*m[3]*m[10];
    inv[9] = -m[0]*m[9]*m[15] + m[0]*m[11]*m[13] + m[8]*m[1]*m[15] - m[8]*m[3]*m[13] - m[12]*m[1]*m[11] + m[12]*m[3]*m[9];
    inv[13] = m[0]*m[9]*m[14] - m[0]*m[10]*m[13] - m[8]*m[1]*m[14] + m[8]*m[2]*m[13] + m[12]*m[1]*m[10] - m[12]*m[2]*m[9];
    inv[2] = m[1]*m[6]*m[15] - m[1]*m[7]*m[14] - m[5]*m[2]*m[15] + m[5]*m[3]*m[14] + m[13]*m[2]*m[7] - m[13]*m[3]*m[6];
    inv[6] = -m[0]*m[6]*m[15] + m[0]*m[7]*m[14] + m[4]*m[2]*m[15] - m[4]*m[3]*m[14] - m[12]*m[2]*m[7] + m[12]*m[3]*m[6];
    inv[10] = m[0]*m[5]*m[15] - m[0]*m[7]*m[13] - m[4]*m[1]*m[15] + m[4]*m[3]*m[13] + m[12]*m[1]*m[7] - m[12]*m[3]*m[5];
    inv[14] = -m[0]*m[5]*m[14] + m[0]*m[6]*m[13] + m[4]*m[1]*m[14] - m[4]*m[2]*m[13] - m[12]*m[1]*m[6] + m[12]*m[2]*m[5];
    inv[3] = -m[1]*m[6]*m[11] + m[1]*m[7]*m[10] + m[5]*m[2]*m[11] - m[5]*m[3]*m[10] - m[9]*m[2]*m[7] + m[9]*m[3]*m[6];
    inv[7] = m[0]*m[6]*m[11] - m[0]*m[7]*m[10] - m[4]*m[2]*m[11] + m[4]*m[3]*m[10] + m[8]*m[2]*m[7] - m[8]*m[3]*m[6];
    inv[11] = -m[0]*m[5]*m[11] + m[0]*m[7]*m[9] + m[4]*m[1]*m[11] - m[4]*m[3]*m[9] - m[8]*m[1]*m[7] + m[8]*m[3]*m[5];
    inv[15] = m[0]*m[5]*m[10] - m[0]*m[6]*m[9] - m[4]*m[1]*m[10] + m[4]*m[2]*m[9] + m[8]*m[1]*m[6] - m[8]*m[2]*m[5];
    double det = m[0]*inv[0] + m[1]*inv[4] + m[2]*inv[8] + m[3]*inv[12];
    if (std::fabs(det) < 1e-30) return identity();
    det = 1.0 / det;
    Mat4 r{};
    for (int i = 0; i < 16; ++i) r[i] = (float)(inv[i] * det);
    return r;
}

struct TRS { float t[3]{0, 0, 0}; float r[4]{0, 0, 0, 1}; float s[3]{1, 1, 1}; };

Mat4 from_trs(const TRS& x) {
    double qx = x.r[0], qy = x.r[1], qz = x.r[2], qw = x.r[3];
    double n = std::sqrt(qx*qx + qy*qy + qz*qz + qw*qw);
    if (n > 0) { qx /= n; qy /= n; qz /= n; qw /= n; } else { qx = qy = qz = 0; qw = 1; }
    double r00 = 1 - 2*(qy*qy + qz*qz), r01 = 2*(qx*qy - qz*qw), r02 = 2*(qx*qz + qy*qw);
    double r10 = 2*(qx*qy + qz*qw), r11 = 1 - 2*(qx*qx + qz*qz), r12 = 2*(qy*qz - qx*qw);
    double r20 = 2*(qx*qz - qy*qw), r21 = 2*(qy*qz + qx*qw), r22 = 1 - 2*(qx*qx + qy*qy);
    Mat4 m{};
    m[0] = (float)(r00 * x.s[0]); m[1] = (float)(r10 * x.s[0]); m[2] = (float)(r20 * x.s[0]);
    m[4] = (float)(r01 * x.s[1]); m[5] = (float)(r11 * x.s[1]); m[6] = (float)(r21 * x.s[1]);
    m[8] = (float)(r02 * x.s[2]); m[9] = (float)(r12 * x.s[2]); m[10] = (float)(r22 * x.s[2]);
    m[12] = x.t[0]; m[13] = x.t[1]; m[14] = x.t[2]; m[15] = 1.f;
    return m;
}

void xform_point(const Mat4& m, const double p[3], double o[3]) {
    for (int i = 0; i < 3; ++i) o[i] = m[i] * p[0] + m[4 + i] * p[1] + m[8 + i] * p[2] + m[12 + i];
}

// ---------- model data ----------
struct Channel {
    int joint = 0;
    int path = 0;  // 0 translation, 1 rotation, 2 scale
    int comps = 3;
    bool step = false;
    std::vector<float> times;
    std::vector<float> values;  // comps per key
};
struct Clip {
    std::string name;
    float duration = 0;
    std::vector<Channel> channels;
};
struct Material {
    std::string name;
    float base[4]{1, 1, 1, 1};
    float metallic = 0, roughness = 1;
    std::string uri;
    int texcoord = 0;
    int alphaMode = 0;  // 0 opaque 1 mask 2 blend
    float cutoff = 0.5f;
    bool doubleSided = false, unlit = false;
    float emissive[3]{0, 0, 0};
    bool hasSampler = false;
    int magFilter = 0, minFilter = 0, wrapS = 10497, wrapT = 10497;
};

// Eye vertices (light slot -2): the game draws them in the vehicle's glow colour, unlit. A prop gets glow RGB 0 in the renderer (mesh.vert), so
// they are exported as lit (-1) with the glow colour (green, as update_hero_glow_and_extra_manipulators gives vehicle mode 2) baked into COLOR_0.
constexpr float kEyeGlow[4] = {0.53f, 1.25f, 0.60f, 1.0f};

// One primitive of the posed export: the triangles of one source material, its vertices unique, with the pose-independent attributes.
struct PosedPrim {
    int material = 0;
    std::vector<uint32_t> src;     // source vertex per primitive vertex
    std::vector<float> uv, col, light;
    std::vector<uint32_t> idx;
};

}  // namespace

struct Model::Impl {
    std::vector<int> parent;
    std::vector<TRS> bindTRS;
    std::vector<Mat4> rootBase;  // world of non-joint ancestors
    std::vector<Mat4> ibm, bindWorld;
    float mismatch = 0;
    std::vector<Clip> clips;
    std::vector<Material> mats;

    int nverts = 0, ntris = 0;
    std::vector<float> spos, snrm, suv, scol, slight, swgt;
    std::vector<int> sjnt;
    std::vector<Part> parts;
    std::vector<int> evalOrder;  // parents first
    std::vector<PosedPrim> posed;
};

Model::Model() : d_(new Impl) {}
Model::~Model() { delete d_; }

static bool fail(std::string* e, const std::string& m) { if (e) *e = m; return false; }

namespace {
void build_world(const Model::Impl& d, const std::vector<TRS>& local, std::vector<Mat4>& out) {
    out.assign(local.size(), identity());
    for (int j : d.evalOrder) {
        Mat4 l = from_trs(local[j]);
        out[j] = d.parent[j] >= 0 ? mul(out[d.parent[j]], l) : mul(d.rootBase[j], l);
    }
}
}  // namespace

bool Model::load(const std::string& path, std::string* error) {
    Impl& d = *d_;
    d = Impl();
    cgltf_options opt{};
    cgltf_data* g = nullptr;
    if (cgltf_parse_file(&opt, path.c_str(), &g) != cgltf_result_success) return fail(error, "cgltf_parse_file failed: " + path);
    struct Guard { cgltf_data* g; ~Guard() { cgltf_free(g); } } guard{g};
    if (cgltf_load_buffers(&opt, g, path.c_str()) != cgltf_result_success) return fail(error, "cgltf_load_buffers failed");
    if (g->skins_count < 1) return fail(error, "no skin");
    const cgltf_skin* skin = &g->skins[0];
    const int nj = (int)skin->joints_count;
    if (!skin->inverse_bind_matrices) return fail(error, "skin has no inverseBindMatrices");

    // joints / hierarchy / bind TRS
    std::unordered_map<const cgltf_node*, int> jmap;
    for (int j = 0; j < nj; ++j) jmap[skin->joints[j]] = j;
    d.parent.assign(nj, -1);
    d.bindTRS.assign(nj, TRS());
    d.rootBase.assign(nj, identity());
    for (int j = 0; j < nj; ++j) {
        const cgltf_node* n = skin->joints[j];
        if (n->has_matrix) return fail(error, "joint node with matrix transform unsupported");
        TRS& t = d.bindTRS[j];
        if (n->has_translation) std::memcpy(t.t, n->translation, sizeof t.t);
        if (n->has_rotation) std::memcpy(t.r, n->rotation, sizeof t.r);
        if (n->has_scale) std::memcpy(t.s, n->scale, sizeof t.s);
        const cgltf_node* p = n->parent;
        while (p && !jmap.count(p)) p = p->parent;
        if (p) d.parent[j] = jmap[p];
        else if (n->parent) { Mat4 w; cgltf_node_transform_world(n->parent, w.data()); d.rootBase[j] = w; }
    }
    // evaluation order (parents first); detect cycles
    {
        std::vector<char> done(nj, 0);
        for (int j = 0; j < nj; ++j) {
            std::vector<int> chain;
            int c = j;
            while (c >= 0 && !done[c]) {
                chain.push_back(c);
                c = d.parent[c];
                if ((int)chain.size() > nj) return fail(error, "joint cycle");
            }
            for (auto it = chain.rbegin(); it != chain.rend(); ++it) { done[*it] = 1; d.evalOrder.push_back(*it); }
        }
    }
    // inverse bind matrices; bindWorld = inverse(IBM)
    d.ibm.resize(nj);
    d.bindWorld.resize(nj);
    {
        std::vector<float> buf((size_t)nj * 16);
        if (cgltf_accessor_unpack_floats(skin->inverse_bind_matrices, buf.data(), buf.size()) != buf.size()) return fail(error, "bad inverseBindMatrices");
        for (int j = 0; j < nj; ++j) {
            std::memcpy(d.ibm[j].data(), &buf[(size_t)j * 16], 64);
            d.bindWorld[j] = inverse(d.ibm[j]);
        }
    }
    {
        std::vector<Mat4> w;
        evaluate_bind(w);
        float mx = 0;
        for (int j = 0; j < nj; ++j) for (int k = 0; k < 16; ++k) mx = std::max(mx, std::fabs(w[j][k] - d.bindWorld[j][k]));
        d.mismatch = mx;
    }

    // materials
    for (size_t i = 0; i < g->materials_count; ++i) {
        const cgltf_material& s = g->materials[i];
        Material m;
        if (s.name) m.name = s.name;
        if (s.has_pbr_metallic_roughness) {
            const auto& p = s.pbr_metallic_roughness;
            std::memcpy(m.base, p.base_color_factor, sizeof m.base);
            m.metallic = p.metallic_factor; m.roughness = p.roughness_factor;
            const cgltf_texture* tx = p.base_color_texture.texture;
            if (tx && tx->image && tx->image->uri) {
                m.uri = tx->image->uri;
                m.texcoord = p.base_color_texture.texcoord;
                if (tx->sampler) {
                    m.hasSampler = true;
                    m.magFilter = tx->sampler->mag_filter; m.minFilter = tx->sampler->min_filter;
                    m.wrapS = tx->sampler->wrap_s; m.wrapT = tx->sampler->wrap_t;
                }
            }
        }
        m.alphaMode = s.alpha_mode == cgltf_alpha_mode_mask ? 1 : s.alpha_mode == cgltf_alpha_mode_blend ? 2 : 0;
        m.cutoff = s.alpha_cutoff; m.doubleSided = s.double_sided; m.unlit = s.unlit;
        std::memcpy(m.emissive, s.emissive_factor, sizeof m.emissive);
        d.mats.push_back(m);
    }

    // the skinned mesh nodes: every node that has this skin and a mesh. moby_10.glb has two (its body, and moby_10_metal, the chrome
    // packets); reading only the first one dropped the chrome parts. Giant Clank's model has one, so its output is unchanged.
    std::vector<const cgltf_mesh*> meshes;
    for (size_t i = 0; i < g->nodes_count; ++i) {
        const cgltf_node* mnode = &g->nodes[i];
        if (mnode->skin != skin || !mnode->mesh) continue;
        // Skinned vertices ignore the mesh node transform in glTF; we require identity anyway so source == world.
        Mat4 mw; cgltf_node_transform_world(mnode, mw.data());
        Mat4 id = identity();
        for (int k = 0; k < 16; ++k) if (std::fabs(mw[k] - id[k]) > 1e-6f) return fail(error, "mesh node is not identity; unsupported");
        meshes.push_back(mnode->mesh);
    }
    if (meshes.empty()) return fail(error, "no skinned mesh node");

    // flatten vertices + triangles
    struct Tri { int mat; uint32_t v[3]; };
    std::vector<Tri> tris;
    for (const cgltf_mesh* mesh : meshes)
    for (size_t pi = 0; pi < mesh->primitives_count; ++pi) {
        const cgltf_primitive& pr = mesh->primitives[pi];
        if (pr.type != cgltf_primitive_type_triangles) continue;
        const cgltf_accessor *aP = nullptr, *aN = nullptr, *aT = nullptr, *aC = nullptr, *aL = nullptr, *aJ = nullptr, *aW = nullptr;
        for (size_t a = 0; a < pr.attributes_count; ++a) {
            const cgltf_attribute& at = pr.attributes[a];
            if (at.type == cgltf_attribute_type_position) aP = at.data;
            else if (at.type == cgltf_attribute_type_normal) aN = at.data;
            else if (at.type == cgltf_attribute_type_texcoord && at.index == 0) aT = at.data;
            else if (at.type == cgltf_attribute_type_color && at.index == 0) aC = at.data;
            else if (at.type == cgltf_attribute_type_joints && at.index == 0) aJ = at.data;
            else if (at.type == cgltf_attribute_type_weights && at.index == 0) aW = at.data;
            else if (at.name && std::strcmp(at.name, "_LIGHT_SLOT") == 0) aL = at.data;
        }
        if (!aP || !aJ || !aW) return fail(error, "primitive lacks POSITION/JOINTS_0/WEIGHTS_0");
        const uint32_t base = (uint32_t)d.nverts, n = (uint32_t)aP->count;
        const float z3[3] = {0, 0, 1}, z2[2] = {0, 0}, c4[4] = {1, 1, 1, 1}, z1[1] = {0};
        for (uint32_t v = 0; v < n; ++v) {
            auto rd = [&](const cgltf_accessor* a, float* o, int c, const float* def) {
                float f[4] = {0, 0, 0, 0};
                if (a && cgltf_accessor_read_float(a, v, f, 4)) for (int i = 0; i < c; ++i) o[i] = f[i];
                else for (int i = 0; i < c; ++i) o[i] = def[i];
            };
            float p[3], nn[3], uv[2], c[4], l[1], w[4];
            rd(aP, p, 3, z2); rd(aN, nn, 3, z3); rd(aT, uv, 2, z2); rd(aC, c, 4, c4); rd(aL, l, 1, z1); rd(aW, w, 4, z1);
            cgltf_uint jj[4] = {0, 0, 0, 0};
            cgltf_accessor_read_uint(aJ, v, jj, 4);
            d.spos.insert(d.spos.end(), p, p + 3); d.snrm.insert(d.snrm.end(), nn, nn + 3);
            d.suv.insert(d.suv.end(), uv, uv + 2); d.scol.insert(d.scol.end(), c, c + 4);
            d.slight.push_back(l[0]); d.swgt.insert(d.swgt.end(), w, w + 4);
            for (int i = 0; i < 4; ++i) d.sjnt.push_back((int)std::min<cgltf_uint>(jj[i], (cgltf_uint)(nj - 1)));
        }
        d.nverts += (int)n;
        size_t ic = pr.indices ? pr.indices->count : n;
        int mi = pr.material ? (int)(pr.material - g->materials) : -1;
        if (mi < 0) { mi = (int)d.mats.size(); d.mats.push_back(Material()); }
        for (size_t i = 0; i + 2 < ic; i += 3) {
            Tri t; t.mat = mi;
            for (int k = 0; k < 3; ++k) t.v[k] = base + (uint32_t)(pr.indices ? cgltf_accessor_read_index(pr.indices, i + k) : i + k);
            tris.push_back(t);
        }
    }
    d.ntris = (int)tris.size();

    // the posed export's primitives: per source material, unique vertices (exactly the attribute values write_parts gives a part vertex)
    {
        std::map<int, PosedPrim> pm;
        std::map<int, std::unordered_map<uint32_t, uint32_t>> at;
        for (const Tri& t : tris) {
            PosedPrim& pp = pm[t.mat];
            pp.material = t.mat;
            auto& rm = at[t.mat];
            for (int k = 0; k < 3; ++k) {
                const uint32_t sv = t.v[k];
                auto it = rm.find(sv);
                if (it == rm.end()) {
                    it = rm.emplace(sv, (uint32_t)pp.src.size()).first;
                    pp.src.push_back(sv);
                    pp.uv.push_back(d.suv[sv * 2]); pp.uv.push_back(d.suv[sv * 2 + 1]);
                    const bool eye = d.slight[sv] < -1.5f;
                    for (int i = 0; i < 4; ++i) pp.col.push_back(eye ? d.scol[sv * 4 + i] * kEyeGlow[i] : d.scol[sv * 4 + i]);
                    pp.light.push_back(eye ? -1.0f : d.slight[sv]);
                }
                pp.idx.push_back(it->second);
            }
        }
        for (auto& kv : pm) d.posed.push_back(std::move(kv.second));
    }

    // dominant joint per vertex (largest weight)
    std::vector<int> dom(d.nverts);
    for (int v = 0; v < d.nverts; ++v) {
        int best = 0; float bw = -1;
        for (int k = 0; k < 4; ++k) if (d.swgt[(size_t)v * 4 + k] > bw) { bw = d.swgt[(size_t)v * 4 + k]; best = k; }
        dom[v] = d.sjnt[(size_t)v * 4 + best];
    }
    // split: majority of the 3 vertices' dominant joints, ties -> first vertex's joint
    std::map<int, Part> pmap;
    std::map<std::pair<int, int>, std::unordered_map<uint32_t, uint32_t>> remap;  // (joint,mat): src -> local
    for (const Tri& t : tris) {
        int a = dom[t.v[0]], b = dom[t.v[1]], c = dom[t.v[2]];
        int j = (b == c && b != a) ? b : a;
        const bool glow = false;   // (the eye triangles, light slot -2, were tried as a part of their own: the renderer draws them black; the mod lights the eyes with glow spheres instead)
        Part& part = pmap[glow ? j + 1000 : j];
        part.joint = j;
        part.glow = glow;
        PartPrim* pp = nullptr;
        for (auto& x : part.prims) if (x.material == t.mat) { pp = &x; break; }
        if (!pp) { part.prims.emplace_back(); pp = &part.prims.back(); pp->material = t.mat; }
        auto& rm = remap[{glow ? j + 1000 : j, t.mat}];
        const Mat4& inv = d.ibm[j];  // inverse(bindWorld[j]) is the inverse bind matrix itself
        for (int k = 0; k < 3; ++k) {
            uint32_t sv = t.v[k];
            auto it = rm.find(sv);
            if (it == rm.end()) {
                uint32_t li = (uint32_t)pp->src.size();
                it = rm.emplace(sv, li).first;
                double p[3] = {d.spos[sv * 3], d.spos[sv * 3 + 1], d.spos[sv * 3 + 2]}, o[3];
                xform_point(inv, p, o);
                for (int i = 0; i < 3; ++i) pp->pos.push_back((float)o[i]);
                double nn[3];
                for (int i = 0; i < 3; ++i)
                    nn[i] = inv[i] * (double)d.snrm[sv * 3] + inv[4 + i] * d.snrm[sv * 3 + 1] + inv[8 + i] * d.snrm[sv * 3 + 2];
                double len = std::sqrt(nn[0]*nn[0] + nn[1]*nn[1] + nn[2]*nn[2]);
                if (len > 1e-12) for (double& x : nn) x /= len; else { nn[0] = nn[1] = 0; nn[2] = 1; }
                for (int i = 0; i < 3; ++i) pp->nrm.push_back((float)nn[i]);
                pp->uv.push_back(d.suv[sv * 2]); pp->uv.push_back(d.suv[sv * 2 + 1]);
                // Eye vertices (light slot -2): the game draws them in the vehicle's glow colour, unlit. A prop gets glow RGB 0 in the
                // renderer (mesh.vert), so they are exported as lit (-1) with the glow colour (green, as update_hero_glow_and_extra_manipulators
                // gives vehicle mode 2) baked into COLOR_0.
                const bool eye = d.slight[sv] < -1.5f;
                for (int i = 0; i < 4; ++i) pp->col.push_back(eye ? d.scol[sv * 4 + i] * kEyeGlow[i] : d.scol[sv * 4 + i]);
                pp->light.push_back(eye || glow ? -1.0f : d.slight[sv]);
                pp->src.push_back(sv);
            }
            pp->idx.push_back(it->second);
        }
    }
    for (auto& kv : pmap) {
        std::sort(kv.second.prims.begin(), kv.second.prims.end(), [](const PartPrim& a, const PartPrim& b) { return a.material < b.material; });
        d.parts.push_back(std::move(kv.second));
    }

    // animations
    for (size_t ai = 0; ai < g->animations_count; ++ai) {
        const cgltf_animation& an = g->animations[ai];
        Clip clip;
        if (an.name) clip.name = an.name;
        for (size_t ci = 0; ci < an.channels_count; ++ci) {
            const cgltf_animation_channel& ch = an.channels[ci];
            auto jit = jmap.find(ch.target_node);
            if (jit == jmap.end()) continue;
            int path = ch.target_path == cgltf_animation_path_type_translation ? 0 : ch.target_path == cgltf_animation_path_type_rotation ? 1
                     : ch.target_path == cgltf_animation_path_type_scale ? 2 : -1;
            if (path < 0) continue;
            Channel c;
            c.joint = jit->second; c.path = path; c.comps = path == 1 ? 4 : 3;
            c.step = ch.sampler->interpolation == cgltf_interpolation_type_step;
            const bool cubic = ch.sampler->interpolation == cgltf_interpolation_type_cubic_spline;
            size_t n = ch.sampler->input->count;
            c.times.resize(n);
            cgltf_accessor_unpack_floats(ch.sampler->input, c.times.data(), n);
            std::vector<float> raw(ch.sampler->output->count * c.comps);
            cgltf_accessor_unpack_floats(ch.sampler->output, raw.data(), raw.size());
            c.values.resize(n * c.comps);
            for (size_t k = 0; k < n; ++k)
                for (int i = 0; i < c.comps; ++i)  // cubic spline: keep only the key value, drop tangents
                    c.values[k * c.comps + i] = cubic ? raw[(k * 3 + 1) * c.comps + i] : raw[k * c.comps + i];
            if (n) clip.duration = std::max(clip.duration, c.times.back());
            clip.channels.push_back(std::move(c));
        }
        d.clips.push_back(std::move(clip));
    }
    return true;
}

int Model::joint_count() const { return (int)d_->parent.size(); }
int Model::clip_count() const { return (int)d_->clips.size(); }
const std::string& Model::clip_name(int c) const { return d_->clips[c].name; }
float Model::clip_duration(int c) const { return d_->clips[c].duration; }
const std::vector<Part>& Model::parts() const { return d_->parts; }
int Model::source_triangle_count() const { return d_->ntris; }
int Model::source_vertex_count() const { return d_->nverts; }
void Model::source_position(int v, float o[3]) const { for (int i = 0; i < 3; ++i) o[i] = d_->spos[(size_t)v * 3 + i]; }
void Model::source_normal(int v, float o[3]) const { for (int i = 0; i < 3; ++i) o[i] = d_->snrm[(size_t)v * 3 + i]; }
void Model::source_joints(int v, int o[4]) const { for (int i = 0; i < 4; ++i) o[i] = d_->sjnt[(size_t)v * 4 + i]; }
void Model::source_weights(int v, float o[4]) const { for (int i = 0; i < 4; ++i) o[i] = d_->swgt[(size_t)v * 4 + i]; }
const Mat4& Model::inverse_bind(int j) const { return d_->ibm[j]; }
const Mat4& Model::bind_world(int j) const { return d_->bindWorld[j]; }
float Model::bind_mismatch() const { return d_->mismatch; }
int Model::parent(int j) const { return d_->parent[j]; }

// ---------- evaluation ----------
namespace {
void blend_rotation(const float* a, const float* b, float weight, float* out) {
    double q0[4], q1[4], dot = 0;
    for (int i = 0; i < 4; ++i) { q0[i] = a[i]; q1[i] = b[i]; dot += q0[i] * q1[i]; }
    if (dot < 0) { for (double& x : q1) x = -x; dot = -dot; }
    double s0, s1;
    if (dot > 0.9995) { s0 = 1 - weight; s1 = weight; }
    else {
        double th = std::acos(std::min(1.0, dot)), sn = std::sin(th);
        s0 = std::sin((1 - weight) * th) / sn; s1 = std::sin(weight * th) / sn;
    }
    double q[4], len = 0;
    for (int i = 0; i < 4; ++i) { q[i] = s0 * q0[i] + s1 * q1[i]; len += q[i] * q[i]; }
    len = std::sqrt(len);
    for (int i = 0; i < 4; ++i) out[i] = (float)(len > 0 ? q[i] / len : (i == 3 ? 1.0 : 0.0));
}

void sample(const Channel& c, float t, float out[4]) {
    const size_t n = c.times.size();
    const int k = c.comps;
    if (n == 0) return;
    if (n == 1 || t <= c.times[0]) { for (int i = 0; i < k; ++i) out[i] = c.values[i]; return; }
    if (t >= c.times[n - 1]) { for (int i = 0; i < k; ++i) out[i] = c.values[(n - 1) * k + i]; return; }
    size_t hi = std::upper_bound(c.times.begin(), c.times.end(), t) - c.times.begin();
    size_t lo = hi - 1;
    const float* a = &c.values[lo * k];
    const float* b = &c.values[hi * k];
    if (c.step) { for (int i = 0; i < k; ++i) out[i] = a[i]; return; }
    float span = c.times[hi] - c.times[lo];
    float u = span > 0 ? (t - c.times[lo]) / span : 0.f;
    if (c.path != 1) { for (int i = 0; i < k; ++i) out[i] = a[i] + (b[i] - a[i]) * u; return; }
    blend_rotation(a, b, u, out);
}

std::vector<TRS> sample_pose(const Model::Impl& d, int clip, float time) {
    std::vector<TRS> local = d.bindTRS;
    if (clip < 0 || clip >= (int)d.clips.size()) return local;
    const Clip& cl = d.clips[clip];
    float t = 0;
    if (cl.duration > 0) { t = std::fmod(time, cl.duration); if (t < 0) t += cl.duration; }
    for (const Channel& c : cl.channels) {
        float v[4] = {0, 0, 0, 1};
        sample(c, t, v);
        TRS& l = local[c.joint];
        if (c.path == 0) std::memcpy(l.t, v, 12);
        else if (c.path == 1) std::memcpy(l.r, v, 16);
        else std::memcpy(l.s, v, 12);
    }
    return local;
}
}  // namespace

void Model::evaluate_bind(std::vector<Mat4>& out) const { build_world(*d_, d_->bindTRS, out); }

void Model::evaluate(int clip, float time, std::vector<Mat4>& out) const {
    build_world(*d_, sample_pose(*d_, clip, time), out);
}

void Model::evaluate_blend(int from_clip, float from_time, int to_clip, float to_time,
                           float weight, std::vector<Mat4>& out) const {
    auto from = sample_pose(*d_, from_clip, from_time);
    const auto to = sample_pose(*d_, to_clip, to_time);
    for (std::size_t i = 0; i < from.size(); ++i) {
        for (int axis = 0; axis < 3; ++axis) {
            from[i].t[axis] += (to[i].t[axis] - from[i].t[axis]) * weight;
            from[i].s[axis] += (to[i].s[axis] - from[i].s[axis]) * weight;
        }
        blend_rotation(from[i].r, to[i].r, weight, from[i].r);
    }
    build_world(*d_, from, out);
}

// ---------- GLB writer ----------
namespace {
std::string jstr(const std::string& s) {
    std::string o = "\"";
    for (unsigned char c : s) {
        if (c == '"' || c == '\\') { o += '\\'; o += (char)c; }
        else if (c < 0x20) { char b[8]; std::snprintf(b, sizeof b, "\\u%04x", c); o += b; }
        else o += (char)c;
    }
    return o + "\"";
}
std::string jnum(double v) { char b[40]; std::snprintf(b, sizeof b, "%.9g", v); return b; }

// The binary buffers of one glb: buffer 0 is the glb's BIN chunk, buffer 1 (optional) an external file.
struct Bin {
    std::vector<unsigned char> data[2];
    std::string views, accessors;
    int nviews = 0, naccs = 0;
    int add(const void* p, size_t bytes, int target, int compType, size_t count, const char* type, const std::string& minmax, int buf = 0) {
        std::vector<unsigned char>& dv = data[buf];
        while (dv.size() % 4) dv.push_back(0);
        size_t off = dv.size();
        dv.insert(dv.end(), (const unsigned char*)p, (const unsigned char*)p + bytes);
        if (nviews) views += ",";
        views += "{\"buffer\":" + std::to_string(buf) + ",\"byteOffset\":" + std::to_string(off) + ",\"byteLength\":" + std::to_string(bytes) + (target ? ",\"target\":" + std::to_string(target) : std::string()) + "}";
        if (naccs) accessors += ",";
        accessors += "{\"bufferView\":" + std::to_string(nviews) + ",\"componentType\":" + std::to_string(compType) + ",\"count\":" + std::to_string(count) +
                     ",\"type\":\"" + type + "\"" + minmax + "}";
        ++nviews;
        return naccs++;
    }
};
void put32(std::vector<unsigned char>& o, uint32_t v) { for (int i = 0; i < 4; ++i) o.push_back((unsigned char)(v >> (8 * i))); }

// The materials, textures, images and samplers arrays of a glb, one material per primitive.
struct MatJson {
    std::string materials, textures, images, samplers;
    bool anyUnlit = false;
    int tcount = 0, scount = 0;
    void add(const Material& m, bool glow, size_t pi) {
        std::string mat = "{\"name\":" + jstr(m.name) + ",\"pbrMetallicRoughness\":{\"baseColorFactor\":[" + jnum(m.base[0]) + "," + jnum(m.base[1]) + "," +
                          jnum(m.base[2]) + "," + jnum(m.base[3]) + "],\"metallicFactor\":" + jnum(m.metallic) + ",\"roughnessFactor\":" + jnum(m.roughness);
        if (!m.uri.empty() && !glow) {   // a glow part is white: the mod tints and adds it
            mat += ",\"baseColorTexture\":{\"index\":" + std::to_string(tcount) + ",\"texCoord\":" + std::to_string(m.texcoord) + "}";
            if (tcount) { images += ","; textures += ","; }
            images += "{\"uri\":" + jstr(m.uri) + "}";
            textures += "{\"source\":" + std::to_string(tcount);
            if (m.hasSampler) {
                if (scount) samplers += ",";
                samplers += "{";
                bool first = true;
                auto kv = [&](const char* k, int v) {
                    if (!v) return;
                    if (!first) samplers += ",";
                    samplers += std::string("\"") + k + "\":" + std::to_string(v);
                    first = false;
                };
                kv("magFilter", m.magFilter); kv("minFilter", m.minFilter); kv("wrapS", m.wrapS); kv("wrapT", m.wrapT);
                samplers += "}";
                textures += ",\"sampler\":" + std::to_string(scount++);
            }
            textures += "}";
            ++tcount;
        }
        mat += "}";
        if (m.alphaMode == 1) mat += ",\"alphaMode\":\"MASK\",\"alphaCutoff\":" + jnum(m.cutoff);
        else if (m.alphaMode == 2) mat += ",\"alphaMode\":\"BLEND\"";
        if (m.doubleSided) mat += ",\"doubleSided\":true";
        if (m.emissive[0] || m.emissive[1] || m.emissive[2])
            mat += ",\"emissiveFactor\":[" + jnum(m.emissive[0]) + "," + jnum(m.emissive[1]) + "," + jnum(m.emissive[2]) + "]";
        if (m.unlit) { mat += ",\"extensions\":{\"KHR_materials_unlit\":{}}"; anyUnlit = true; }
        mat += "}";
        if (pi) materials += ",";
        materials += mat;
    }
};

// Assembles the glb file bytes. buf1_uri empty: no second buffer.
// The skin of a skinned glb: the joint nodes (their JSON objects, after the mesh node), the scene's extra root nodes, and the "skins" array content.
struct SkinJson { std::string joint_nodes, scene_roots, skins; };

std::vector<unsigned char> glb_bytes(const std::string& nodeName, const std::string& prims, MatJson& mj, Bin& bin, const std::string& buf1_uri,
                                     const SkinJson* sk = nullptr) {
    std::string json = "{\"asset\":{\"version\":\"2.0\",\"generator\":\"gc_model\"}";
    if (mj.anyUnlit) json += ",\"extensionsUsed\":[\"KHR_materials_unlit\"]";
    if (sk) json += ",\"scene\":0,\"scenes\":[{\"nodes\":[0" + sk->scene_roots + "]}],\"nodes\":[{\"name\":" + jstr(nodeName) + ",\"mesh\":0,\"skin\":0}" + sk->joint_nodes + "],\"skins\":[" + sk->skins + "]";
    else json += ",\"scene\":0,\"scenes\":[{\"nodes\":[0]}],\"nodes\":[{\"name\":" + jstr(nodeName) + ",\"mesh\":0}]";
    json += ",\"meshes\":[{\"name\":" + jstr(nodeName) + ",\"primitives\":[" + prims + "]}]";
    json += ",\"materials\":[" + mj.materials + "]";
    if (!mj.textures.empty()) json += ",\"textures\":[" + mj.textures + "],\"images\":[" + mj.images + "]";
    if (!mj.samplers.empty()) json += ",\"samplers\":[" + mj.samplers + "]";
    while (bin.data[0].size() % 4) bin.data[0].push_back(0);
    while (bin.data[1].size() % 4) bin.data[1].push_back(0);
    json += ",\"accessors\":[" + bin.accessors + "],\"bufferViews\":[" + bin.views + "],\"buffers\":[{\"byteLength\":" + std::to_string(bin.data[0].size()) + "}";
    if (!buf1_uri.empty()) json += ",{\"uri\":" + jstr(buf1_uri) + ",\"byteLength\":" + std::to_string(bin.data[1].size()) + "}";
    json += "]}";
    while (json.size() % 4) json += ' ';
    std::vector<unsigned char> out;
    out.reserve(12 + 8 + json.size() + 8 + bin.data[0].size());
    put32(out, 0x46546C67); put32(out, 2); put32(out, 12 + 8 + (uint32_t)json.size() + 8 + (uint32_t)bin.data[0].size());
    put32(out, (uint32_t)json.size()); put32(out, 0x4E4F534A);
    out.insert(out.end(), json.begin(), json.end());
    put32(out, (uint32_t)bin.data[0].size()); put32(out, 0x004E4942);
    out.insert(out.end(), bin.data[0].begin(), bin.data[0].end());
    return out;
}

bool write_file(const std::filesystem::path& p, const void* data, size_t n, std::string* error) {
    std::ofstream f(p, std::ios::binary);
    f.write((const char*)data, (std::streamsize)n);
    f.flush();
    if (!f) {
        if (error) *error = "cannot write " + p.string();
        return false;
    }
    return true;
}
}  // namespace

std::vector<int> Model::write_parts(const std::string& out_dir, std::string* error) const { return write_parts(d_->parts, out_dir, error); }

std::vector<int> Model::write_parts(const std::vector<Part>& parts, const std::string& out_dir, std::string* error) const {
    const Impl& d = *d_;
    std::vector<int> done;
    std::error_code ec;
    std::filesystem::create_directories(std::filesystem::u8path(out_dir), ec);
    for (const Part& part : parts) {
        Bin bin;
        MatJson mj;
        std::string prims;
        for (size_t pi = 0; pi < part.prims.size(); ++pi) {
            const PartPrim& pp = part.prims[pi];
            const Material& m = d.mats[pp.material];
            const size_t n = pp.src.size();
            float mn[3] = {1e30f, 1e30f, 1e30f}, mx[3] = {-1e30f, -1e30f, -1e30f};
            for (size_t v = 0; v < n; ++v)
                for (int i = 0; i < 3; ++i) { mn[i] = std::min(mn[i], pp.pos[v * 3 + i]); mx[i] = std::max(mx[i], pp.pos[v * 3 + i]); }
            std::string mm = ",\"min\":[" + jnum(mn[0]) + "," + jnum(mn[1]) + "," + jnum(mn[2]) + "],\"max\":[" + jnum(mx[0]) + "," + jnum(mx[1]) + "," + jnum(mx[2]) + "]";
            int aP = bin.add(pp.pos.data(), n * 12, 34962, 5126, n, "VEC3", mm);
            int aN = bin.add(pp.nrm.data(), n * 12, 34962, 5126, n, "VEC3", "");
            int aT = bin.add(pp.uv.data(), n * 8, 34962, 5126, n, "VEC2", "");
            int aC = bin.add(pp.col.data(), n * 16, 34962, 5126, n, "VEC4", "");
            int aL = bin.add(pp.light.data(), n * 4, 34962, 5126, n, "SCALAR", "");
            int aI;
            if (n < 65536) {
                std::vector<uint16_t> ix(pp.idx.begin(), pp.idx.end());
                aI = bin.add(ix.data(), ix.size() * 2, 34963, 5123, ix.size(), "SCALAR", "");
            } else {
                aI = bin.add(pp.idx.data(), pp.idx.size() * 4, 34963, 5125, pp.idx.size(), "SCALAR", "");
            }
            if (pi) prims += ",";
            prims += "{\"attributes\":{\"POSITION\":" + std::to_string(aP) + ",\"NORMAL\":" + std::to_string(aN) + ",\"TEXCOORD_0\":" + std::to_string(aT) +
                     ",\"COLOR_0\":" + std::to_string(aC) + ",\"_LIGHT_SLOT\":" + std::to_string(aL) + "},\"indices\":" + std::to_string(aI) +
                     ",\"material\":" + std::to_string(pi) + ",\"mode\":4}";
            mj.add(m, part.glow, pi);
        }
        char nodeName[32];
        std::snprintf(nodeName, sizeof nodeName, "part_%d", part.joint);
        const std::vector<unsigned char> out = glb_bytes(nodeName, prims, mj, bin, "");

        char fn[64];
        std::snprintf(fn, sizeof fn, part.glow ? "glow_%03d.glb" : "part_%03d.glb", part.joint);
        std::filesystem::path p = std::filesystem::u8path(out_dir) / fn;
        if (!write_file(p, out.data(), out.size(), error)) return done;
        done.push_back(part.glow ? part.joint + 1000 : part.joint);
    }
    return done;
}

// ---------- exact skinning and the posed export ----------
bool Model::skin(const std::vector<Mat4>& jw, std::vector<float>& pos, std::vector<float>& nrm) const {
    const Impl& d = *d_;
    const int nj = (int)d.parent.size();
    if ((int)jw.size() < nj) return false;
    // per joint: S = jw * ibm, in double
    std::vector<std::array<double, 16>> S(nj);
    for (int j = 0; j < nj; ++j)
        for (int c = 0; c < 4; ++c)
            for (int r = 0; r < 4; ++r) {
                double s = 0;
                for (int k = 0; k < 4; ++k) s += (double)jw[j][k * 4 + r] * d.ibm[j][c * 4 + k];
                S[j][c * 4 + r] = s;
            }
    pos.assign((size_t)d.nverts * 3, 0.f);
    nrm.assign((size_t)d.nverts * 3, 0.f);
    for (int v = 0; v < d.nverts; ++v) {
        double p[3] = {d.spos[(size_t)v * 3], d.spos[(size_t)v * 3 + 1], d.spos[(size_t)v * 3 + 2]};
        double n[3] = {d.snrm[(size_t)v * 3], d.snrm[(size_t)v * 3 + 1], d.snrm[(size_t)v * 3 + 2]};
        double ap[3] = {0, 0, 0}, an[3] = {0, 0, 0};
        for (int k = 0; k < 4; ++k) {
            const double w = d.swgt[(size_t)v * 4 + k];
            if (w <= 0) continue;
            const auto& m = S[d.sjnt[(size_t)v * 4 + k]];
            for (int i = 0; i < 3; ++i) {
                ap[i] += w * (m[i] * p[0] + m[4 + i] * p[1] + m[8 + i] * p[2] + m[12 + i]);
                an[i] += w * (m[i] * n[0] + m[4 + i] * n[1] + m[8 + i] * n[2]);
            }
        }
        const double len = std::sqrt(an[0] * an[0] + an[1] * an[1] + an[2] * an[2]);
        if (len > 1e-12) for (double& x : an) x /= len; else { an[0] = an[1] = 0; an[2] = 1; }
        for (int i = 0; i < 3; ++i) { pos[(size_t)v * 3 + i] = (float)ap[i]; nrm[(size_t)v * 3 + i] = (float)an[i]; }
    }
    return true;
}

std::vector<std::string> Model::texture_uris() const {
    std::vector<std::string> o;
    for (const Material& m : d_->mats) if (!m.uri.empty() && std::find(o.begin(), o.end(), m.uri) == o.end()) o.push_back(m.uri);
    return o;
}

uint64_t Model::fingerprint(const std::vector<float>& pos, const std::vector<float>& nrm) {
    uint64_t h = 1469598103934665603ull;
    auto mix = [&](const std::vector<float>& a) {
        for (float f : a) {
            uint32_t u;
            std::memcpy(&u, &f, 4);
            h = (h ^ u) * 1099511628211ull;
            h ^= h >> 29;
        }
    };
    mix(pos); mix(nrm);
    return h;
}

namespace {
// The posed glb of `d`: the pose-independent attributes go to buffer 1 (external) when `external`, else to buffer 0.
void build_posed(const Model::Impl& d, const std::vector<float>& pos, const std::vector<float>& nrm, bool external, Bin& bin, MatJson& mj, std::string& prims) {
    const int sbuf = external ? 1 : 0;
    std::vector<float> pp3, pn3;
    for (size_t pi = 0; pi < d.posed.size(); ++pi) {
        const PosedPrim& pp = d.posed[pi];
        const size_t n = pp.src.size();
        pp3.resize(n * 3); pn3.resize(n * 3);
        float mn[3] = {1e30f, 1e30f, 1e30f}, mx[3] = {-1e30f, -1e30f, -1e30f};
        for (size_t v = 0; v < n; ++v) {
            const size_t sv = pp.src[v];
            for (int i = 0; i < 3; ++i) {
                const float x = pos.empty() ? 0.f : pos[sv * 3 + i];
                pp3[v * 3 + i] = x;
                pn3[v * 3 + i] = nrm.empty() ? 0.f : nrm[sv * 3 + i];
                mn[i] = std::min(mn[i], x); mx[i] = std::max(mx[i], x);
            }
        }
        std::string mm = ",\"min\":[" + jnum(mn[0]) + "," + jnum(mn[1]) + "," + jnum(mn[2]) + "],\"max\":[" + jnum(mx[0]) + "," + jnum(mx[1]) + "," + jnum(mx[2]) + "]";
        const int aP = bin.add(pp3.data(), n * 12, 34962, 5126, n, "VEC3", mm, 0);
        const int aN = bin.add(pn3.data(), n * 12, 34962, 5126, n, "VEC3", "", 0);
        const int aT = bin.add(pp.uv.data(), n * 8, 34962, 5126, n, "VEC2", "", sbuf);
        const int aC = bin.add(pp.col.data(), n * 16, 34962, 5126, n, "VEC4", "", sbuf);
        const int aL = bin.add(pp.light.data(), n * 4, 34962, 5126, n, "SCALAR", "", sbuf);
        int aI;
        if (n < 65536) {
            std::vector<uint16_t> ix(pp.idx.begin(), pp.idx.end());
            aI = bin.add(ix.data(), ix.size() * 2, 34963, 5123, ix.size(), "SCALAR", "", sbuf);
        } else {
            aI = bin.add(pp.idx.data(), pp.idx.size() * 4, 34963, 5125, pp.idx.size(), "SCALAR", "", sbuf);
        }
        if (pi) prims += ",";
        prims += "{\"attributes\":{\"POSITION\":" + std::to_string(aP) + ",\"NORMAL\":" + std::to_string(aN) + ",\"TEXCOORD_0\":" + std::to_string(aT) +
                 ",\"COLOR_0\":" + std::to_string(aC) + ",\"_LIGHT_SLOT\":" + std::to_string(aL) + "},\"indices\":" + std::to_string(aI) +
                 ",\"material\":" + std::to_string(pi) + ",\"mode\":4}";
        mj.add(d.mats[pp.material], false, pi);
    }
}
}  // namespace

bool Model::write_posed(const std::string& glb_path, const std::vector<float>& pos, const std::vector<float>& nrm, const std::string& static_uri,
                        std::string* error) const {
    const Impl& d = *d_;
    if (pos.size() != (size_t)d.nverts * 3 || nrm.size() != pos.size()) { if (error) *error = "posed vertex arrays have the wrong size"; return false; }
    Bin bin;
    MatJson mj;
    std::string prims;
    build_posed(d, pos, nrm, !static_uri.empty(), bin, mj, prims);
    const std::vector<unsigned char> out = glb_bytes("posed", prims, mj, bin, static_uri);
    return write_file(std::filesystem::u8path(glb_path), out.data(), out.size(), error);
}

bool Model::write_posed_static(const std::string& bin_path, std::string* error) const {
    Bin bin;
    MatJson mj;
    std::string prims;
    build_posed(*d_, std::vector<float>(), std::vector<float>(), true, bin, mj, prims);
    while (bin.data[1].size() % 4) bin.data[1].push_back(0);
    return write_file(std::filesystem::u8path(bin_path), bin.data[1].data(), bin.data[1].size(), error);
}

// ---------- the skinned export: the whole model as ONE skinned glb, for a prop skinned with prop_set_skin (SDK interface 1.19) ----------
void Model::skin_matrices(const std::vector<Mat4>& jw, std::vector<float>& out) const {
    const Impl& d = *d_;
    const int nj = (int)d.parent.size();
    out.assign((size_t)nj * 16, 0.f);
    for (int j = 0; j < nj; ++j) {
        const Mat4 s = (size_t)j < jw.size() ? mul(jw[j], d.ibm[j]) : identity();
        std::memcpy(&out[(size_t)j * 16], s.data(), 64);
    }
}

bool Model::write_skinned(const std::string& glb_path, float body_factor, const std::vector<int>& bright_joints, std::string* error) const {
    const Impl& d = *d_;
    const int nj = (int)d.parent.size();
    if (nj < 1 || nj > 256) { if (error) *error = "a skinned prop needs 1 to 256 joints"; return false; }
    Bin bin;
    MatJson mj;
    std::string prims;
    auto bright = [&](int j) { return std::find(bright_joints.begin(), bright_joints.end(), j) != bright_joints.end(); };
    for (size_t pi = 0; pi < d.posed.size(); ++pi) {
        const PosedPrim& pp = d.posed[pi];
        const size_t n = pp.src.size();
        std::vector<float> pos(n * 3), nrm(n * 3), col = pp.col, wgt(n * 4);
        std::vector<uint8_t> jnt(n * 4);
        float mn[3] = {1e30f, 1e30f, 1e30f}, mx[3] = {-1e30f, -1e30f, -1e30f};
        for (size_t v = 0; v < n; ++v) {
            const size_t sv = pp.src[v];
            int dom = 0;
            float bw = -1.f;
            for (int k = 0; k < 4; ++k) {
                const float w = d.swgt[sv * 4 + k];
                wgt[v * 4 + k] = w;
                jnt[v * 4 + k] = (uint8_t)d.sjnt[sv * 4 + k];
                if (w > bw) { bw = w; dom = d.sjnt[sv * 4 + k]; }
            }
            for (int i = 0; i < 3; ++i) {
                pos[v * 3 + i] = d.spos[sv * 3 + i];
                nrm[v * 3 + i] = d.snrm[sv * 3 + i];
                mn[i] = std::min(mn[i], pos[v * 3 + i]); mx[i] = std::max(mx[i], pos[v * 3 + i]);
            }
            if (body_factor != 1.0f && !bright(dom))   // the rigid parts' tint (a prop has one): baked into the colour of the vertices that are not the bright joints'
                for (int i = 0; i < 3; ++i) col[v * 4 + i] *= body_factor;
        }
        std::string mm = ",\"min\":[" + jnum(mn[0]) + "," + jnum(mn[1]) + "," + jnum(mn[2]) + "],\"max\":[" + jnum(mx[0]) + "," + jnum(mx[1]) + "," + jnum(mx[2]) + "]";
        const int aP = bin.add(pos.data(), n * 12, 34962, 5126, n, "VEC3", mm);
        const int aN = bin.add(nrm.data(), n * 12, 34962, 5126, n, "VEC3", "");
        const int aT = bin.add(pp.uv.data(), n * 8, 34962, 5126, n, "VEC2", "");
        const int aC = bin.add(col.data(), n * 16, 34962, 5126, n, "VEC4", "");
        const int aL = bin.add(pp.light.data(), n * 4, 34962, 5126, n, "SCALAR", "");
        const int aJ = bin.add(jnt.data(), n * 4, 34962, 5121, n, "VEC4", "");
        const int aW = bin.add(wgt.data(), n * 16, 34962, 5126, n, "VEC4", "");
        int aI;
        if (n < 65536) {
            std::vector<uint16_t> ix(pp.idx.begin(), pp.idx.end());
            aI = bin.add(ix.data(), ix.size() * 2, 34963, 5123, ix.size(), "SCALAR", "");
        } else {
            aI = bin.add(pp.idx.data(), pp.idx.size() * 4, 34963, 5125, pp.idx.size(), "SCALAR", "");
        }
        if (pi) prims += ",";
        prims += "{\"attributes\":{\"POSITION\":" + std::to_string(aP) + ",\"NORMAL\":" + std::to_string(aN) + ",\"TEXCOORD_0\":" + std::to_string(aT) +
                 ",\"COLOR_0\":" + std::to_string(aC) + ",\"_LIGHT_SLOT\":" + std::to_string(aL) + ",\"JOINTS_0\":" + std::to_string(aJ) +
                 ",\"WEIGHTS_0\":" + std::to_string(aW) + "},\"indices\":" + std::to_string(aI) + ",\"material\":" + std::to_string(pi) + ",\"mode\":4}";
        mj.add(d.mats[pp.material], false, pi);
    }
    // the skin: joint j is node j + 1 named joint_<j> (the port numbers a joint by the number in its node's name, which is the palette slot the mod fills)
    std::vector<float> ibm((size_t)nj * 16);
    for (int j = 0; j < nj; ++j) std::memcpy(&ibm[(size_t)j * 16], d.ibm[j].data(), 64);
    const int aB = bin.add(ibm.data(), ibm.size() * 4, 0, 5126, (size_t)nj, "MAT4", "");
    SkinJson sk;
    std::string joints;
    for (int j = 0; j < nj; ++j) {
        const TRS& t = d.bindTRS[j];
        std::string children;
        for (int c = 0; c < nj; ++c) if (d.parent[c] == j) children += (children.empty() ? "" : ",") + std::to_string(c + 1);
        sk.joint_nodes += ",{\"name\":\"joint_" + std::to_string(j) + "\",\"translation\":[" + jnum(t.t[0]) + "," + jnum(t.t[1]) + "," + jnum(t.t[2]) +
                          "],\"rotation\":[" + jnum(t.r[0]) + "," + jnum(t.r[1]) + "," + jnum(t.r[2]) + "," + jnum(t.r[3]) + "],\"scale\":[" + jnum(t.s[0]) +
                          "," + jnum(t.s[1]) + "," + jnum(t.s[2]) + "]" + (children.empty() ? "" : ",\"children\":[" + children + "]") + "}";
        if (d.parent[j] < 0) sk.scene_roots += "," + std::to_string(j + 1);
        joints += (j ? "," : "") + std::to_string(j + 1);
    }
    sk.skins = "{\"joints\":[" + joints + "],\"inverseBindMatrices\":" + std::to_string(aB) + "}";
    const std::vector<unsigned char> out = glb_bytes("skinned", prims, mj, bin, "", &sk);
    return write_file(std::filesystem::u8path(glb_path), out.data(), out.size(), error);
}

}  // namespace gc
