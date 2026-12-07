// Standalone check for src/scene_clip.* (not part of the mod build, not wired into CMake).
// Usage: scene_clip_test [disc.iso] [moby_419.glb] [research/out dir]
//   defaults: $RAC1_ISO or the launcher's disc.iso; the level-15 mobys\moby_419.glb of the port data; research\out.
// Checks:
//   1. the camera track of scenes 8 and 9 against research/out/scene{8,9}_camera.csv (eye, angles, tan_half_fov);
//   2. the class 419 per-tick pose (local TRS) against scene8/9_giant_clank_pose.csv (quaternion angle, translation);
//   3. the class 419 and class 10 position tracks against scene8_class419_track.csv and scene8_class10.csv;
//   4. the class 419 sequences decoded from the level-15 core data, posed as gc::Model clips: every key of all 13
//      clips against gc::Model::evaluate at the key's time (time / 480 s), plus a one-frame-shifted comparison;
//   5. posed Giant Clank joint positions at ticks 0, 80, 164 (bounding boxes, NaN check).
// Build (from giant-clank/):
//   clang++ -std=c++17 -O2 -I src tests/scene_clip_test.cpp src/scene_clip.cpp src/gc_model.cpp src/assets/disc.cpp
//           src/assets/wad.cpp -o <scratch>/scene_clip_test.exe
// Exit status 0 when every hard check passes.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

#include "../src/assets/disc.hpp"
#include "../src/assets/wad.hpp"
#include "../src/gc_model.hpp"
#include "../src/scene_clip.hpp"

using namespace gcmod;

static int g_fail = 0;
static void Check(bool ok, const char* what) {
    std::printf("[%s] %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_fail;
}

static std::vector<std::vector<std::string>> ReadCsv(const std::string& path, bool& ok) {
    std::vector<std::vector<std::string>> rows;
    std::ifstream f(path);
    ok = bool(f);
    std::string line;
    bool header = true;
    while (ok && std::getline(f, line)) {
        if (header) { header = false; continue; }
        if (line.empty()) continue;
        std::vector<std::string> cells;
        std::stringstream ss(line);
        std::string c;
        while (std::getline(ss, c, ',')) cells.push_back(c);
        rows.push_back(cells);
    }
    return rows;
}

static double Num(const std::string& s) { return std::strtod(s.c_str(), nullptr); }

// Largest component difference, sign-aligned. The CSV quaternions are rounded to 6 decimals (norm off by ~1e-6), which an
// angle formula amplifies near 1, so the pose check uses components.
static double QuatMaxDiff(const float* a, const float* b) {
    double same = 0, flip = 0;
    for (int i = 0; i < 4; ++i) {
        same = std::max(same, std::fabs(double(a[i]) - double(b[i])));
        flip = std::max(flip, std::fabs(double(a[i]) + double(b[i])));
    }
    return std::min(same, flip);
}

static bool Finite16(const gc::Mat4& m) {
    for (float v : m)
        if (!std::isfinite(v)) return false;
    return true;
}

// ---- 1 and 2 and 3: the research CSVs ----
static void CompareCamera(const SceneClip& s, const std::string& csv) {
    bool ok = false;
    auto rows = ReadCsv(csv, ok);
    if (!ok) { std::printf("cannot open %s\n", csv.c_str()); ++g_fail; return; }
    double me = 0, ma = 0, mt = 0;
    int cut_mismatch = 0;
    for (const auto& r : rows) {
        const int t = int(Num(r[0]));
        SceneCam c{};
        if (!CameraAt(s, t, c)) { ++g_fail; continue; }
        for (int i = 0; i < 3; ++i) me = std::max(me, std::fabs(c.eye[i] - Num(r[2 + i])));
        ma = std::max(ma, std::fabs(c.yaw - Num(r[6])));
        ma = std::max(ma, std::fabs(c.pitch - Num(r[7])));
        ma = std::max(ma, std::fabs(c.roll - Num(r[8])));
        mt = std::max(mt, std::fabs(c.tan_half_fov - Num(r[12])));
        if (c.cut != ((std::strtoul(r[5].c_str(), nullptr, 16) & 0xFF) != 0)) ++cut_mismatch;
    }
    std::printf("camera: %zu rows, max eye diff %.3g, max angle diff %.3g rad, max tan diff %.3g, cut mismatches %d\n",
                rows.size(), me, ma, mt, cut_mismatch);
    Check(rows.size() == size_t(s.ticks()) && me < 1e-5 && ma < 1e-5 && mt < 1e-5 && cut_mismatch == 0,
          ("camera track matches " + csv).c_str());
}

static void ComparePose(const SceneClip& s, const std::string& csv, const std::vector<JointLocal>& bind, int joints) {
    bool ok = false;
    auto rows = ReadCsv(csv, ok);
    if (!ok) { std::printf("cannot open %s\n", csv.c_str()); ++g_fail; return; }
    std::vector<std::vector<JointLocal>> per_tick(size_t(s.ticks()));
    std::vector<char> have(size_t(s.ticks()), 0);
    // Even ticks are single keys (the game's t = 0 path), so their rotations must match the CSV (written with the research nlerp).
    // Odd ticks blend two consecutive keys with the game's plain lerp (moby_animation.cpp:855), which the CSV does not do: their
    // rotation difference is reported, not checked. Translations match at every tick.
    double worst_ang = 0, worst_odd = 0, worst_tr = 0;
    int worst_joint = -1, worst_tick = -1;
    for (const auto& r : rows) {
        const int t = int(Num(r[0]));
        const int j = int(Num(r[4]));
        if (t < 0 || t >= s.ticks() || j < 0 || j >= joints) { ++g_fail; continue; }
        if (!have[size_t(t)]) {
            if (!PoseLocalAt(s, 419, t, bind, per_tick[size_t(t)])) { ++g_fail; continue; }
            have[size_t(t)] = 1;
        }
        const JointLocal& L = per_tick[size_t(t)][size_t(j)];
        float q[4] = {float(Num(r[6])), float(Num(r[7])), float(Num(r[8])), float(Num(r[9]))};
        const double ang = QuatMaxDiff(L.r, q);  // max component difference (not degrees)
        double tr = 0;
        for (int x = 0; x < 3; ++x) tr = std::max(tr, std::fabs(double(L.t[x]) - Num(r[10 + x])));
        if (t % 2 == 0) {
            if (ang > worst_ang) { worst_ang = ang; worst_joint = j; worst_tick = t; }
        } else {
            worst_odd = std::max(worst_odd, ang);
        }
        worst_tr = std::max(worst_tr, tr);
    }
    std::printf("pose %s: %zu rows, even ticks worst quat component diff %.3g (tick %d joint %d), odd ticks (plain lerp, not checked) %.3g, "
                "worst translation diff %.3g\n",
                csv.c_str(), rows.size(), worst_ang, worst_tick, worst_joint, worst_odd, worst_tr);
    Check(rows.size() == size_t(s.ticks()) * size_t(joints) && worst_ang < 1e-5 && worst_tr < 1e-4,
          ("class 419 pose matches " + csv + " at even ticks; translations at all ticks").c_str());
}

// The port's post_scale_list test vectors (port/tests/geometry/moby_animation.cpp, post_scale_lists).
static void CheckPostScaleList() {
    using V = std::vector<uint8_t>;
    Check(GamePostScaleList(V{0, 1, 2}, V{0, 1, 2}) == V({0, 1, 2}), "post-scale list: {0,1,2} + {0,1,2} = {0,1,2}");
    Check(GamePostScaleList(V{0, 1}, V{2, 3}) == V({0, 1, 2, 3}), "post-scale list: {0,1} + {2,3} = {0,1,2,3}");
    Check(GamePostScaleList(V{0, 1, 3}, V{0, 2}) == V({0, 2}), "post-scale list: {0,1,3} + {0,2} = {0,2} (joints 1 and 3 dropped)");
    Check(GamePostScaleList(V{1, 0}, V{0, 1}) == V({1}), "post-scale list: {1,0} + {0,1} = {1} (joint 0 dropped)");
    Check(GamePostScaleList(V{4, 5}, V{}) == V({4, 5}), "post-scale list: {4,5} + {} = {4,5}");
    Check(GamePostScaleList(V{}, V{7}) == V({7}), "post-scale list: {} + {7} = {7}");
}

// Informational only (no pass or fail): the scene's end poses against the class's standing pose, GLB clip 0 at t = 0 (the seq_00
// idle). Finding 28 records that they are not equal; the numbers are printed so that a later change shows up.
static void ReportSceneEnds(const std::string& glb, const SceneClip& s8, const SceneClip& s9) {
    gc::Model m;
    std::string err;
    if (!m.load(glb, &err) || m.clip_count() == 0) { std::printf("info: no GLB clips (%s)\n", err.c_str()); return; }
    std::vector<JointLocal> bind, loc;
    std::vector<gc::Mat4> idle, W;
    if (!BindLocalFromModel(m, bind, &err)) return;
    std::vector<int> parents(size_t(m.joint_count()));
    for (int j = 0; j < m.joint_count(); ++j) parents[size_t(j)] = m.parent(j);
    m.evaluate(0, 0.0f, idle);
    struct End {
        const char* name;
        const SceneClip* s;
        int tick;
    } ends[] = {{"scene 8 tick 164 (end of the transform in)", &s8, 164},
                {"scene 9 tick 0 (start of the exit)", &s9, 0},
                {"scene 9 tick 160 (end of the exit)", &s9, 160}};
    for (const End& e : ends) {
        if (!PoseLocalAt(*e.s, 419, e.tick, bind, loc, &err)) continue;
        LocalsToWorld(parents, loc, W);
        double sq = 0, worst = 0;
        for (size_t j = 0; j < W.size(); ++j) {
            double d2 = 0;
            for (int x = 0; x < 3; ++x) d2 += std::pow(double(W[j][size_t(12 + x)]) - idle[j][size_t(12 + x)], 2);
            sq += d2;
            worst = std::max(worst, std::sqrt(d2));
        }
        std::printf("info: %s vs the standing pose (clip 0 at t=0): joint origin rms %.3f, worst %.3f model units (NOT checked)\n", e.name,
                    std::sqrt(sq / double(W.size())), worst);
    }
}

static void CompareTrack(const SceneClip& s, int klass, const std::string& csv) {
    bool ok = false;
    auto rows = ReadCsv(csv, ok);
    if (!ok) { std::printf("cannot open %s\n", csv.c_str()); ++g_fail; return; }
    double worst = 0;
    for (const auto& r : rows) {
        float p[3];
        const int t = int(Num(r[0]));
        if (!PositionAt(s, klass, t, p)) { ++g_fail; continue; }
        for (int x = 0; x < 3; ++x) worst = std::max(worst, std::fabs(double(p[x]) - Num(r[4 + x])));
    }
    std::printf("track class %d %s: %zu rows, worst diff %.3g\n", klass, csv.c_str(), rows.size(), worst);
    Check(!rows.empty() && worst < 1e-5, ("position track matches " + csv).c_str());
}

// ---- 4: class 419 sequences from the core data, against the GLB clips ----
static bool LoadCoreBlob(gcassets::Disc& d, std::vector<uint8_t>& blob, int cid, std::string& err) {
    gcassets::Level lv;
    if (!d.ReadLevel(15, lv, err)) return false;
    std::vector<uint8_t> idx_raw, core_raw, idx;
    if (!d.ReadBlob(lv, lv.core_index, idx_raw, err)) return false;
    if (!d.ReadBlob(lv, lv.core_data, core_raw, err)) return false;
    if (!gcassets::WadDecompressIfWad(idx_raw, idx, err)) return false;
    std::vector<uint8_t> core;
    if (!gcassets::WadDecompressIfWad(core_raw, core, err)) return false;
    auto u32 = [](const std::vector<uint8_t>& b, size_t o) {
        return uint32_t(b[o]) | (uint32_t(b[o + 1]) << 8) | (uint32_t(b[o + 2]) << 16) | (uint32_t(b[o + 3]) << 24);
    };
    const uint32_t count = u32(idx, 0x18), offset = u32(idx, 0x1C);
    size_t start = 0, next = core.size();
    bool found = false;
    std::vector<size_t> starts;
    for (uint32_t i = 0; i < count; ++i) {
        const size_t row = offset + 32 * size_t(i);
        const int32_t s = int32_t(u32(idx, row));
        const int32_t c = int32_t(u32(idx, row + 4));
        if (s > 0) starts.push_back(size_t(s));
        if (c == cid && !found) { start = size_t(s); found = true; }
    }
    if (!found || start == 0) { err = "class not in level 15"; return false; }
    for (size_t s : starts)
        if (s > start && s < next) next = s;
    blob.assign(core.begin() + long(start), core.begin() + long(next));
    return true;
}

static void CheckClipsAgainstGlb(gcassets::Disc& d, const std::string& glb) {
    std::string err;
    std::vector<uint8_t> blob;
    if (!LoadCoreBlob(d, blob, 419, err)) { std::printf("class 419 blob: %s\n", err.c_str()); ++g_fail; return; }
    const int joints = blob[8];
    const int slots = blob[0xc];
    gc::Model m;
    std::string merr;
    if (!m.load(glb, &merr)) { std::printf("GLB: %s\n", merr.c_str()); ++g_fail; return; }
    std::printf("class 419: %d joints, %d sequence slots; GLB: %d joints, %d clips, bind mismatch %.3g\n", joints, slots,
                m.joint_count(), m.clip_count(), m.bind_mismatch());
    Check(m.joint_count() == joints, "GLB joint count equals the class's (84)");
    std::vector<JointLocal> bind;
    if (!BindLocalFromModel(m, bind, &merr)) { std::printf("bind: %s\n", merr.c_str()); ++g_fail; return; }
    std::vector<int> parent(size_t(m.joint_count()));
    for (int j = 0; j < m.joint_count(); ++j) parent[size_t(j)] = m.parent(j);

    bool all_ok = true;
    for (int c = 0; c < m.clip_count() && c < slots; ++c) {
        const size_t off = blob[0x48 + 4 * size_t(c)] | (blob[0x48 + 4 * size_t(c) + 1] << 8) |
                           (blob[0x48 + 4 * size_t(c) + 2] << 16) | (size_t(blob[0x48 + 4 * size_t(c) + 3]) << 24);
        if (off == 0) { std::printf("clip %d: slot empty\n", c); continue; }
        std::vector<SceneKey> keys;
        if (!ReadSequence(blob.data(), blob.size(), off, 0, keys, err)) { std::printf("clip %d: %s\n", c, err.c_str()); ++g_fail; continue; }
        const float dur = m.clip_duration(c);
        double aligned = 0, shifted = 0;
        int used = 0;
        for (size_t k = 0; k < keys.size(); ++k) {
            // The GLB clip's times are the frame times relative to the clip's first frame (the first clips start at 0;
            // clips 4, 9, 11, 12 start later and were misaligned by the absolute time), 1/480 s units.
            const float t = float(keys[k].time - keys[0].time) / 480.0f;
            if (t >= dur) continue;  // the clip wraps at its duration
            std::vector<gc::Mat4> ref;
            m.evaluate(c, t, ref);
            std::vector<JointLocal> local;
            KeyToLocal(keys[k], bind, local);
            std::vector<gc::Mat4> mine;
            LocalsToWorld(parent, local, mine);
            for (size_t j = 0; j < mine.size(); ++j)
                for (int e = 0; e < 16; ++e) aligned = std::max(aligned, double(std::fabs(mine[j][size_t(e)] - ref[j][size_t(e)])));
            if (k + 1 < keys.size()) {
                KeyToLocal(keys[k + 1], bind, local);
                LocalsToWorld(parent, local, mine);
                for (size_t j = 0; j < mine.size(); ++j)
                    for (int e = 0; e < 16; ++e) shifted = std::max(shifted, double(std::fabs(mine[j][size_t(e)] - ref[j][size_t(e)])));
            }
            ++used;
        }
        std::printf("clip %2d (%s): %zu frames (%d compared), max matrix diff aligned %.3g, one frame ahead %.3g\n", c,
                    m.clip_name(c).c_str(), keys.size(), used, aligned, shifted);
        if (aligned > 1e-3) all_ok = false;
    }
    Check(all_ok, "every clip's keys reproduce gc::Model::evaluate (aligned, to 1e-3)");
}

// ---- 5: posed Giant Clank ----
static void PrintPose(const gc::Model& m, const SceneClip& s, int tick) {
    std::vector<gc::Mat4> w;
    std::string err;
    if (!PoseWorldAt(m, s, tick, w, &err)) { std::printf("tick %d: %s\n", tick, err.c_str()); ++g_fail; return; }
    float pos[3] = {0, 0, 0};
    PositionAt(s, 419, tick, pos);
    float lo[3] = {1e30f, 1e30f, 1e30f}, hi[3] = {-1e30f, -1e30f, -1e30f};
    float far = 0;
    bool finite = true;
    for (const gc::Mat4& g : w) {
        finite = finite && Finite16(g);
        for (int x = 0; x < 3; ++x) {
            lo[x] = std::min(lo[x], g[12 + x]);
            hi[x] = std::max(hi[x], g[12 + x]);
        }
        far = std::max(far, std::sqrt(g[12] * g[12] + g[13] * g[13] + g[14] * g[14]));
    }
    std::printf("tick %3d: moby at (%.3f, %.3f, %.3f); joint box (model space) x[%.3f, %.3f] y[%.3f, %.3f] z[%.3f, %.3f], "
                "farthest joint %.3f; world box z[%.3f, %.3f]; finite %s\n",
                tick, pos[0], pos[1], pos[2], lo[0], hi[0], lo[1], hi[1], lo[2], hi[2], far, lo[2] + pos[2],
                hi[2] + pos[2], finite ? "yes" : "NO");
    Check(finite && far < 20.f, ("posed Giant Clank finite and sane at tick " + std::to_string(tick)).c_str());
}

// The camera should look at Giant Clank: angle between the forward row and the eye-to-chest direction.
static void CameraLooksAt(const SceneClip& s, int tick) {
    SceneCam c{};
    float p[3];
    if (!CameraAt(s, tick, c) || !PositionAt(s, 419, tick, p)) return;
    const float tgt[3] = {p[0], p[1], p[2] + 9.4f};  // the game's focus, about 9.4 above his feet (mod.cpp)
    float d[3] = {tgt[0] - c.eye[0], tgt[1] - c.eye[1], tgt[2] - c.eye[2]};
    const float n = std::sqrt(d[0] * d[0] + d[1] * d[1] + d[2] * d[2]);
    const float cosang = (d[0] * c.forward[0] + d[1] * c.forward[1] + d[2] * c.forward[2]) / n;
    const float ortho = c.forward[0] * c.left[0] + c.forward[1] * c.left[1] + c.forward[2] * c.left[2];
    const float unit = c.up[0] * c.up[0] + c.up[1] * c.up[1] + c.up[2] * c.up[2];
    std::printf("camera tick %3d: eye (%.2f %.2f %.2f) forward (%.3f %.3f %.3f); angle to Giant Clank's chest %.1f deg; "
                "fov %.2f deg; rows: fwd.left %.2g, |up| %.4f\n",
                tick, c.eye[0], c.eye[1], c.eye[2], c.forward[0], c.forward[1], c.forward[2],
                std::acos(std::min(1.f, cosang)) * 180.f / 3.14159265f, 2 * std::atan(c.tan_half_fov) * 180.f / 3.14159265f,
                ortho, std::sqrt(unit));
}

int main(int argc, char** argv) {
    const char* default_disc = std::getenv("RAC1_ISO");
    const std::string disc_path = argc > 1 ? argv[1]
                                  : default_disc ? default_disc
                                  : "disc.iso";
    const std::string glb = argc > 2 ? argv[2] : "moby_419.glb";
    const std::string out = argc > 3 ? argv[3] : "out";

    gcassets::Disc disc;
    std::string err;
    if (!disc.Open(disc_path, err)) { std::printf("disc: %s\n", err.c_str()); return 2; }

    SceneClip s8, s9;
    Check(LoadScene(disc, 15, 8, s8, err), "scene 8 (Quartu transform in) loads");
    if (!err.empty()) std::printf("  note: %s\n", err.c_str());
    std::printf("scene 8: end tick %d, chunks %d, ticks %d, giant present %d (joints %d, chunk keys %zu/%zu/%zu), "
                "class 10 present %d (joints %d)\n",
                s8.end_tick, s8.chunk_count, s8.ticks(), int(s8.giant.present), s8.giant.joints,
                s8.giant.keys.size() > 0 ? s8.giant.keys[0].size() : 0, s8.giant.keys.size() > 1 ? s8.giant.keys[1].size() : 0,
                s8.giant.keys.size() > 2 ? s8.giant.keys[2].size() : 0, int(s8.clank10.present), s8.clank10.joints);
    Check(s8.end_tick == 164 && s8.ticks() == 165 && s8.chunk_count == 3 && s8.giant.present && s8.clank10.present,
          "scene 8 shape: 165 ticks, 3 chunks, both actors");
    Check(LoadScene(disc, 15, 9, s9, err), "scene 9 (Quartu transform out) loads");
    std::printf("scene 9: end tick %d, chunks %d, giant present %d, class 10 present %d\n", s9.end_tick, s9.chunk_count,
                int(s9.giant.present), int(s9.clank10.present));

    CompareCamera(s8, out + R"(\scene8_camera.csv)");
    CompareCamera(s9, out + R"(\scene9_camera.csv)");

    std::vector<JointLocal> bind;
    std::string merr;
    gc::Model m;
    if (!m.load(glb, &merr)) { std::printf("GLB: %s\n", merr.c_str()); return 2; }
    BindLocalFromModel(m, bind, &merr);
    ComparePose(s8, out + R"(\scene8_giant_clank_pose.csv)", bind, m.joint_count());
    ComparePose(s9, out + R"(\scene9_giant_clank_pose.csv)", bind, m.joint_count());
    CheckPostScaleList();
    ReportSceneEnds(glb, s8, s9);
    CompareTrack(s8, 419, out + R"(\scene8_class419_track.csv)");
    CompareTrack(s8, 10, out + R"(\scene8_class10.csv)");

    CheckClipsAgainstGlb(disc, glb);

    std::printf("\nposed Giant Clank (scene 8), joint world positions in model space:\n");
    PrintPose(m, s8, 0);
    PrintPose(m, s8, 80);
    PrintPose(m, s8, 164);
    std::printf("\nposed Giant Clank (scene 9):\n");
    PrintPose(m, s9, 0);
    PrintPose(m, s9, 160);

    std::printf("\ncamera against the moby (orientation check, the game's focus point):\n");
    CameraLooksAt(s8, 0);
    CameraLooksAt(s8, 80);
    CameraLooksAt(s8, 164);

    // Class 10: local poses only (its skeleton is not loaded here). Check finiteness and the record count per tick.
    std::vector<JointLocal> c10;
    Check(PoseLocalAt(s8, 10, 80, {}, c10, &err) && int(c10.size()) == s8.clank10.joints, "class 10 pose evaluates (local, 75 joints)");
    float p10[3];
    PositionAt(s8, 10, 164, p10);
    std::printf("class 10 at tick 164: position (%.3f, %.3f, %.3f); joints %zu\n", p10[0], p10[1], p10[2], c10.size());

    // Fail-soft: bad inputs must return false, not crash.
    SceneClip bad;
    Check(!LoadScene(disc, 15, 99, bad, err), "scene index out of range fails soft");
    Check(!LoadScene(disc, 15, 0, bad, err) || bad.ticks() >= 0, "scene 0 (no PAL chunks or valid) does not crash");
    std::vector<JointLocal> none;
    Check(!PoseLocalAt(bad, 419, 0, none, none, &err), "pose on an empty scene fails soft");

    std::printf("\n%s (%d failed checks)\n", g_fail ? "FAILED" : "ALL CHECKS PASSED", g_fail);
    return g_fail ? 1 : 0;
}
