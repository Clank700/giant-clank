// See transform_scene.hpp. The scene data and the joint evaluation are scene_clip's (tested by tests/scene_clip_test.cpp);
// the Clank parts are gc::build_rider_parts (the same rigid-part writer Ratchet's rider uses).
#include "transform_scene.hpp"

#include <algorithm>
#include <cmath>
#include <chrono>
#include <cstdio>
#include <filesystem>
#include <fstream>
#include <map>
#include <unordered_map>

#include "assets/disc.hpp"
#include "rider_model.hpp"

namespace gcmod {
namespace {

constexpr int kClassGiant = 419;
constexpr int kClassClank = 10;
constexpr float kBindTolerance = 1e-3f;  // bind local TRS must reproduce the model's bind world (no root base to lose)

// Rotation about world Z by angle `a` (radians), applied to a vector.
struct Rz {
    double c, s;
    explicit Rz(double a) : c(std::cos(a)), s(std::sin(a)) {}
    void apply(const float v[3], float o[3]) const {
        const double x = v[0], y = v[1];
        o[0] = float(c * x - s * y);
        o[1] = float(s * x + c * y);
        o[2] = v[2];
    }
};

// Largest element difference between the model's bind world matrices and the bind TRS rebuilt through `parent`.
float BindError(const gc::Model& m, const std::vector<JointLocal>& bind, const std::vector<int>& parent) {
    std::vector<gc::Mat4> w;
    LocalsToWorld(parent, bind, w);
    float worst = 0;
    for (int j = 0; j < m.joint_count() && j < int(w.size()); ++j)
        for (int k = 0; k < 16; ++k) worst = std::max(worst, std::fabs(w[size_t(j)][size_t(k)] - m.bind_world(j)[size_t(k)]));
    return worst;
}

std::vector<int> ParentsOf(const gc::Model& m) {
    std::vector<int> p(size_t(m.joint_count()));
    for (int j = 0; j < m.joint_count(); ++j) p[size_t(j)] = m.parent(j);
    return p;
}

bool IsFinite(const float* v, int n) {
    for (int i = 0; i < n; ++i)
        if (!std::isfinite(v[i])) return false;
    return true;
}

}  // namespace

struct TransformScene::Impl {
    // slot 0: scene 8 (level 15), slot 1: scene 9 (level 15), slot 2: scene 6 (level 18)
    SceneClip scenes[3];
    bool ok[3] = {false, false, false};
    float scene_yaw[3] = {kQuartuGiantYaw, kQuartuGiantYaw, kVeldinGiantYaw};

    std::vector<JointLocal> giant_bind;
    std::vector<int> giant_parent;

    const gc::Model* giant_model = nullptr;   // the caller's model (lives as long as this object is used)
    std::unique_ptr<gc::Model> clank;
    std::vector<JointLocal> clank_bind;
    std::vector<int> clank_parent;
    std::vector<int> clank_joints;  // part joints written
    bool clank_ok = false;

    // the active scene
    int act = -1;
    bool done = false;
    double elapsed = 0.0;
    float hero[3] = {0, 0, 0};
    float hero_yaw = 0.0f;

    // Both actors' model-space joint worlds at a tick (no hero mapping). clank stays empty without a usable Clank in the scene.
    bool Joints(int slot, int tick, std::vector<gc::Mat4>& giant, std::vector<gc::Mat4>& clank) const {
        const SceneClip& s = scenes[slot];
        if (!ok[slot] || tick < 0 || tick > s.end_tick) return false;
        std::vector<JointLocal> local;
        if (!PoseLocalAt(s, kClassGiant, tick, giant_bind, local)) return false;
        LocalsToWorld(giant_parent, local, giant);
        clank.clear();
        if (clank_ok && s.clank10.present && s.clank10.joints == int(clank_bind.size())) {
            std::vector<JointLocal> local10;
            if (PoseLocalAt(s, kClassClank, tick, clank_bind, local10) && int(local10.size()) == int(clank_parent.size()))
                LocalsToWorld(clank_parent, local10, clank);
        }
        return true;
    }

    // Frame at a tick of a loaded slot. False when the tick is outside the scene or the data is missing.
    bool Fill(int slot, int tick, TransformFrame& out) const {
        const SceneClip& s = scenes[slot];
        if (tick < 0 || tick > s.end_tick) return false;
        out.tick = tick;
        out.finished = tick >= s.end_tick;
        const Rz rot(double(hero_yaw) - double(scene_yaw[slot]));  // Dt

        // the scene's Giant Clank track point A(t): the mapping's fixed point in the scene
        float A[3];
        if (!PositionAt(s, kClassGiant, tick, A)) return false;

        // Giant Clank: the scene's own pose, model space
        std::vector<JointLocal> local;
        if (!PoseLocalAt(s, kClassGiant, tick, giant_bind, local)) return false;
        LocalsToWorld(giant_parent, local, out.giant_joint_world);

        // camera: eye mapped as a point, the rows as directions
        SceneCam cam{};
        out.camera_valid = CameraAt(s, tick, cam);
        out.camera.size = sizeof out.camera;
        if (out.camera_valid) {
            const float d[3] = {cam.eye[0] - A[0], cam.eye[1] - A[1], cam.eye[2] - A[2]};
            float r[3];
            rot.apply(d, r);
            for (int i = 0; i < 3; ++i) out.camera.eye[i] = hero[i] + r[i];
            rot.apply(cam.forward, out.camera.forward);
            rot.apply(cam.left, out.camera.left);
            rot.apply(cam.up, out.camera.up);
            out.tan_half_fov = cam.tan_half_fov;
            if (!IsFinite(out.camera.eye, 3) || !IsFinite(out.camera.forward, 3) || !IsFinite(out.camera.left, 3) ||
                !IsFinite(out.camera.up, 3))
                out.camera_valid = false;
        }

        // Clank (class 10): its joints in model space, its origin mapped like the camera's eye
        out.clank_valid = false;
        out.clank_joint_world.clear();
        if (clank_ok && s.clank10.present && s.clank10.joints == int(clank_bind.size())) {
            std::vector<JointLocal> local10;
            float P[3];
            if (PoseLocalAt(s, kClassClank, tick, clank_bind, local10) && PositionAt(s, kClassClank, tick, P) &&
                int(local10.size()) == int(clank_parent.size())) {
                LocalsToWorld(clank_parent, local10, out.clank_joint_world);
                const float d[3] = {P[0] - A[0], P[1] - A[1], P[2] - A[2]};
                float r[3];
                rot.apply(d, r);
                for (int i = 0; i < 3; ++i) out.clank_origin[i] = hero[i] + r[i];
                out.clank_valid = IsFinite(out.clank_origin, 3);
            }
        }
        if (!out.clank_valid) out.clank_joint_world.clear();

        for (int i = 0; i < 3; ++i) out.giant_origin[i] = hero[i];
        out.models_yaw = hero_yaw;
        return true;
    }
};

TransformScene::TransformScene() : d_(std::make_unique<Impl>()) {}
TransformScene::~TransformScene() = default;

bool TransformScene::load(const std::string& disc_path, const gc::Model& giant, const std::string& clank_glb,
                          const std::string& plugin_dir, std::string& err) {
    try {
        Impl& d = *d_;
        d = Impl();
        err.clear();
        gcassets::Disc disc;
        if (!disc.Open(disc_path, err)) return false;

        d.giant_model = &giant;
        // Giant Clank: the bind pose and parents of the caller's model (the scene's class 419 must match its joints)
        if (!BindLocalFromModel(giant, d.giant_bind, &err)) return false;
        d.giant_parent = ParentsOf(giant);
        if (BindError(giant, d.giant_bind, d.giant_parent) > kBindTolerance) {
            err = "Giant Clank's bind pose does not rebuild from its local transforms (a non-joint parent above a root)";
            return false;
        }

        // scenes 8 and 9 (Quartu) are required; scene 6 (Veldin II) is optional
        const struct {
            uint32_t level, scene;
            int slot;
        } want[] = {{15, 8, 0}, {15, 9, 1}, {18, 6, 2}};
        for (const auto& w : want) {
            std::string e;
            SceneClip& s = d.scenes[w.slot];
            const bool read = LoadScene(disc, w.level, w.scene, s, e);
            const bool giant_ok = read && s.giant.present && s.giant.joints == giant.joint_count();
            d.ok[w.slot] = giant_ok;
            if (!giant_ok) {
                const std::string why = read ? "its Giant Clank does not match the model" : e;
                if (w.slot < 2) {
                    err = "scene " + std::to_string(w.scene) + " of level " + std::to_string(w.level) + ": " + why;
                    return false;
                }
                err += (err.empty() ? "" : "; ") + std::string("scene 6 (Veldin II) not used: ") + why;
            }
        }

        // Clank: its model's bind pose, and its rigid parts for the mod to prop_create
        std::string ce;
        d.clank = std::make_unique<gc::Model>();
        if (!d.clank->load(clank_glb, &ce)) {
            err += (err.empty() ? "" : "; ") + std::string("Clank not used: ") + ce;
            return true;
        }
        if (!BindLocalFromModel(*d.clank, d.clank_bind, &ce)) {
            err += (err.empty() ? "" : "; ") + std::string("Clank not used: ") + ce;
            return true;
        }
        d.clank_parent = ParentsOf(*d.clank);
        if (BindError(*d.clank, d.clank_bind, d.clank_parent) > kBindTolerance) {
            err += (err.empty() ? "" : "; ") + std::string("Clank not used: bind pose does not rebuild (a non-joint parent above a root)");
            return true;
        }
        const std::filesystem::path out = std::filesystem::u8path(plugin_dir) / "gc" / "clank10" / "mobys";
        gc::RiderStats st;
        if (!gc::build_rider_parts(clank_glb, out.string(), d.clank_joints, ce, &st, 0) || d.clank_joints.empty()) {
            err += (err.empty() ? "" : "; ") + std::string("Clank not used: parts not written: ") + ce;
            return true;
        }
        d.clank_ok = true;
        return true;
    } catch (...) {
        err = "transform_scene: load failed (exception)";
        return false;
    }
}

bool TransformScene::ready() const { return d_->ok[0] && d_->ok[1]; }

bool TransformScene::has_scene(int scene) const {
    const int slot = scene == 8 ? 0 : scene == 9 ? 1 : scene == 6 ? 2 : -1;
    return slot >= 0 && d_->ok[slot];
}

std::uint32_t TransformScene::speech_sector(int scene, int language) const {
    const int slot = scene == 8 ? 0 : scene == 9 ? 1 : scene == 6 ? 2 : -1;
    if (slot < 0 || !d_->ok[slot]) return 0;
    const auto& speech = d_->scenes[slot].speech_sectors;
    return language >= 0 && language < 6 && speech[language] ? speech[language] : speech[0];
}

bool TransformScene::clank_ready() const { return d_->clank_ok; }

const std::vector<int>& TransformScene::clank_part_joints() const { return d_->clank_joints; }

const gc::Model* TransformScene::clank_model() const { return d_->clank_ok ? d_->clank.get() : nullptr; }

std::string TransformScene::clank_part_prop_path(int joint) const {
    char path[80];
    std::snprintf(path, sizeof path, "gc/clank10/mobys/part_%03d.glb", joint);
    return path;
}

bool TransformScene::begin(int scene, const float hero_feet[3], float hero_yaw, std::string* err) {
    try {
        const int slot = scene == 8 ? 0 : scene == 9 ? 1 : scene == 6 ? 2 : -1;
        if (slot < 0 || !d_->ok[slot]) {
            if (err) *err = "scene " + std::to_string(scene) + " is not loaded";
            return false;
        }
        Impl& d = *d_;
        d.act = slot;
        d.done = false;
        d.elapsed = 0.0;
        set_hero(hero_feet, hero_yaw);
        return true;
    } catch (...) {
        if (err) *err = "begin failed (exception)";
        return false;
    }
}

void TransformScene::set_hero(const float hero_feet[3], float hero_yaw) {
    Impl& d = *d_;
    for (int i = 0; i < 3; ++i) d.hero[i] = hero_feet[i];
    d.hero_yaw = hero_yaw;
}

void TransformScene::end() {
    d_->act = -1;
    d_->done = false;
}

bool TransformScene::active() const { return d_->act >= 0 && !d_->done; }

int TransformScene::active_scene() const {
    const int act = d_->act;
    return act == 0 ? 8 : act == 1 ? 9 : act == 2 ? 6 : 0;
}

int TransformScene::end_tick() const { return d_->act >= 0 ? d_->scenes[d_->act].end_tick : 0; }

bool TransformScene::step(float dt_seconds, TransformFrame& out) {
    try {
        Impl& d = *d_;
        if (d.act < 0 || d.done) return false;
        const int end = d.scenes[d.act].end_tick;
        // 0.01 tick of tolerance: 0.02 s accumulated in float falls a hair short of each whole tick (164 steps = 163.9999 ticks)
        int tick = int(std::floor(d.elapsed * g_scene_ticks_per_second + 0.01));
        tick = std::min(std::max(tick, 0), end);
        if (!d.Fill(d.act, tick, out)) return false;
        if (tick >= end) d.done = true;  // the last tick is reported; the next call returns false
        if (dt_seconds > 0) d.elapsed += dt_seconds;
        return true;
    } catch (...) {
        return false;
    }
}

bool TransformScene::frame_at(int tick, TransformFrame& out) const {
    try {
        const Impl& d = *d_;
        if (d.act < 0) return false;
        return d.Fill(d.act, tick, out);
    } catch (...) {
        return false;
    }
}

// ---------- baked scenes (exact skinning) ----------
bool TransformScene::joints_at(int scene, int tick, std::vector<gc::Mat4>& giant, std::vector<gc::Mat4>& clank) const {
    try {
        const int slot = scene == 8 ? 0 : scene == 9 ? 1 : scene == 6 ? 2 : -1;
        return slot >= 0 && d_->Joints(slot, tick, giant, clank);
    } catch (...) {
        return false;
    }
}

std::string TransformScene::baked_file_name(int scene, bool giant, int tick) {
    char b[64];
    std::snprintf(b, sizeof b, "s%d_%s_%d.glb", scene, giant ? "giant" : "clank", tick);
    return b;
}

bool TransformScene::read_baked_index(const std::string& out_dir, int scene, bool giant, std::vector<int>& rep) {
    rep.clear();
    char b[48];
    std::snprintf(b, sizeof b, "s%d_%s.idx", scene, giant ? "giant" : "clank");
    std::ifstream in(std::filesystem::u8path(out_dir) / b);
    int n = 0;
    if (!(in >> n) || n <= 0 || n > 100000) return false;
    for (int i = 0; i < n; ++i) {
        int r = -1;
        if (!(in >> r) || r < 0 || r >= n) { rep.clear(); return false; }
        rep.push_back(r);
    }
    for (int i = 0; i < n; ++i)
        if (rep[std::size_t(rep[std::size_t(i)])] != rep[std::size_t(i)]) { rep.clear(); return false; }   // every entry names a tick that has a file itself
    return true;
}

bool TransformScene::bake_scene(int scene, const std::string& out_dir, const std::string& textures_src, const std::atomic<bool>* stop,
                                BakeStats& st, std::string& err, int step) const {
    namespace fs = std::filesystem;
    using Clock = std::chrono::steady_clock;
    try {
        const Impl& d = *d_;
        const int slot = scene == 8 ? 0 : scene == 9 ? 1 : scene == 6 ? 2 : -1;
        if (slot < 0 || !d.ok[slot] || !d.giant_model) { err = "scene " + std::to_string(scene) + " is not loaded"; return false; }
        const SceneClip& s = d.scenes[slot];
        const fs::path dir = fs::u8path(out_dir);
        std::error_code ec;
        fs::create_directories(dir, ec);
        fs::create_directories(dir.parent_path() / "textures", ec);
        if (ec) { err = "cannot create " + out_dir + ": " + ec.message(); return false; }

        struct Actor { const gc::Model* m; bool giant; };
        std::vector<Actor> actors{{d.giant_model, true}};
        if (d.clank_ok && s.clank10.present && s.clank10.joints == int(d.clank_bind.size())) actors.push_back({d.clank.get(), false});

        // the textures the models name (uri "../textures/<name>"), and each actor's shared static buffer
        const fs::path tsrc = fs::u8path(textures_src);
        for (const Actor& a : actors) {
            for (const std::string& uri : a.m->texture_uris()) {
                const std::string key = "../textures/";
                if (uri.compare(0, key.size(), key) != 0) { err = "texture uri not under ../textures/: " + uri; return false; }
                const std::string name = uri.substr(key.size());
                const fs::path to = dir.parent_path() / "textures" / fs::u8path(name);
                if (fs::exists(to, ec)) continue;
                fs::copy_file(tsrc / fs::u8path(name), to, fs::copy_options::overwrite_existing, ec);
                if (ec) { err = "cannot copy the texture " + name + ": " + ec.message(); return false; }
            }
            const std::string sname = std::string(a.giant ? "giant" : "clank") + "_static.bin";
            const fs::path sp = dir / sname;
            if (!fs::exists(sp, ec)) {
                const fs::path tmp = dir / (sname + ".tmp");
                std::string e;
                if (!a.m->write_posed_static(tmp.string(), &e)) { err = e; return false; }
                st.bytes += fs::file_size(tmp, ec);
                fs::rename(tmp, sp, ec);
                if (ec) { err = "cannot rename " + tmp.string() + ": " + ec.message(); return false; }
            }
        }

        std::vector<std::vector<int>> rep(actors.size());
        std::vector<std::unordered_map<std::uint64_t, int>> seen(actors.size());
        std::vector<gc::Mat4> gw, cw;
        std::vector<float> pos, nrm;
        if (step < 1) step = 1;
        for (int tick = 0; tick <= s.end_tick; ++tick) {
            if (stop && stop->load()) { err = "stopped"; return false; }
            if (tick % step != 0) { for (auto& r : rep) r.push_back(-1); continue; }   // (filled in below)
            if (!d.Joints(slot, tick, gw, cw)) { err = "no pose at tick " + std::to_string(tick); return false; }
            for (std::size_t ai = 0; ai < actors.size(); ++ai) {
                const Actor& a = actors[ai];
                const auto t0 = Clock::now();
                if (!a.m->skin(a.giant ? gw : cw, pos, nrm)) { err = "skin failed at tick " + std::to_string(tick); return false; }
                const std::uint64_t fp = gc::Model::fingerprint(pos, nrm);
                const auto t1 = Clock::now();
                st.skin_ms += std::chrono::duration<double, std::milli>(t1 - t0).count();
                ++st.ticks;
                auto it = seen[ai].find(fp);
                if (it != seen[ai].end()) {
                    rep[ai].push_back(it->second);
                    ++st.duplicates;
                    continue;
                }
                seen[ai].emplace(fp, tick);
                rep[ai].push_back(tick);
                const std::string name = baked_file_name(scene, a.giant, tick);
                const fs::path tmp = dir / (name + ".tmp");
                std::string e;
                if (!a.m->write_posed(tmp.string(), pos, nrm, std::string(a.giant ? "giant" : "clank") + "_static.bin", &e)) {
                    fs::remove(tmp, ec);
                    err = e;
                    return false;
                }
                const std::uint64_t sz = fs::file_size(tmp, ec);
                fs::rename(tmp, dir / name, ec);
                if (ec) { err = "cannot rename " + tmp.string() + ": " + ec.message(); return false; }
                st.bytes += sz;
                ++st.files;
                st.write_ms += std::chrono::duration<double, std::milli>(Clock::now() - t1).count();
            }
        }
        // a tick that was not baked (step > 1) shows the nearest baked one (a tie: the later)
        for (auto& r : rep) {
            int last_key = 0;
            for (int t = 0; t < int(r.size()); ++t) if (r[std::size_t(t)] >= 0) last_key = t;
            for (int t = 0; t < int(r.size()); ++t)
                if (r[std::size_t(t)] < 0) r[std::size_t(t)] = r[std::size_t(std::min(((t + step / 2) / step) * step, last_key))];
        }
        // the indices, last: an actor's index exists only when all its files do
        for (std::size_t ai = 0; ai < actors.size(); ++ai) {
            char b[48];
            std::snprintf(b, sizeof b, "s%d_%s.idx", scene, actors[ai].giant ? "giant" : "clank");
            const fs::path tmp = dir / (std::string(b) + ".tmp");
            {
                std::ofstream o(tmp);
                o << rep[ai].size() << "\n";
                for (std::size_t t = 0; t < rep[ai].size(); ++t) o << rep[ai][t] << ((t + 1) % 20 == 0 ? "\n" : " ");
                o << "\n";
                o.flush();
                if (!o) { err = "cannot write " + tmp.string(); return false; }
            }
            fs::rename(tmp, dir / b, ec);
            if (ec) { err = "cannot rename " + tmp.string() + ": " + ec.message(); return false; }
        }
        return true;
    } catch (const std::exception& e) {
        err = std::string("bake failed: ") + e.what();
        return false;
    } catch (...) {
        err = "bake failed (exception)";
        return false;
    }
}

}  // namespace gcmod
