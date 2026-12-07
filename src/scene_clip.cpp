// See scene_clip.hpp. Format sources: research/findings/03-transformation-scene.md and 03b; the port's scene reader
// (RAC2 OpenRAC port/assets/disc/scene.h, CamRecord and the chunk layout); rac1disc.py / scene.py (the Python this was
// checked against). The camera rows follow the decomp's apply_cutscene_camera_key (cutscene_and_movie_playback.c:
// 577-623) with the port's libvu0 rotate (port/game/common/lib/vu0.c) and camera_override.c's row order.
#include "scene_clip.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>

#include "assets/disc.hpp"
#include "assets/wad.hpp"

namespace gcmod {
namespace {

using gc::Mat4;

constexpr size_t kSceneTable = 0x184;   // level header: scene records (toc.h SceneRecord; findings 03 section 2)
constexpr size_t kSceneRecord = 0x250;
constexpr uint32_t kSceneCount = 15;
constexpr size_t kSlots = 71;           // ntsc[71], pal[71]
constexpr size_t kCamBytes = 0x20;
constexpr size_t kChunkHeader = 0x14;
constexpr int kClassGiant = 419;
constexpr int kClassClank10 = 10;

// ---- little-endian reads (the caller checks bounds) ----
uint16_t RdU16(const uint8_t* p) { return uint16_t(uint16_t(p[0]) | uint16_t(uint16_t(p[1]) << 8)); }
int16_t RdS16(const uint8_t* p) { return int16_t(RdU16(p)); }
uint32_t RdU32(const uint8_t* p) {
    return uint32_t(p[0]) | (uint32_t(p[1]) << 8) | (uint32_t(p[2]) << 16) | (uint32_t(p[3]) << 24);
}
int32_t RdS32(const uint8_t* p) { return int32_t(RdU32(p)); }
float RdF32(const uint8_t* p) {
    const uint32_t u = RdU32(p);
    float f;
    std::memcpy(&f, &u, sizeof f);
    return f;
}
// True when [off, off + n) lies inside a buffer of `size` bytes.
bool Fits(size_t off, size_t n, size_t size) { return off <= size && n <= size - off; }

void SetErr(std::string* err, const std::string& msg) {
    if (err) *err = msg;
}

// ---- matrices (column-major, gc::Mat4) ----
Mat4 Identity() {
    Mat4 m{};
    m[0] = m[5] = m[10] = m[15] = 1.f;
    return m;
}

Mat4 Mul(const Mat4& a, const Mat4& b) {
    Mat4 r{};
    for (int c = 0; c < 4; ++c)
        for (int row = 0; row < 4; ++row) {
            double s = 0;
            for (int k = 0; k < 4; ++k) s += double(a[k * 4 + row]) * double(b[c * 4 + k]);
            r[c * 4 + row] = float(s);
        }
    return r;
}

// The local matrix of a joint: rotation times inherited scale, then translation (the port's quat_rows with the scale on each
// row, moby_animation.cpp:1062-1080). The quaternion is NOT normalised: a blend of two consecutive keys is a plain lerp that is
// not unit (moby_animation.cpp:855), and the game builds the rows from it as it is. Unit quaternions give the usual matrix.
Mat4 FromTRS(const JointLocal& x) {
    double qx = x.r[0], qy = x.r[1], qz = x.r[2], qw = x.r[3];
    if (qx == 0 && qy == 0 && qz == 0 && qw == 0) qw = 1;
    const double r00 = 1 - 2 * (qy * qy + qz * qz), r01 = 2 * (qx * qy - qz * qw), r02 = 2 * (qx * qz + qy * qw);
    const double r10 = 2 * (qx * qy + qz * qw), r11 = 1 - 2 * (qx * qx + qz * qz), r12 = 2 * (qy * qz - qx * qw);
    const double r20 = 2 * (qx * qz - qy * qw), r21 = 2 * (qy * qz + qx * qw), r22 = 1 - 2 * (qx * qx + qy * qy);
    Mat4 m{};
    m[0] = float(r00 * x.s[0]); m[1] = float(r10 * x.s[0]); m[2] = float(r20 * x.s[0]);
    m[4] = float(r01 * x.s[1]); m[5] = float(r11 * x.s[1]); m[6] = float(r21 * x.s[1]);
    m[8] = float(r02 * x.s[2]); m[9] = float(r12 * x.s[2]); m[10] = float(r22 * x.s[2]);
    m[12] = x.t[0]; m[13] = x.t[1]; m[14] = x.t[2]; m[15] = 1.f;
    return m;
}

// Inverse of a general 4x4 (column-major input), in double. False when singular.
bool InvertD(const Mat4& m, double out[16]) {
    double a[4][8];
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 8; ++c) a[r][c] = c < 4 ? double(m[c * 4 + r]) : (c - 4 == r ? 1.0 : 0.0);
    for (int col = 0; col < 4; ++col) {
        int piv = col;
        for (int r = col + 1; r < 4; ++r)
            if (std::fabs(a[r][col]) > std::fabs(a[piv][col])) piv = r;
        if (std::fabs(a[piv][col]) < 1e-30) return false;
        if (piv != col)
            for (int c = 0; c < 8; ++c) std::swap(a[piv][c], a[col][c]);
        const double d = a[col][col];
        for (int c = 0; c < 8; ++c) a[col][c] /= d;
        for (int r = 0; r < 4; ++r) {
            if (r == col) continue;
            const double f = a[r][col];
            for (int c = 0; c < 8; ++c) a[r][c] -= f * a[col][c];
        }
    }
    for (int r = 0; r < 4; ++r)
        for (int c = 0; c < 4; ++c) out[c * 4 + r] = a[r][c + 4];  // column-major
    return true;
}

// Rotation matrix (r[row][col]) to a unit quaternion xyzw.
void MatToQuat(const double r[3][3], float q[4]) {
    const double tr = r[0][0] + r[1][1] + r[2][2];
    double x, y, z, w;
    if (tr > 0) {
        const double s = std::sqrt(tr + 1) * 2;
        w = 0.25 * s; x = (r[2][1] - r[1][2]) / s; y = (r[0][2] - r[2][0]) / s; z = (r[1][0] - r[0][1]) / s;
    } else if (r[0][0] > r[1][1] && r[0][0] > r[2][2]) {
        const double s = std::sqrt(1 + r[0][0] - r[1][1] - r[2][2]) * 2;
        w = (r[2][1] - r[1][2]) / s; x = 0.25 * s; y = (r[0][1] + r[1][0]) / s; z = (r[0][2] + r[2][0]) / s;
    } else if (r[1][1] > r[2][2]) {
        const double s = std::sqrt(1 + r[1][1] - r[0][0] - r[2][2]) * 2;
        w = (r[0][2] - r[2][0]) / s; x = (r[0][1] + r[1][0]) / s; y = 0.25 * s; z = (r[1][2] + r[2][1]) / s;
    } else {
        const double s = std::sqrt(1 + r[2][2] - r[0][0] - r[1][1]) * 2;
        w = (r[1][0] - r[0][1]) / s; x = (r[0][2] + r[2][0]) / s; y = (r[1][2] + r[2][1]) / s; z = 0.25 * s;
    }
    const double n = std::sqrt(x * x + y * y + z * z + w * w);
    if (n <= 0) { q[0] = q[1] = q[2] = 0; q[3] = 1; return; }
    q[0] = float(x / n); q[1] = float(y / n); q[2] = float(z / n); q[3] = float(w / n);
}

// quaternion slerp with the hemisphere flip and the nlerp fallback of gc_model.cpp's sample(). Not used by the scene blend (the
// game's plain lerp is in BlendKeys); kept for the tests.
[[maybe_unused]] void SlerpQuat(const float* a, const float* b, float t, float out[4]) {
    double q0[4], q1[4], dot = 0;
    for (int i = 0; i < 4; ++i) {
        q0[i] = a[i];
        q1[i] = b[i];
        dot += q0[i] * q1[i];
    }
    if (dot < 0) {
        for (double& x : q1) x = -x;
        dot = -dot;
    }
    double s0, s1;
    if (dot > 0.9995) {
        s0 = 1 - t;
        s1 = t;
    } else {
        const double th = std::acos(std::min(1.0, dot)), sn = std::sin(th);
        s0 = std::sin((1 - t) * th) / sn;
        s1 = std::sin(t * th) / sn;
    }
    double q[4], len = 0;
    for (int i = 0; i < 4; ++i) {
        q[i] = s0 * q0[i] + s1 * q1[i];
        len += q[i] * q[i];
    }
    len = std::sqrt(len);
    for (int i = 0; i < 4; ++i) out[i] = float(len > 0 ? q[i] / len : (i == 3 ? 1.0 : 0.0));
}

// ---- camera ----
// The port's libvu0 rotate (vu0.c): m = m * R(axis, angle) with R's row form.
void RotateRows(double m[4][4], int axis, double angle) {
    const double c = std::cos(angle), s = std::sin(angle);
    double r[4][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}, {0, 0, 0, 1}};
    const int a = (axis + 1) % 3, b = (axis + 2) % 3;
    r[a][a] = c;
    r[a][b] = s;
    r[b][a] = -s;
    r[b][b] = c;
    double res[4][4];
    for (int i = 0; i < 4; ++i)
        for (int j = 0; j < 4; ++j) {
            double v = 0;
            for (int k = 0; k < 4; ++k) v += m[i][k] * r[k][j];
            res[i][j] = v;
        }
    std::memcpy(m, res, sizeof res);
}

// ---- moby frame reader (moby_anim.py keys(); scene.py read_frame) ----
bool ReadFrame(const uint8_t* b, size_t size, size_t f, int expect_joints, SceneKey& key, std::string& err) {
    if (!Fits(f, 16, size)) {
        err = "frame header outside the data";
        return false;
    }
    const uint8_t* h = b + f;
    key.time = RdS16(h + 4);
    const uint16_t qwc = RdU16(h + 6), qb = RdU16(h + 8), nsc = RdU16(h + 10), toff = RdU16(h + 12), ntr = RdU16(h + 14);
    if (qb == 0 || qb % 8 != 0) {
        err = "frame quat bytes not a multiple of 8";
        return false;
    }
    const int joints = qb / 8;
    if (expect_joints && joints != expect_joints) {
        err = "frame joint count differs from its sequence";
        return false;
    }
    if (toff != qb + 8u * nsc || qwc != ((toff + 8u * ntr + 15u) >> 4)) {
        err = "frame layout does not match its header";
        return false;
    }
    const size_t p = f + 16;
    if (!Fits(p, size_t(toff) + 8u * ntr, size)) {
        err = "frame payload outside the data";
        return false;
    }
    key.quat.assign(size_t(joints) * 4, 0.f);
    key.trans.assign(size_t(joints) * 3, 0.f);
    key.has_trans.assign(size_t(joints), 0);
    key.scale.assign(size_t(joints) * 3, 1.f);
    key.has_scale.assign(size_t(joints), 0);
    key.post.assign(size_t(joints) * 3, 1.f);
    key.has_post.assign(size_t(joints), 0);
    key.post_order.clear();
    for (int j = 0; j < joints; ++j) {
        const uint8_t* q = b + p + 8 * size_t(j);
        // Stored conjugate: the joint's rotation is (-x, -y, -z, w) / 32768, normalised (scene.py read_frame).
        double x = -double(RdS16(q)) / 32768.0, y = -double(RdS16(q + 2)) / 32768.0;
        double z = -double(RdS16(q + 4)) / 32768.0, w = double(RdS16(q + 6)) / 32768.0;
        const double n = std::sqrt(x * x + y * y + z * z + w * w);
        float* o = &key.quat[size_t(j) * 4];
        if (n > 0) {
            o[0] = float(x / n); o[1] = float(y / n); o[2] = float(z / n); o[3] = float(w / n);
        } else {
            o[0] = o[1] = o[2] = 0.f; o[3] = 1.f;
        }
    }
    for (size_t i = 0; i < nsc; ++i) {  // scale records: 3 x u16 4.12, u8 joint, u8 flags (0x80 = inherited by children)
        const uint8_t* r = b + p + qb + 8 * i;
        const int j = r[6];
        if (j >= joints) {
            err = "scale record joint out of range";
            return false;
        }
        const bool inherited = (r[7] & 0x80) != 0;
        std::vector<float>& dst = inherited ? key.scale : key.post;
        std::vector<uint8_t>& has = inherited ? key.has_scale : key.has_post;
        dst[size_t(j) * 3 + 0] = float(RdU16(r)) / 4096.f;
        dst[size_t(j) * 3 + 1] = float(RdU16(r + 2)) / 4096.f;
        dst[size_t(j) * 3 + 2] = float(RdU16(r + 4)) / 4096.f;
        has[size_t(j)] = 1;
        if (!inherited) key.post_order.push_back(uint8_t(j));
    }
    for (size_t i = 0; i < ntr; ++i) {  // translation records: 3 x s16 / 1024, u8 joint, u8 pad
        const uint8_t* r = b + p + toff + 8 * i;
        const int j = r[6];
        if (j >= joints) {
            err = "translation record joint out of range";
            return false;
        }
        key.trans[size_t(j) * 3 + 0] = float(RdS16(r)) / 1024.f;
        key.trans[size_t(j) * 3 + 1] = float(RdS16(r + 2)) / 1024.f;
        key.trans[size_t(j) * 3 + 2] = float(RdS16(r + 4)) / 1024.f;
        key.has_trans[size_t(j)] = 1;
    }
    return true;
}

// ---- chunk parsing ----
struct ParsedActor {
    int klass = 0;
    std::vector<SceneKey> keys;
    std::vector<std::array<float, 3>> positions;
};

struct ParsedChunk {
    int end_tick = 0;
    std::vector<SceneCam> camera;  // this chunk's records (ntick + 1)
    std::vector<ParsedActor> actors;
};

bool ParseChunk(const std::vector<uint8_t>& b, size_t index, ParsedChunk& pc, std::string& err) {
    if (b.size() < kChunkHeader) {
        err = "scene chunk shorter than its header";
        return false;
    }
    const uint8_t* h = b.data();
    pc.end_tick = RdS16(h);
    const int actor_count = RdU16(h + 0x0C);
    const int32_t cam_off = RdS32(h + 0x10);
    const int ntick = pc.end_tick > 0 ? std::min(pc.end_tick - int(index) * g_scene_ticks_per_chunk, g_scene_ticks_per_chunk) : 0;
    if (ntick < 0) {
        err = "scene chunk starts after the end tick";
        return false;
    }
    if (cam_off < 0) {
        err = "negative camera offset";
        return false;
    }
    const size_t ncam = size_t(ntick) + 1;
    pc.camera.clear();
    for (size_t i = 0; i < ncam; ++i) {
        const size_t off = size_t(cam_off) + kCamBytes * i;
        if (!Fits(off, kCamBytes, b.size())) {
            err = "camera record outside the chunk";
            return false;
        }
        const uint8_t* c = b.data() + off;
        SceneCam cam{};
        cam.eye[0] = RdF32(c); cam.eye[1] = RdF32(c + 4); cam.eye[2] = RdF32(c + 8);
        const uint32_t cut = RdU32(c + 12);
        cam.cut = (cut & 0xFF) != 0;
        cam.yaw = RdF32(c + 16); cam.pitch = RdF32(c + 20); cam.roll = RdF32(c + 24);
        cam.tan_half_fov = RdF32(c + 28);
        CameraRows(cam.yaw, cam.pitch, cam.roll, cam.forward, cam.left, cam.up);
        pc.camera.push_back(cam);
    }
    pc.actors.clear();
    if (!Fits(0x14, 4u * actor_count, b.size())) {
        err = "actor offsets outside the chunk";
        return false;
    }
    for (int k = 0; k < actor_count; ++k) {
        const uint32_t at = RdU32(b.data() + 0x14 + 4 * size_t(k));
        if (!Fits(at, 0x30, b.size())) {
            err = "actor record outside the chunk";
            return false;
        }
        ParsedActor a;
        a.klass = RdS32(b.data() + at);
        const int32_t track = RdS32(b.data() + at + 0x0C);
        if (!ReadSequence(b.data(), b.size(), size_t(at) + 0x10, size_t(at) + 0x10, a.keys, err)) return false;
        if (track < 0 || !Fits(size_t(track), 16 * a.keys.size(), b.size())) {
            err = "position track outside the chunk";
            return false;
        }
        for (size_t f = 0; f < a.keys.size(); ++f) {
            const uint8_t* t = b.data() + size_t(track) + 16 * f;
            a.positions.push_back({RdF32(t), RdF32(t + 4), RdF32(t + 8)});
        }
        pc.actors.push_back(std::move(a));
    }
    return true;
}

// The port's post_scale_list (port/assets/geometry/moby_animation.cpp:525-584): the order in which the game applies a blended
// pair's post-chain scales, rebuilt from its linked list. A joint of B that A already listed is appended again and cuts off
// what followed it, so some joints drop out of the list (the port's docs: 167 key pairs on the disc). Joints listed once keep
// their record order.
std::vector<uint8_t> PostScaleList(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b) {
    enum class Kind : uint8_t { Zero, Raw, To };
    struct Link {
        Kind kind = Kind::Zero;
        uint8_t joint = 0;
    };
    Link head;
    std::array<Link, 256> link{};
    bool has_last = false;
    uint8_t last = 0;
    auto set = [&](Link v) {
        if (has_last) link[last] = v;  // the last node takes the new link
        else head = v;                 // no node yet: this link is the head
    };
    for (const uint8_t j : a) {        // A's records: each joint's link word is overwritten by its record bits (Raw, never followed)
        set({Kind::To, j});
        has_last = true;
        last = j;
        link[j] = {Kind::Raw, 0};
    }
    std::array<bool, 256> b_written{};
    for (const uint8_t j : b) {        // B's records: a repeat within B is skipped; a joint A already named is appended again
        const bool was = b_written[j];
        b_written[j] = true;
        if (!was) {
            set({Kind::To, j});
            has_last = true;
            last = j;
        }
    }
    set({Kind::Zero, 0});
    std::vector<uint8_t> out;
    Link cur = head;
    while (cur.kind == Kind::To && out.size() <= 512) {  // the bound stops a cycle, as the port does
        out.push_back(cur.joint);
        cur = link[cur.joint];
    }
    return out;
}

// Pose of two keys blended by t, as the game's evaluator does it (moby_animation.cpp evaluate_keys). t == 0 is the single-key
// path: key A alone, B not read. Otherwise consecutive keys of one sequence (B = A + 1) blend their quaternions with a PLAIN lerp
// (no normalising, no hemisphere flip; moby_animation.cpp:855), and the translation and scale lerp. An absent translation or
// inherited scale takes the bind value (the parts are drawn in bind-local space, so the rest pose must carry the bind scale:
// class 10's joints 23 and 30 are bind scale z 0.5 and have records in every key). The post-scale is set below, from the list.
void BlendKeys(const SceneKey& A, const SceneKey& B, float t, bool consecutive, const std::vector<JointLocal>& bind,
               std::vector<JointLocal>& out) {
    const int J = A.joints();
    out.assign(size_t(J), JointLocal());
    const bool single = (t == 0.f);
    for (int j = 0; j < J; ++j) {
        JointLocal& o = out[size_t(j)];
        const JointLocal* bj = (size_t(j) < bind.size()) ? &bind[size_t(j)] : nullptr;
        if (single || !consecutive) {
            for (int c = 0; c < 4; ++c) o.r[c] = A.quat[size_t(j) * 4 + size_t(c)];
        } else {
            for (int c = 0; c < 4; ++c)
                o.r[c] = A.quat[size_t(j) * 4 + size_t(c)] * (1 - t) + B.quat[size_t(j) * 4 + size_t(c)] * t;
        }
        for (int x = 0; x < 3; ++x) {
            const size_t ix = size_t(j) * 3 + size_t(x);
            const float ta = A.has_trans[size_t(j)] ? A.trans[ix] : (bj ? bj->t[x] : 0.f);
            const float tb = B.has_trans[size_t(j)] ? B.trans[ix] : (bj ? bj->t[x] : 0.f);
            o.t[x] = ta * (1 - t) + tb * t;
            const float sa = A.has_scale[size_t(j)] ? A.scale[ix] : (bj ? bj->s[x] : 1.f);
            const float sb = B.has_scale[size_t(j)] ? B.scale[ix] : (bj ? bj->s[x] : 1.f);
            o.s[x] = sa * (1 - t) + sb * t;
        }
    }
    // Post-scale: the joints of the game's list, each scaled once per entry (a repeated joint is scaled again). A joint that the
    // list drops keeps ONE, even when a key holds its record (the quirk above).
    std::vector<int> count(size_t(J), 0);
    const std::vector<uint8_t> list = single ? A.post_order : PostScaleList(A.post_order, B.post_order);
    for (const uint8_t j : list)
        if (j < J) ++count[j];
    for (int j = 0; j < J; ++j) {
        if (count[size_t(j)] == 0) continue;
        for (int x = 0; x < 3; ++x) {
            const size_t ix = size_t(j) * 3 + size_t(x);
            const float pa = A.has_post[size_t(j)] ? A.post[ix] : 1.f;
            const float pb = B.has_post[size_t(j)] ? B.post[ix] : 1.f;
            const float v = single ? pa : pa * (1 - t) + pb * t;
            float p = 1.f;
            for (int k = 0; k < count[size_t(j)]; ++k) p *= v;
            out[size_t(j)].p[x] = p;
        }
    }
}

const SceneActor* ActorFor(const SceneClip& s, int klass) {
    if (klass == kClassGiant) return &s.giant;
    if (klass == kClassClank10) return &s.clank10;
    return nullptr;
}

// Builds one SceneActor from the chunks: the class must be present in every chunk, with the same joint count.
bool GatherActor(const std::vector<ParsedChunk>& chunks, int klass, SceneActor& out, std::string& err) {
    out = SceneActor();
    out.klass = klass;
    out.keys.assign(chunks.size(), {});
    out.positions.assign(chunks.size(), {});
    for (size_t c = 0; c < chunks.size(); ++c) {
        const ParsedActor* found = nullptr;
        for (const ParsedActor& a : chunks[c].actors)
            if (a.klass == klass) found = &a;
        if (!found) {
            out.present = false;
            out.keys.clear();
            out.positions.clear();
            return true;  // absent: not an error
        }
        out.keys[c] = found->keys;
        out.positions[c] = found->positions;
        for (const SceneKey& k : found->keys) {
            if (out.joints == 0) out.joints = k.joints();
            if (k.joints() != out.joints) {
                err = "class joint count differs between keys";
                return false;
            }
        }
    }
    out.present = true;
    return true;
}

}  // namespace

// ---- public ----

void CameraRows(float yaw, float pitch, float roll, float forward[3], float left[3], float up[3]) {
    double m[4][4] = {{1, 0, 0, 0}, {0, 1, 0, 0}, {0, 0, 1, 0}, {0, 0, 0, 1}};
    // decomp: sceVu0UnitMatrix, then RotMatrixX(values[0]), RotMatrixY(values[1]), RotMatrixZ(values[2]).
    RotateRows(m, 0, double(yaw));
    RotateRows(m, 1, double(pitch));
    RotateRows(m, 2, double(roll));
    // cutscene_and_movie_playback.c:603-611: row0 = -m[8..10], row1 = -m[0..2], row2 = m[4..6] (flat, row-major).
    for (int i = 0; i < 3; ++i) {
        forward[i] = float(-m[2][i]);
        left[i] = float(-m[0][i]);
        up[i] = float(m[1][i]);
    }
}

bool ReadSequence(const uint8_t* base, size_t size, size_t seq_at, size_t frame_base, std::vector<SceneKey>& keys,
                  std::string& err) {
    keys.clear();
    if (!Fits(seq_at, 0x1c, size)) {
        err = "sequence header outside the data";
        return false;
    }
    const size_t count = base[seq_at + 0x10];
    if (!Fits(seq_at + 0x1c, 4 * count, size)) {
        err = "sequence frame table outside the data";
        return false;
    }
    int joints = 0;
    for (size_t k = 0; k < count; ++k) {
        const size_t stored = RdU32(base + seq_at + 0x1c + 4 * k);
        SceneKey key;
        if (!ReadFrame(base, size, frame_base + stored, joints, key, err)) return false;
        if (k == 0) joints = key.joints();
        keys.push_back(std::move(key));
    }
    return true;
}

bool LoadScene(gcassets::Disc& disc, uint32_t level, uint32_t scene, SceneClip& out, std::string& err) {
    out = SceneClip();
    if (scene >= kSceneCount) {
        err = "scene index out of range";
        return false;
    }
    gcassets::Level lv;
    if (!disc.ReadLevel(level, lv, err)) return false;
    const std::vector<uint8_t>& h = lv.header;
    const size_t rec = kSceneTable + size_t(scene) * kSceneRecord;
    if (!Fits(rec, kSceneRecord, h.size())) {
        err = "level header too short for the scene table";
        return false;
    }
    // Record: speech[6] (24 bytes), ntsc[71], pal[71]. PAL chunk list = the non-zero leading entries (scene.py region_chunks).
    const uint8_t* pal = h.data() + rec + 24 + (g_scene_ntsc_list ? 0 : 4 * kSlots);   // the list of the disc's region (scene.py region_chunks)
    std::vector<uint32_t> sectors;
    for (size_t i = 0; i < kSlots; ++i) {
        const int32_t v = RdS32(pal + 4 * i);
        if (v <= 0) break;
        sectors.push_back(uint32_t(v));
    }
    if (sectors.size() < 2) {
        err = "scene has no PAL chunks";
        return false;
    }
    for (size_t i = 1; i < sectors.size(); ++i)
        if (sectors[i] <= sectors[i - 1]) {
            err = "scene chunk sectors not increasing";
            return false;
        }
    const size_t nchunks = sectors.size() - 1;
    std::vector<ParsedChunk> chunks(nchunks);
    for (size_t c = 0; c < nchunks; ++c) {
        std::vector<uint8_t> raw;
        const uint32_t n = sectors[c + 1] - sectors[c];
        if (!disc.Read(sectors[c], 0, n * gcassets::kSectorSize, raw, err)) return false;
        std::vector<uint8_t> bytes;
        if (gcassets::IsWad(raw.data(), raw.size())) {
            if (!gcassets::WadDecompress(raw.data(), raw.size(), bytes, err)) return false;
        } else {
            bytes = std::move(raw);
        }
        if (!ParseChunk(bytes, c, chunks[c], err)) return false;
    }
    const int end = chunks[0].end_tick;
    for (const ParsedChunk& pc : chunks)
        if (pc.end_tick != end) {
            err = "chunks disagree on the end tick";
            return false;
        }
    if (end < 0 || end - int(nchunks - 1) * g_scene_ticks_per_chunk > g_scene_ticks_per_chunk) {
        err = "chunks do not cover the end tick";
        return false;
    }
    out.level = level;
    out.scene = scene;
    for (std::size_t i = 0; i < 6; ++i) out.speech_sectors[i] = RdU32(h.data() + rec + 4 * i);
    out.end_tick = end;
    out.chunk_count = int(nchunks);
    out.camera.clear();
    for (int t = 0; t <= end; ++t) {
        int c, i;
        ChunkOfTick(out, t, c, i);
        const std::vector<SceneCam>& cams = chunks[size_t(c)].camera;
        if (size_t(i) >= cams.size()) {
            err = "camera record missing for a tick";
            return false;
        }
        out.camera.push_back(cams[size_t(i)]);
    }
    if (!GatherActor(chunks, kClassGiant, out.giant, err)) return false;
    if (!GatherActor(chunks, kClassClank10, out.clank10, err)) return false;
    return true;
}

bool LoadSceneFromDisc(const std::string& disc_path, uint32_t level, uint32_t scene, SceneClip& out, std::string& err) {
    gcassets::Disc disc;
    if (!disc.Open(disc_path, err)) return false;
    return LoadScene(disc, level, scene, out, err);
}

std::vector<uint8_t> GamePostScaleList(const std::vector<uint8_t>& a, const std::vector<uint8_t>& b) { return PostScaleList(a, b); }

void ChunkOfTick(const SceneClip& s, int tick, int& chunk, int& chunk_tick) {
    const int last = std::max(0, s.chunk_count - 1);
    chunk = std::min(std::max(tick, 0) / g_scene_ticks_per_chunk, last);
    chunk_tick = tick - g_scene_ticks_per_chunk * chunk;
}

bool CameraAt(const SceneClip& s, int tick, SceneCam& out) {
    if (tick < 0 || tick >= s.ticks()) return false;
    out = s.camera[size_t(tick)];
    return true;
}

bool PositionAt(const SceneClip& s, int klass, int tick, float out[3], std::string* err) {
    const SceneActor* a = ActorFor(s, klass);
    if (!a || !a->present) return SetErr(err, "actor not in this scene"), false;
    if (tick < 0 || tick >= s.ticks()) return SetErr(err, "tick outside the scene"), false;
    int c, i;
    ChunkOfTick(s, tick, c, i);
    const auto& track = a->positions[size_t(c)];
    if (track.empty()) return SetErr(err, "empty position track"), false;
    const size_t n = track.size();
    const size_t ka = std::min(size_t(i >> 1), n - 1), kb = std::min(ka + 1, n - 1);
    const float f = float(i & 1) * 0.5f;
    for (int x = 0; x < 3; ++x) out[x] = track[ka][size_t(x)] * (1 - f) + track[kb][size_t(x)] * f;
    return true;
}

bool BindLocalFromModel(const gc::Model& m, std::vector<JointLocal>& bind, std::string* err) {
    const int J = m.joint_count();
    if (J <= 0) return SetErr(err, "model has no joints"), false;
    bind.assign(size_t(J), JointLocal());
    for (int j = 0; j < J; ++j) {
        const int p = m.parent(j);
        const Mat4 W = m.bind_world(j);
        Mat4 P = Identity();
        if (p >= 0) P = m.bind_world(p);
        double Pi[16];
        if (!InvertD(P, Pi)) return SetErr(err, "singular bind parent"), false;
        // L = inverse(parent world) * world, in double.
        double L[16];
        for (int c = 0; c < 4; ++c)
            for (int r = 0; r < 4; ++r) {
                double v = 0;
                for (int k = 0; k < 4; ++k) v += Pi[k * 4 + r] * double(W[c * 4 + k]);
                L[c * 4 + r] = v;
            }
        JointLocal& o = bind[size_t(j)];
        o.t[0] = float(L[12]); o.t[1] = float(L[13]); o.t[2] = float(L[14]);
        double R[3][3];
        for (int c = 0; c < 3; ++c) {
            const double sc = std::sqrt(L[c * 4] * L[c * 4] + L[c * 4 + 1] * L[c * 4 + 1] + L[c * 4 + 2] * L[c * 4 + 2]);
            o.s[c] = float(sc);
            for (int r = 0; r < 3; ++r) R[r][c] = sc > 0 ? L[c * 4 + r] / sc : (r == c ? 1.0 : 0.0);
        }
        MatToQuat(R, o.r);
    }
    return true;
}

void KeyToLocal(const SceneKey& key, const std::vector<JointLocal>& bind, std::vector<JointLocal>& out) {
    BlendKeys(key, key, 0.f, false, bind, out);
}

bool PoseLocalAt(const SceneClip& s, int klass, int tick, const std::vector<JointLocal>& bind,
                 std::vector<JointLocal>& out, std::string* err) {
    const SceneActor* a = ActorFor(s, klass);
    if (!a || !a->present) return SetErr(err, "actor not in this scene"), false;
    if (tick < 0 || tick >= s.ticks()) return SetErr(err, "tick outside the scene"), false;
    int c, i;
    ChunkOfTick(s, tick, c, i);
    const auto& keys = a->keys[size_t(c)];
    if (keys.empty()) return SetErr(err, "no keys in this chunk"), false;
    const size_t n = keys.size();
    const size_t ka = std::min(size_t(i >> 1), n - 1), kb = std::min(ka + 1, n - 1);
    BlendKeys(keys[ka], keys[kb], float(i & 1) * 0.5f, kb == ka + 1, bind, out);
    return true;
}

void LocalsToWorld(const std::vector<int>& parent, const std::vector<JointLocal>& local, std::vector<Mat4>& world) {
    const size_t n = local.size();
    std::vector<Mat4> chain(n, Identity());  // parent chain without the post-scale: what the children inherit
    std::vector<char> done(n, 0);
    for (size_t j = 0; j < n; ++j) {
        std::vector<size_t> path;
        int c = int(j);
        while (c >= 0 && size_t(c) < n && !done[size_t(c)]) {
            path.push_back(size_t(c));
            if (path.size() > n) break;  // cycle guard
            c = size_t(c) < parent.size() ? parent[size_t(c)] : -1;
        }
        for (auto it = path.rbegin(); it != path.rend(); ++it) {
            const size_t k = *it;
            const int p = k < parent.size() ? parent[k] : -1;
            const Mat4 l = FromTRS(local[k]);
            chain[k] = (p >= 0 && size_t(p) < n && done[size_t(p)]) ? Mul(chain[size_t(p)], l) : l;
            done[k] = 1;
        }
    }
    // the joint's own matrix: chain * diag(p), so the post-scale scales this joint's geometry only
    world.assign(n, Identity());
    for (size_t k = 0; k < n; ++k) {
        world[k] = chain[k];
        for (int c = 0; c < 3; ++c)
            for (int r = 0; r < 4; ++r) world[k][size_t(c * 4 + r)] *= local[k].p[c];
    }
}

bool PoseWorldAt(const gc::Model& m, const SceneClip& s, int tick, std::vector<Mat4>& world, std::string* err) {
    std::vector<JointLocal> bind, local;
    if (!BindLocalFromModel(m, bind, err)) return false;
    if (!PoseLocalAt(s, kClassGiant, tick, bind, local, err)) return false;
    if (int(local.size()) != m.joint_count()) return SetErr(err, "scene joints differ from the model's"), false;
    std::vector<int> parent(size_t(m.joint_count()));
    for (int j = 0; j < m.joint_count(); ++j) parent[size_t(j)] = m.parent(j);
    LocalsToWorld(parent, local, world);
    return true;
}

}  // namespace gcmod
