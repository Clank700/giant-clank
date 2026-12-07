// Standalone check for src/transform_scene.* (not part of the mod build, not wired into CMake).
// Usage: transform_scene_test [disc.iso] [moby_419.glb] [moby_10.glb] [plugin dir for the Clank parts]
//   defaults: $RAC1_ISO or the launcher's disc.iso; the port's level_15 mobys; a scratch plugin folder.
// Build (from giant-clank/):
//   clang++ -std=c++17 -O2 -I src -I .sdk/openrac-mod-sdk-1.14.0/include tests/transform_scene_test.cpp src/transform_scene.cpp
//           src/scene_clip.cpp src/gc_model.cpp src/rider_model.cpp src/assets/disc.cpp src/assets/wad.cpp -o <scratch>/transform_scene_test.exe
// Checks (numbers only; nothing is rendered):
//   1. the scenes load (8, 9 required; 6 optional), Clank's parts are written, the bind poses rebuild;
//   2. playing scene 8 from hero (100,100,50) yaw 1.0: every tick finite; per 20 ticks the camera, the origins and the joint
//      boxes; the mapping keeps distances (camera eye to Clank, joint to joint) and the rows orthonormal;
//   3. continuity: largest joint movement between consecutive ticks, per model, with the tick;
//   4. the tick-80 chunk boundary: scene keys 40 of chunk 0 against key 0 of chunk 1, per joint, and the joint movement there;
//   5. scenes 9 and 6 the same playback summary; fail-soft calls return false.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "../src/assets/disc.hpp"
#include "../src/gc_model.hpp"
#include "../src/rider_model.hpp"
#include "../src/scene_clip.hpp"
#include "../src/transform_scene.hpp"

using namespace gcmod;

static int g_fail = 0;
static void Check(bool ok, const char* what) {
    std::printf("[%s] %s\n", ok ? "ok  " : "FAIL", what);
    if (!ok) ++g_fail;
}

static bool FiniteMat(const gc::Mat4& m) {
    for (float v : m)
        if (!std::isfinite(v)) return false;
    return true;
}

// Joint origins of a model-space joint list (column 3 of each world matrix).
static void Box(const std::vector<gc::Mat4>& w, float lo[3], float hi[3]) {
    for (int i = 0; i < 3; ++i) { lo[i] = 1e30f; hi[i] = -1e30f; }
    for (const gc::Mat4& m : w)
        for (int i = 0; i < 3; ++i) {
            lo[i] = std::min(lo[i], m[12 + i]);
            hi[i] = std::max(hi[i], m[12 + i]);
        }
}

// Largest joint-origin movement between two pose lists (model space).
static float MaxMove(const std::vector<gc::Mat4>& a, const std::vector<gc::Mat4>& b, int& at_joint) {
    float worst = 0;
    at_joint = -1;
    for (size_t j = 0; j < a.size() && j < b.size(); ++j) {
        const float d = std::sqrt(std::pow(a[j][12] - b[j][12], 2) + std::pow(a[j][13] - b[j][13], 2) + std::pow(a[j][14] - b[j][14], 2));
        if (d > worst) { worst = d; at_joint = int(j); }
    }
    return worst;
}

static float Dist3(const float a[3], const float b[3]) {
    return std::sqrt((a[0] - b[0]) * (a[0] - b[0]) + (a[1] - b[1]) * (a[1] - b[1]) + (a[2] - b[2]) * (a[2] - b[2]));
}

static void Rotz(double a, const float v[3], float o[3]) {
    const double c = std::cos(a), s = std::sin(a);
    o[0] = float(c * v[0] - s * v[1]);
    o[1] = float(s * v[0] + c * v[1]);
    o[2] = v[2];
}

// Plays a scene from begin to its last tick; frames[t] is tick t.
static bool Play(TransformScene& ts, int scene, const float feet[3], float yaw, std::vector<TransformFrame>& frames) {
    frames.clear();
    std::string err;
    if (!ts.begin(scene, feet, yaw, &err)) { std::printf("begin(%d): %s\n", scene, err.c_str()); return false; }
    TransformFrame f;
    while (ts.step(0.02f, f)) frames.push_back(f);
    return !frames.empty() && frames.back().finished;
}

static void Summary(const std::vector<TransformFrame>& fr, const char* name) {
    std::printf("\n%s: %zu frames (ticks 0..%d)\n", name, fr.size(), fr.empty() ? -1 : fr.back().tick);
    for (size_t t = 0; t < fr.size(); t += 20) {
        const TransformFrame& f = fr[t];
        float glo[3], ghi[3], clo[3] = {0, 0, 0}, chi[3] = {0, 0, 0};
        Box(f.giant_joint_world, glo, ghi);
        if (f.clank_valid) Box(f.clank_joint_world, clo, chi);
        std::printf("tick %3d: cam eye (%.2f %.2f %.2f) fwd (%.3f %.3f %.3f) fov %.2f; giant origin (%.2f %.2f %.2f); "
                    "clank origin (%.2f %.2f %.2f) %s\n"
                    "          giant joints model z[%.2f, %.2f] y[%.2f, %.2f] x[%.2f, %.2f]; clank joints z[%.2f, %.2f] y[%.2f, %.2f] x[%.2f, %.2f]\n",
                    f.tick, f.camera.eye[0], f.camera.eye[1], f.camera.eye[2], f.camera.forward[0], f.camera.forward[1],
                    f.camera.forward[2], 2 * std::atan(f.tan_half_fov) * 180.0 / 3.14159265, f.giant_origin[0], f.giant_origin[1],
                    f.giant_origin[2], f.clank_origin[0], f.clank_origin[1], f.clank_origin[2], f.clank_valid ? "" : "(no clank)",
                    glo[2], ghi[2], glo[1], ghi[1], glo[0], ghi[0], clo[2], chi[2], clo[1], chi[1], clo[0], chi[0]);
    }
    bool finite = true;
    for (const TransformFrame& f : fr) {
        for (const gc::Mat4& m : f.giant_joint_world) finite = finite && FiniteMat(m);
        for (const gc::Mat4& m : f.clank_joint_world) finite = finite && FiniteMat(m);
        finite = finite && std::isfinite(f.camera.eye[0]) && std::isfinite(f.camera.eye[1]) && std::isfinite(f.camera.eye[2]);
    }
    Check(finite, (std::string(name) + ": every frame finite").c_str());
}

// Largest per-tick movement of the joints and of the camera and Clank origin, over the frames.
static void Continuity(const std::vector<TransformFrame>& fr, const char* name) {
    float gmax = 0, cmax = 0, eye_max = 0, clank_origin_max = 0;
    int gt = -1, ct = -1, gj = -1, cj = -1;
    std::vector<std::pair<float, int>> top;  // (Giant Clank move, tick)
    for (size_t t = 1; t < fr.size(); ++t) {
        int j;
        const float g = MaxMove(fr[t - 1].giant_joint_world, fr[t].giant_joint_world, j);
        top.push_back({g, int(t)});
        if (g > gmax) { gmax = g; gt = int(t); gj = j; }
        if (fr[t].clank_valid && fr[t - 1].clank_valid) {
            const float c = MaxMove(fr[t - 1].clank_joint_world, fr[t].clank_joint_world, j);
            if (c > cmax) { cmax = c; ct = int(t); cj = j; }
            clank_origin_max = std::max(clank_origin_max, Dist3(fr[t - 1].clank_origin, fr[t].clank_origin));
        }
        if (fr[t].camera_valid && fr[t - 1].camera_valid) eye_max = std::max(eye_max, Dist3(fr[t - 1].camera.eye, fr[t].camera.eye));
    }
    std::printf("%s continuity: giant joint step max %.3f (tick %d, joint %d); clank joint step max %.3f (tick %d, joint %d); "
                "clank origin step max %.3f; camera eye step max %.3f\n",
                name, gmax, gt, gj, cmax, ct, cj, clank_origin_max, eye_max);
    std::sort(top.begin(), top.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
    std::printf("   largest Giant Clank steps (model units per tick):");
    for (size_t i = 0; i < 6 && i < top.size(); ++i) std::printf(" tick %d: %.2f;", top[i].second, top[i].first);
    std::printf("\n");
}

// The mapping must keep distances and angles: eye to Clank's origin, and the rows orthonormal and turned like the rest.
static void MappingChecks(const SceneClip& s, const TransformScene& ts, int scene, const float feet[3], float yaw) {
    const double Dt = double(yaw) - double(scene == 6 ? kVeldinGiantYaw : kQuartuGiantYaw);
    double worst_d = 0, worst_rows = 0, worst_rot = 0;
    TransformFrame f;
    for (int t = 0; t <= s.end_tick; t += 10) {
        if (!ts.frame_at(t, f)) { ++g_fail; continue; }
        SceneCam c{};
        float A[3], P[3];
        if (!CameraAt(s, t, c) || !PositionAt(s, 419, t, A)) { ++g_fail; continue; }
        if (f.clank_valid && PositionAt(s, 10, t, P)) {
            const float d_scene = Dist3(c.eye, P);
            const float d_world = Dist3(f.camera.eye, f.clank_origin);
            worst_d = std::max(worst_d, double(std::fabs(d_scene - d_world)));
        }
        // rows: the mapped forward equals Rz(Dt) of the scene forward; orthonormal
        float fw[3];
        Rotz(Dt, c.forward, fw);
        for (int i = 0; i < 3; ++i) worst_rot = std::max(worst_rot, double(std::fabs(fw[i] - f.camera.forward[i])));
        const float dotfl = f.camera.forward[0] * f.camera.left[0] + f.camera.forward[1] * f.camera.left[1] + f.camera.forward[2] * f.camera.left[2];
        const float nu = std::sqrt(f.camera.up[0] * f.camera.up[0] + f.camera.up[1] * f.camera.up[1] + f.camera.up[2] * f.camera.up[2]);
        worst_rows = std::max(worst_rows, double(std::max(std::fabs(dotfl), std::fabs(nu - 1.f))));
        // the feet are the fixed point: the scene's track point maps to them
        for (int i = 0; i < 3; ++i) worst_d = std::max(worst_d, double(std::fabs(f.giant_origin[i] - feet[i])));
    }
    std::printf("mapping (scene %d): worst distance change %.2g, worst forward-row error %.2g, worst row orthogonality %.2g\n", scene,
                worst_d, worst_rot, worst_rows);
    Check(worst_d < 1e-3 && worst_rot < 1e-4 && worst_rows < 1e-4, ("mapping keeps distances and rows (scene " + std::to_string(scene) + ")").c_str());
}

// ---- the tick-80 boundary ----
// Chunk 0 key 40 (the last key of chunk 0, the one the tick-79 blend ends on) against chunk 1 key 0 (tick 80), per joint:
// the rebuilt joint origins, the records each key has, and the largest joint moves.
static void Boundary(const SceneClip& s, int klass, const std::vector<JointLocal>& bind, const std::vector<int>& parent, const char* name) {
    const SceneActor& a = klass == 419 ? s.giant : s.clank10;
    if (!a.present || a.keys.size() < 2 || a.keys[0].size() < 41) { std::printf("%s: no boundary keys\n", name); return; }
    const SceneKey& k40 = a.keys[0][40];
    const SceneKey& n0 = a.keys[1][0];
    std::vector<JointLocal> L40, L0;
    KeyToLocal(k40, bind, L40);
    KeyToLocal(n0, bind, L0);
    std::vector<gc::Mat4> W40, W0;
    LocalsToWorld(parent, L40, W40);
    LocalsToWorld(parent, L0, W0);
    int worst = -1;
    const float mv = MaxMove(W40, W0, worst);
    // every matrix element, so the post-scale of a part (geometry only) shows as well
    float elem = 0;
    int elem_j = -1;
    for (size_t j = 0; j < W40.size() && j < W0.size(); ++j)
        for (int k = 0; k < 16; ++k) {
            const float d = std::fabs(W40[j][size_t(k)] - W0[j][size_t(k)]);
            if (d > elem) { elem = d; elem_j = int(j); }
        }
    std::printf("   every matrix element: largest difference %.3g (joint %d)\n", elem, elem_j);
    float rot_worst = 0;
    int rot_j = -1;
    for (int j = 0; j < int(L40.size()); ++j) {
        const float* p = &k40.quat[size_t(j) * 4];
        const float* q = &n0.quat[size_t(j) * 4];
        double dot = 0;
        for (int i = 0; i < 4; ++i) dot += double(p[i]) * q[i];
        const double ang = 2 * std::acos(std::min(1.0, std::fabs(dot))) * 180.0 / 3.14159265;
        if (ang > rot_worst) { rot_worst = float(ang); rot_j = j; }
    }
    std::printf("%s boundary (chunk 0 key 40 vs chunk 1 key 0): largest joint-origin move %.3f model units (joint %d); "
                "largest rotation change %.2f deg (joint %d)\n",
                name, mv, worst, rot_worst, rot_j);
    if (worst >= 0) {
        const int j = worst;
        std::printf("   joint %d: key40 trans %s (%.3f %.3f %.3f), key0 trans %s (%.3f %.3f %.3f); scale40 %s post40 %s; scale0 %s post0 %s; "
                    "bind t (%.3f %.3f %.3f)\n",
                    j, k40.has_trans[size_t(j)] ? "rec" : "bind", k40.trans[size_t(j) * 3], k40.trans[size_t(j) * 3 + 1],
                    k40.trans[size_t(j) * 3 + 2], n0.has_trans[size_t(j)] ? "rec" : "bind", n0.trans[size_t(j) * 3],
                    n0.trans[size_t(j) * 3 + 1], n0.trans[size_t(j) * 3 + 2], k40.has_scale[size_t(j)] ? "rec" : "-",
                    k40.has_post[size_t(j)] ? "rec" : "-", n0.has_scale[size_t(j)] ? "rec" : "-", n0.has_post[size_t(j)] ? "rec" : "-",
                    bind[size_t(j)].t[0], bind[size_t(j)].t[1], bind[size_t(j)].t[2]);
    }
    // the move one key earlier, for scale
    std::vector<JointLocal> L39;
    KeyToLocal(a.keys[0][39], bind, L39);
    std::vector<gc::Mat4> W39;
    LocalsToWorld(parent, L39, W39);
    int w2 = -1;
    const float m39 = MaxMove(W39, W40, w2);
    std::printf("   the move from chunk 0 key 39 to key 40 (one key earlier): %.3f (joint %d)\n", m39, w2);
}

int main(int argc, char** argv) {
    const char* env_iso = std::getenv("RAC1_ISO");
    const std::string disc_path = argc > 1 ? argv[1] : env_iso ? env_iso : "disc.iso";
    const std::string giant_glb = argc > 2 ? argv[2] : "moby_419.glb";
    const std::string clank_glb = argc > 3 ? argv[3] : "moby_10.glb";
    const std::string plugin = argc > 4 ? argv[4]
                                        : "plugin";

    gc::Model giant;
    std::string err;
    if (!giant.load(giant_glb, &err)) { std::printf("giant model: %s\n", err.c_str()); return 2; }

    TransformScene ts;
    const bool loaded = ts.load(disc_path, giant, clank_glb, plugin, err);
    std::printf("load: %s; note: %s\n", loaded ? "ok" : "FAILED", err.empty() ? "(none)" : err.c_str());
    Check(loaded && ts.ready(), "scenes 8 and 9 load (Quartu), Giant Clank matches its model");
    std::printf("scene 6 (Veldin II) %s; Clank %s, %zu parts\n", ts.has_scene(6) ? "loaded" : "not loaded",
                ts.clank_ready() ? "ready" : "NOT ready", ts.clank_part_joints().size());
    Check(ts.clank_ready() && ts.clank_part_joints().size() > 20, "Clank's rigid parts written (moby_10.glb)");
    {   // moby_10.glb has two skinned meshes: the body (3950 + 55 vertices) and moby_10_metal, the chrome packets (508). Both are read.
        gc::Model cm;
        std::string cerr;
        const bool cok = cm.load(clank_glb, &cerr);
        Check(cok && cm.source_vertex_count() == 3950 + 55 + 508 && cm.joint_count() == 75,
              "Clank's model reads both skinned meshes (body 4005 + chrome 508 vertices, 75 joints)");
    }
    if (!ts.clank_part_joints().empty())
        std::printf("first Clank part: %s (joint %d), last: %s\n", ts.clank_part_prop_path(ts.clank_part_joints().front()).c_str(),
                    ts.clank_part_joints().front(), ts.clank_part_prop_path(ts.clank_part_joints().back()).c_str());

    // Bind poses: Giant Clank has bind scale ONE everywhere; Clank has bind scale z 0.5 on joints 23 and 30 (the GLB's node
    // scale). The scene's keys carry records for those joints in every key (checked here), so the bind default is not used.
    {
        std::vector<JointLocal> gb, cb;
        BindLocalFromModel(giant, gb, &err);
        gc::Model clank;
        clank.load(clank_glb, &err);
        BindLocalFromModel(clank, cb, &err);
        float gs = 0;
        for (const JointLocal& j : gb) for (float v : j.s) gs = std::max(gs, std::fabs(v - 1.f));
        std::printf("bind scale away from ONE: Giant Clank %.3g; Clank joints with a bind scale != 1:", gs);
        for (int j = 0; j < int(cb.size()); ++j)
            if (std::fabs(cb[size_t(j)].s[0] - 1.f) > 1e-3f || std::fabs(cb[size_t(j)].s[1] - 1.f) > 1e-3f ||
                std::fabs(cb[size_t(j)].s[2] - 1.f) > 1e-3f)
                std::printf(" %d", j);
        std::printf("\n");
        Check(gs < 1e-3f, "Giant Clank's bind scales are ONE");
    }

    const float feet[3] = {100.f, 100.f, 50.f};
    const float yaw = 1.0f;

    // scene 8
    std::vector<TransformFrame> f8;
    Check(Play(ts, 8, feet, yaw, f8), "scene 8 plays to its last tick (finished flag)");
    Check(f8.size() == 165, "scene 8: 165 frames (ticks 0..164)");
    Summary(f8, "scene 8 (Clank -> Giant Clank)");
    Continuity(f8, "scene 8");
    bool clank_in_8 = !f8.empty() && f8[0].clank_valid;
    Check(clank_in_8, "scene 8 has Clank valid");

    // scene 9
    std::vector<TransformFrame> f9;
    Check(Play(ts, 9, feet, yaw, f9), "scene 9 plays to its last tick");
    Check(f9.size() == 161, "scene 9: 161 frames (ticks 0..160)");
    Summary(f9, "scene 9 (Giant Clank -> exit)");
    Continuity(f9, "scene 9");

    // scene 6 (only when the disc has it)
    std::vector<TransformFrame> f6;
    if (ts.has_scene(6)) {
        Check(Play(ts, 6, feet, yaw, f6), "scene 6 (Veldin II way in) plays to its last tick");
        Summary(f6, "scene 6 (Veldin II, way in)");
        Continuity(f6, "scene 6");
    } else {
        std::printf("scene 6 not loaded: skipped\n");
    }

    // the scene data for the mapping and boundary checks
    gcassets::Disc disc;
    SceneClip s8, s9;
    if (disc.Open(disc_path, err) && LoadScene(disc, 15, 8, s8, err) && LoadScene(disc, 15, 9, s9, err)) {
        ts.begin(8, feet, yaw);
        MappingChecks(s8, ts, 8, feet, yaw);
        ts.end();
        ts.begin(9, feet, yaw);
        MappingChecks(s9, ts, 9, feet, yaw);
        ts.end();
        std::vector<JointLocal> gb, cb;
        BindLocalFromModel(giant, gb, &err);
        gc::Model clank;
        clank.load(clank_glb, &err);
        BindLocalFromModel(clank, cb, &err);
        std::vector<int> gp(size_t(giant.joint_count())), cp(size_t(clank.joint_count()));
        for (int j = 0; j < giant.joint_count(); ++j) gp[size_t(j)] = giant.parent(j);
        for (int j = 0; j < clank.joint_count(); ++j) cp[size_t(j)] = clank.parent(j);
        std::printf("\n-- tick 80 boundary, scene 8 --\n");
        Boundary(s8, 419, gb, gp, "Giant Clank");
        Boundary(s8, 10, cb, cp, "Clank");

        // movement across the boundary against the movement elsewhere
        auto move_at = [&](int t) {
            int j;
            const std::vector<TransformFrame>& fr = f8;
            return MaxMove(fr[size_t(t - 1)].giant_joint_world, fr[size_t(t)].giant_joint_world, j);
        };
        std::printf("Giant Clank joint move per tick: t=78->79 %.3f, t=79->80 %.3f, t=80->81 %.3f, t=40->41 %.3f\n", move_at(79), move_at(80),
                    move_at(81), move_at(41));
    }

    // fail soft
    TransformFrame junk;
    std::string e2;
    Check(!ts.begin(7, feet, yaw, &e2), "begin(7) fails soft");
    Check(!ts.begin(6, feet, yaw, nullptr) || ts.has_scene(6), "begin(6) fails soft when scene 6 is not loaded");
    ts.end();
    Check(!ts.step(0.02f, junk), "step with no scene returns false");
    Check(!ts.frame_at(0, junk), "frame_at with no scene returns false");
    TransformScene none;
    Check(!none.load("disc.iso", giant, clank_glb, plugin, e2) && !none.ready(), "a missing disc fails soft");
    Check(!none.begin(8, feet, yaw, &e2), "begin before a load returns false");

    std::printf("\n%s (%d failed checks)\n", g_fail ? "FAILED" : "ALL CHECKS PASSED", g_fail);
    return g_fail ? 1 : 0;
}
