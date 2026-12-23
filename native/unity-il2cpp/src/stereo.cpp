// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "stereo.h"

#include <Windows.h>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <utility>

#include <cameraunlock/logging/file_log.h>

#include "feature_log.h"
#include "frame_hooks.h"
#include "stereo_layers.h"
#include "ui_blend.h"
#include "vector3.h"

namespace uht::unity {
namespace {

namespace log = ::cameraunlock::logging;
using Step = StereoPictures::Step;

// A camera that draws the UI layer (5) alone.
constexpr int kUiLayerOnly = 1 << 5;
// UniversalAdditionalCameraData's CameraRenderType.Overlay.
constexpr int kUrpOverlay = 1;
// How often the game's player loop is looked at while the frame's end does not come.
constexpr unsigned long long kWatchEveryMs = 1000;

template <class T>
T& FieldIn(const il::Api& api, il::Object* o, il::Field* f) {
    return *reinterpret_cast<T*>(reinterpret_cast<char*>(o) + api.field_get_offset(f));
}

bool Same(const Vector3& a, const Vector3& b) { return a.x == b.x && a.y == b.y && a.z == b.z; }

}  // namespace

std::unique_ptr<Stereo> Stereo::Create(Runtime& rt, Engine& engine, const profile::Stereo& section, const std::string& renderer,
                                       const std::string& pipeline) {
    std::string why;
    std::unique_ptr<Stereo> made;
    if (section.off) {
        why = *section.off;
    } else {
        try {
            StereoEngine calls(rt, engine);
            RequireFrameEnds(rt, !pipeline.empty());
            if (calls.Missing().empty()) {
                made.reset(new Stereo(rt, engine, std::move(calls), section.screenM, renderer, pipeline));
                why = made->pictures_.Refused();
                if (!why.empty()) made.reset();
            } else {
                why = "this game's build has no " + calls.Missing();
            }
        } catch (const std::exception& e) {
            why = e.what();
        } catch (const Il2CppExceptionWrapper& w) {
            why = "a UnityEngine call threw " + il::Describe(static_cast<il::Object*>(w.ex));
        }
    }
    if (made) feature::On("stereo");
    else feature::Off("stereo", why);
    return made;
}

Stereo::Stereo(Runtime& rt, Engine& engine, StereoEngine calls, double screenM, const std::string& renderer, const std::string& pipeline)
    : rt_(rt),
      engine_(engine),
      calls_(std::move(calls)),
      pictures_(rt, calls_, renderer),
      screenM_(screenM),
      scriptable_(!pipeline.empty()),
      hdrp_(pipeline.find("HDRenderPipeline") != std::string::npos) {
    if (!scriptable_) return;
    if (il::Class* features = rt.Find("UnityEngine.Rendering.SupportedRenderingFeatures")) {
        drawsUi_ = rt.FieldOf(features, "<rendersUIOverlay>k__BackingField", false);
        if (drawsUi_) features_ = rt.RequireMethod(features, "get_active", {}, true);
    }
    cameraData_ = rt.Find("UnityEngine.Rendering.Universal.UniversalAdditionalCameraData");
    if (cameraData_) cameraKind_ = rt.FieldOf(cameraData_, "m_CameraType", false);
    if (!cameraKind_) return;
    cameraStack_ = rt.FieldOf(cameraData_, "m_Cameras", false);
    if (cameraStack_)
        emitCanvases_ = StaticMember::Find(rt, rt.Find("UnityEngine.Rendering.ScriptableRenderContext"), "EmitGeometryForCamera", {"UnityEngine.Camera"},
                                           "UnityEngine.Rendering.ScriptableRenderContext::EmitGeometryForCamera");
    if (!emitCanvases_) log::Line("3d: this Unity cannot give a stacked camera its canvases again, so what they show is in the left eye alone");
}

bool Stereo::Ready(const std::function<void()>& start) {
    if (!started_) {
        started_ = true;
        start();
        pictures_.HudWrites({calls_.Linear(), UiAlphaSquared(rt_)});
        if (scriptable_) WatchPipelineEnd(rt_);
        pictures_.Show();
    }
    if (MayBegin(engine_.FrameCount(), lateUpdatedIn_, drawnIn_)) return true;
    // The first frame, or a game that has set a player loop of its own since.
    if (GetTickCount64() < watchAgain_) return false;
    watchAgain_ = GetTickCount64() + kWatchEveryMs;
    if (!WatchLoop(rt_)) return false;
    if (!std::exchange(watched_, true)) log::Line("hook: the player loop, after the scripts' LateUpdate and after PostLateUpdate.FinishFrameRendering");
    else if (!std::exchange(saidPutBack_, true)) log::Line("3d: the game has set a player loop of its own, so 3D's places in it are put back");
    return false;
}

void Stereo::LateUpdated() { lateUpdatedIn_ = engine_.FrameCount(); }

bool Stereo::Waits(int frame) { return !stopped_ && AwaitsLateUpdate(frame, lateUpdatedIn_, drawnIn_) && pictures_.Wanted(); }

void Stereo::BeginFrame(const std::function<void()>& start) {
    // The last frame's, where it never came to its end.
    GiveBack();
    tookLeft_ = false;
    slot_ = -1;
    std::optional<stereo::Plan> plan;
    if (!stopped_ && pictures_.Wanted() && Ready(start)) plan = pictures_.Begin(screenM_);
    if (!plan) {
        Off();
        if (!pictures_.Wanted()) pictures_.LetGo();
        return;
    }
    slot_ = plan->slot;
    plan_ = *plan;
    Collect();
    if (!scriptable_ && onePicture_) RaiseHud();
    const StereoLayers layers = StereoLayers::Of(depths_, flat_);
    // A scriptable pipeline draws the HUD's cameras into the scene's picture.
    scene_ = layers.scene == 0 || !scriptable_ ? layers.scene : cameras_.size();
    if (!onePicture_) scene_ = 0;
    Say();
    if (scene_ == 0) {
        pictures_.Flat();
        Off();
        return;
    }
    if (!temporal_) temporal_ = std::make_unique<TemporalEffects>(rt_, engine_);
    temporal_->Hold(cameras_);
    if (scriptable_) TakePipelineUi();
    else pictures_.SplitAt(layers.splitDepth, {cameras_.begin() + static_cast<std::ptrdiff_t>(scene_), cameras_.end()});
}

void Stereo::AimAt(float x, float y, float distance) {
    if (On()) plan_.depth = pictures_.AimAt(slot_, x, y, distance);
}

// Which cameras are drawn for each eye, once for each such set: the first thing to know of a picture that is flat.
void Stereo::Say() {
    if (!said_.insert(scene_ * 1000 + cameras_.size()).second) return;
    std::string scene, hud;
    for (std::size_t i = 0; i < cameras_.size(); ++i) {
        std::string& to = i < scene_ ? scene : hud;
        to += (to.empty() ? "" : ", ") + engine_.Name(cameras_[i]) + (flat_[i] ? " (flat)" : "");
    }
    if (scene_ == 0)
        log::Line("3d: the cameras draw no one scene across the screen, so the picture is flat; of %zu: %s", cameras_.size(), hud.c_str());
    else
        log::Line("3d: drawn for each eye: %s; the HUD's: %s", scene.c_str(), hud.empty() ? "none" : hud.c_str());
}

void Stereo::Off() {
    slot_ = -1;
    pictures_.Rest();
}

// What the game has for itself between two frames.
void Stereo::GiveBack() {
    if (temporal_) temporal_->Release();
    if (std::exchange(tookUi_, false)) FieldIn<bool>(rt_.Api(), Call<il::Object*>(features_), drawsUi_) = true;
    for (const Raised& r : raised_)
        if (!rt_.Destroyed(r.cam) && calls_.Depth(r.cam) == r.over) calls_.SetDepth(r.cam, r.depth);
    raised_.clear();
    pictures_.GiveBack();
}

// Before each camera draws as well: URP takes them back every time it is asked to render.
void Stereo::TakePipelineUi() {
    if (!drawsUi_) return;
    bool& draws = FieldIn<bool>(rt_.Api(), Call<il::Object*>(features_), drawsUi_);
    if (!draws) return;
    draws = false;
    tookUi_ = true;
}

void Stereo::Collect() {
    cameras_.clear();
    depths_.clear();
    flat_.clear();
    views_.clear();
    for (il::Object* c : calls_.Cameras(camerasHold_)) {
        if (pictures_.Splits(c) || !calls_.ToScreen(c)) continue;
        const float depth = calls_.Depth(c);
        std::ptrdiff_t at = std::ssize(cameras_);
        while (at > 0 && depths_[at - 1] > depth) --at;
        const bool flat = engine_.Orthographic(c) || calls_.CullingMask(c) == kUiLayerOnly;
        cameras_.insert(cameras_.begin() + at, c);
        depths_.insert(depths_.begin() + at, depth);
        flat_.insert(flat_.begin() + at, flat);
        if (!flat) views_.push_back(calls_.Rect(c));
    }
    onePicture_ = OnePicture(views_);
}

void Stereo::RaiseHud() {
    float over = 0;
    for (std::ptrdiff_t at; (at = HudUnderScene(depths_, flat_, over)) >= 0;) {
        il::Object* c = cameras_[static_cast<std::size_t>(at)];
        raised_.push_back({c, depths_[static_cast<std::size_t>(at)], over, GcHold(rt_.Api(), c)});
        calls_.SetDepth(c, over);
        cameras_.erase(cameras_.begin() + at);
        depths_.erase(depths_.begin() + at);
        flat_.erase(flat_.begin() + at);
        std::ptrdiff_t to = std::ssize(depths_);
        while (depths_[static_cast<std::size_t>(to - 1)] > over) --to;
        cameras_.insert(cameras_.begin() + to, c);
        depths_.insert(depths_.begin() + to, over);
        flat_.insert(flat_.begin() + to, true);
    }
}

void Stereo::BeforeCamera(il::Object* cam) {
    if (On() && scriptable_) TakePipelineUi();
    if (secondEye_ && !hdrp_ && !moved_) Move(cam);
}

void Stereo::AfterCamera(il::Object* cam) {
    if (!hdrp_ && moved_ && cam == moved_) PutBack();
    if (secondEye_ || !On() || !pictures_.Splits(cam)) return;
    pictures_.Take(Step::Left, slot_);
    tookLeft_ = true;
}

// Rounds of other cameras come too: a mirror's, a map's, ours of the second eye.
void Stereo::PipelineDrew(il::Object* cameras) {
    if (secondEye_ || !On() || tookLeft_) return;
    for (const Value& c : rt_.Items({cameras, cameras->klass})) {
        if (std::find(cameras_.begin(), cameras_.end(), c.object) == cameras_.end()) continue;
        pictures_.Take(Step::Left, slot_);
        tookLeft_ = true;
        return;
    }
}

void Stereo::FrameDrawn(const std::function<void()>& poseAgain) {
    drawnIn_ = engine_.FrameCount();
    if (On() && tookLeft_) DrawRight(poseAgain);
    else if (On()) pictures_.Flat();
    GiveBack();
    slot_ = -1;
}

void Stereo::DrawRight(const std::function<void()>& poseAgain) {
    pictures_.Take(Step::Hud, slot_);
    secondEye_ = true;
    if (!DrawAgain(poseAgain, [this] { RememberCameras(); }, [this] { return DrawCameras(); }, [this] { StandAsBefore(); })) return;
    secondEye_ = false;
    pictures_.Take(Step::Right, slot_);
}

void Stereo::RememberCameras() {
    before_.clear();
    paths_.clear();
    for (std::size_t i = 0; i < scene_; ++i) {
        il::Object* c = cameras_[i];
        if (rt_.Destroyed(c)) continue;
        il::Object* t = engine_.TransformOf(c);
        before_.push_back({t, calls_.LocalPosition(t), GcHold(rt_.Api(), t)});
        const int path = calls_.RenderingPath(c);
        if (!DrawsAside(hdrp_, path)) continue;
        paths_.push_back({c, path, GcHold(rt_.Api(), c)});
        calls_.SetRenderingPath(c, kPlayerSettings);
    }
}

// False when the backend failed in a camera's hooks, and stopped this with it.
bool Stereo::DrawCameras() {
    for (std::size_t i = 0; i < scene_; ++i) {
        il::Object* c = cameras_[i];
        if (rt_.Destroyed(c) || !calls_.ActiveAndEnabled(c) || DrawnWithAnother(c)) continue;
        if (hdrp_) Move(c);
        if (emitCanvases_) EmitStackedCanvases(c);
        calls_.Render(c);
        if (stopped_) return false;
        if (moved_) PutBack();
    }
    return true;
}

// For a camera that is not drawn after all they would still be there in the next frame, and be drawn twice.
void Stereo::EmitStackedCanvases(il::Object* base) {
    il::Object* data = engine_.ComponentOf(base, cameraData_);
    il::Object* stack = data ? FieldIn<il::Object*>(rt_.Api(), data, cameraStack_) : nullptr;
    if (!stack) return;
    for (const Value& c : rt_.Items({stack, stack->klass}))
        if (calls_.ActiveAndEnabled(c.object) && DrawnWithAnother(c.object)) emitCanvases_.Call<void>(c.object);
}

// What the game's own callbacks did about this extra picture leaves no trace.
void Stereo::StandAsBefore() {
    for (const Stood& b : before_)
        if (!rt_.Destroyed(b.transform)) calls_.SetLocalPosition(b.transform, b.local);
    before_.clear();
    for (const Path& p : paths_)
        if (!rt_.Destroyed(p.cam)) calls_.SetRenderingPath(p.cam, p.path);
    paths_.clear();
}

bool Stereo::DrawnWithAnother(il::Object* cam) {
    il::Object* data = cameraKind_ ? engine_.ComponentOf(cam, cameraData_) : nullptr;
    return data && FieldIn<int>(rt_.Api(), data, cameraKind_) == kUrpOverlay;
}

void Stereo::Move(il::Object* cam) {
    const std::ptrdiff_t at = std::find(cameras_.begin(), cameras_.end(), cam) - cameras_.begin();
    if (at >= static_cast<std::ptrdiff_t>(scene_)) return;
    const bool flat = engine_.Orthographic(cam);
    // A HUD camera that is drawn with the scene is held where the HUD is, and a background at the horizon.
    if (flat && !OverDepth(static_cast<std::size_t>(at))) return;
    MoveRight(cam, static_cast<float>(EyeMove(flat, calls_.Projection(cam).At(0, 0), calls_.Rect(cam).width, plan_.depth.horizon, plan_.depth.screen, plan_.hud)));
}

bool Stereo::OverDepth(std::size_t at) const {
    for (std::size_t i = 0; i < at; ++i)
        if (!flat_[i]) return true;
    return false;
}

// The transform is what the engine lights and fogs from, so it is moved, and what hangs under it (the gun in the
// player's hands) is held where it was. A camera under it that draws nothing by itself draws as part of its picture
// (Jump Space's held item), so that one goes along, and what hangs under it does not. A camera with a view matrix of
// its own does not follow its transform and has the move put into the matrix as well.
void Stereo::MoveRight(il::Object* cam, float move) {
    il::Object* t = engine_.TransformOf(cam);
    movedViews_.clear();
    under_.clear();
    // Each is held before anything else is asked for: that may allocate, and nothing else keeps them.
    for (il::Object* c : engine_.ComponentsInChildren(cam, engine_.CameraClass(), true))
        if (c == cam || std::find(cameras_.begin(), cameras_.end(), c) == cameras_.end()) movedViews_.push_back({c, GcHold(rt_.Api(), c)});
    std::vector<il::Object*> riders;
    std::vector<GcHold> holds;
    for (View& v : movedViews_) {
        v.was = calls_.View(v.cam);
        if (v.cam == cam) continue;
        riders.push_back(engine_.TransformOf(v.cam));
        holds.emplace_back(rt_.Api(), riders.back());
    }
    EachUnder(
        t, riders,
        [this](il::Object* parent, auto&& each) {
            for (int i = 0, n = calls_.ChildCount(parent); i < n; ++i) each(calls_.Child(parent, i));
        },
        [this](il::Object* transform, bool rides) {
            GcHold hold(rt_.Api(), transform);
            under_.push_back({transform, calls_.LocalPosition(transform), engine_.Position(transform), rides, std::move(hold)});
        });
    const Matrix4x4 view = calls_.View(cam);
    movedFrom_ = calls_.LocalPosition(t);
    const Vector3 stood = engine_.Position(t);
    moved_ = cam;
    engine_.SetPosition(t, Along(stood, {view.At(0, 0), view.At(0, 1), view.At(0, 2)}, move));
    movedTo_ = engine_.Position(t);
    along_ = Difference(movedTo_, stood);
    for (const Under& u : under_) engine_.SetPosition(u.transform, u.rides ? Sum(u.at, along_) : u.at);
    for (View& v : movedViews_) {
        if (!ViewStands(v.was, calls_.View(v.cam), along_)) continue;
        calls_.SetView(v.cam, ViewFrom(v.was, along_));
        v.set = calls_.View(v.cam);
    }
}

void Stereo::PutBack() {
    il::Object* cam = std::exchange(moved_, nullptr);
    if (!rt_.Destroyed(cam)) {
        il::Object* t = engine_.TransformOf(cam);
        const Vector3 at = engine_.Position(t);
        if (Same(at, movedTo_)) {
            calls_.SetLocalPosition(t, movedFrom_);
        } else {
            // The game has either put it back where it stood before the second eye, or taken off only a shake of its own.
            const auto before = std::find_if(before_.begin(), before_.end(), [t](const Stood& b) { return b.transform == t; });
            if (before != before_.end() && !Same(calls_.LocalPosition(t), before->local)) engine_.SetPosition(t, Difference(at, along_));
        }
    }
    for (const Under& u : under_)
        if (!rt_.Destroyed(u.transform)) calls_.SetLocalPosition(u.transform, u.local);
    under_.clear();
    for (const View& v : movedViews_) {
        if (!v.set || rt_.Destroyed(v.cam)) continue;
        const Matrix4x4 now = calls_.View(v.cam);
        if (std::memcmp(&now, &*v.set, sizeof(now)) == 0) calls_.SetView(v.cam, v.was);
    }
    movedViews_.clear();
}

void Stereo::Fail(const std::string& why) {
    if (stopped_) return;
    feature::Off("stereo", why);
    Stop();
}

void Stereo::Stop() {
    if (std::exchange(stopped_, true)) return;
    secondEye_ = false;
    // Runs inside a game call's handler, so what it throws would reach the game.
    const auto each = [](auto&& putBack) {
        try {
            putBack();
        } catch (...) {
            log::Line("3d: putting some of the game's cameras back threw as well; those stay as the last frame left them");
        }
    };
    each([this] { if (moved_) PutBack(); });
    // A pose that goes on for one camera at a time is still on that one, and comes off from where it is.
    before_.clear();
    each([this] { StandAsBefore(); });
    each([this] { GiveBack(); });
    each([this] { Off(); });
    each([this] { pictures_.LetGo(); });
}

}  // namespace uht::unity
