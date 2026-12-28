// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "vr.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstring>
#include <iterator>
#include <stdexcept>
#include <utility>

#include <cameraunlock/logging/file_log.h>

#include "frame_hooks.h"
#include "glass_cameras.h"
#include "stereo_layers.h"
#include "ui_blend.h"

namespace uht::unity {
namespace {

namespace log = ::cameraunlock::logging;

// Application.targetFrameRate for as quick as it goes, and no value a game would choose.
constexpr int kUnlimited = 32749;

bool Among(const std::vector<il::Object*>& cameras, il::Object* cam) { return std::ranges::find(cameras, cam) != cameras.end(); }

Matrix4x4 FromColumns(const std::array<float, 16>& columns) {
    Matrix4x4 m;
    std::memcpy(m.m, columns.data(), sizeof(m.m));
    return m;
}

}  // namespace

Vr::Vr(Runtime& rt, Engine& engine, Game game)
    : rt_(rt),
      engine_(engine),
      game_(std::move(game)),
      scriptable_(!game_.pipeline.empty()),
      hdrp_(game_.pipeline.find("HDRenderPipeline") != std::string::npos) {}

Matrix4x4 Vr::Lens(int eye, float nearPlane, float farPlane) const {
    return FromColumns(vr_frames::Projection(eye, nearPlane, farPlane));
}

Sight Vr::SightOf(bool hud, const Vector3& from, const Quaternion& level, float scale) const {
    return vr_frames::SightOf(hud, from, level, scale, static_cast<float>(calls_->ScreenWidth()) / static_cast<float>(calls_->ScreenHeight()));
}

bool Vr::LookIn(il::Object* cam, bool hud, const Vector3& from, const Quaternion& level, float scale) {
    if (Away() || projects_) return false;
    try {
        LookFrom(cam, hud, SightOf(hud, from, level, scale));
    } catch (...) {
        LookAway();
        throw;
    }
    lookAgain_ = [=, this] {
        // What the look was taken off for may have destroyed the camera.
        if (!rt_.Destroyed(cam)) LookIn(cam, hud, from, level, scale);
    };
    return true;
}

void Vr::LookFrom(il::Object* cam, bool hud, const Sight& s) {
    if (!hud) {
        const float nearPlane = engine_.NearClip(cam);
        looking_->Begin({cam}, {}, {}, {nearPlane, nearPlane});
        looking_->LookFrom({s.at, [edges = s.edges](float n, float f) { return FromColumns(vr::Projection(edges, n, f)); }, s.field, s.edges.right / s.edges.up, nullptr});
        return;
    }
    const CameraMatrices camera{*calls_, *vr_, cam};
    own_ = {};
    own_.Remember(camera);
    projects_ = cam;
    camera.SetView(WorldToCamera(s.at.position, s.at.rotation));
    OwnMatrices::LookThrough(camera, FromColumns(vr::Projection(s.edges, engine_.NearClip(cam), vr_->Far(cam))));
}

std::function<void()> Vr::LookAside() {
    std::function<void()> again = lookAgain_;
    if (again) LookAway();
    return again;
}

void Vr::LookAway() {
    lookAgain_ = nullptr;
    if (il::Object* const cam = std::exchange(projects_, nullptr)) {
        if (!rt_.Destroyed(cam)) own_.PutBack(CameraMatrices{*calls_, *vr_, cam});
        return;
    }
    looking_->End();
}

bool Vr::BeginFrame() {
    GivePaceBack();
    // The last frame's, where it never came to its end.
    if (holds_) GiveBack();
    const int now = failed_ ? -1 : vr_frames::Look(false, game_.centred, &seen_);
    if (now < 0) failed_ = true;
    const bool was = up_;
    if (now > 0 && !up_) Begin();
    else if (now <= 0) Stop();
    return up_ != was;
}

void Vr::Begin() {
    if (!pictures_) {
        if (const std::string why = Prepare(); !why.empty()) {
            failed_ = true;
            log::Line("vr: the player cannot be inside this game: %s; it is drawn as without a VR headset", why.c_str());
            return;
        }
    }
    up_ = true;
    log::Line("vr: up, %d x %d for each eye", seen_.width, seen_.height);
}

std::string Vr::Prepare() {
    if (scriptable_ && !hdrp_ && game_.pipeline.find("UniversalRenderPipeline") == std::string::npos)
        return "it draws through " + game_.pipeline + ", and only Unity's own pipeline, URP and HDRP can be drawn for each eye";
    if (std::string why = game_.refusal(); !why.empty()) return why;
    const std::string renderer = game_.renderer();
    if (renderer != "Direct3D11" && renderer != "Direct3D12") return "it draws with " + renderer + ", and a headset gets its pictures from Direct3D 11 or 12";
    calls_ = std::make_unique<StereoEngine>(rt_, engine_);
    vr_ = std::make_unique<VrEngine>(rt_, engine_, !scriptable_);
    if (const std::string missing = calls_->Missing() + (calls_->Missing().empty() || vr_->Missing().empty() ? "" : ", ") + vr_->Missing(); !missing.empty())
        return "this game's build has no " + missing;
    try {
        RequireFrameEnds(rt_, scriptable_);
        WatchFrameBegin(rt_);
    } catch (const std::exception& e) {
        return e.what();
    }
    if (hdrp_) {
        hdrpSettings_ = std::make_unique<HdrpSettings>(rt_, engine_);
        if (!hdrpSettings_->Missing().empty()) return "this HDRP has no " + hdrpSettings_->Missing();
    } else if (scriptable_) {
        il::Object* asset = engine_.PipelineAsset();
        il::Field* samples = rt_.FieldOf(asset->klass, "m_MSAA", false);
        if (!samples) return "this URP does not say how many samples it draws with (" + rt_.FullName(asset->klass) + ".m_MSAA)";
        samples_ = rt_.Api().field_get_offset(samples);
        stacks_ = std::make_unique<CameraStacks>(rt_, engine_, *calls_, "vr");
    }
    if (scriptable_) {
        pipelineUi_ = std::make_unique<PipelineUi>(rt_);
        FindResidentDrawer();
    }
    screen_ = std::make_unique<ScreenCameras>(rt_, engine_, *calls_);
    temporal_ = std::make_unique<TemporalEffects>(rt_, engine_, TemporalEffects::For::Headset);
    canvases_ = std::make_unique<SceneCanvases>(rt_, engine_, *calls_, "vr");
    eyes_ = std::make_unique<VrEyes>(rt_, engine_, *calls_, *vr_);
    looking_ = std::make_unique<VrEyes>(rt_, engine_, *calls_, *vr_);
    auto pictures = std::make_unique<EyePictures>(rt_, *vr_, renderer == "Direct3D12");
    if (!pictures->Missing().empty()) return "this game's build has no " + pictures->Missing();

    // One of the game's own may have been left out of its build, down to the smallest.
    il::Object* any = vr_->MakeTexture(1, 1, 0, 1);
    const GcHold hold(rt_.Api(), any);
    // Tells the overlay which renderer it is over, before Start asks something of it on Direct3D 12.
    game_.start();
    vr_frames::Start(static_cast<IUnknown*>(vr_->Native(any)), calls_->Linear(), UiAlphaSquared(rt_));
    vr_->Destroy(any);
    pictures_ = std::move(pictures);
    return {};
}

void Vr::FindResidentDrawer() {
    il::Class* drawer = rt_.Find("UnityEngine.Rendering.GPUResidentDrawer");
    if (!drawer) return;
    const il::Method* step = rt_.MethodOf(drawer, "PostPostLateUpdateStatic", 0, true);
    if (step && step->pointer) sayWhatMoved_ = step;
    else log::Line("vr: this Unity's GPU Resident Drawer has no step to say what moved, so what a game lays over each eye by itself may be in the wrong place");
}

void Vr::Stop() {
    if (!std::exchange(up_, false)) return;
    const auto end = [this] { calls_->OnRenderThread(vr_frames::Events(), vr_frames::End()); };
    DrawAndPutBack(
        [this] {
            DrawAndPutBack([this] { GiveBack(); }, [this] { GivePaceBack(); });
            // In URP it has the game's own cameras in its stack.
            if (clear_ && !rt_.Destroyed(clear_)) vr_->DestroyWhole(clear_);
            clear_ = nullptr;
            clearHold_ = {};
            pictures_->Drop();
        },
        end);
    log::Line("vr: down, the game's picture is on its own screen again");
}

bool Vr::TakeScene(const std::vector<il::Object*>& follow) {
    screen_->Collect(clear_);
    if (!scriptable_ && screen_->OnePicture()) screen_->RaiseHud();
    const std::vector<il::Object*>& cameras = screen_->All();
    const StereoLayers layers = StereoLayers::Of(screen_->Depths(), screen_->Flat());
    const std::size_t scene = !screen_->OnePicture() ? 0 : layers.scene == 0 || !scriptable_ ? layers.scene : cameras.size();
    CollectStackedHud(follow);
    CollectViews(follow, scene);
    const bool ours = Among(views_, follow.front());
    const bool lenses = !ours || HaveLenses();
    if (lenses) Say(scene, ours);
    if (!ours || !lenses) {
        screen_->GiveBack();
        return false;
    }
    holds_ = true;
    temporal_->Hold(views_);
    if (hdrpSettings_)
        for (il::Object* c : views_) hdrpSettings_->KeepHistory(c);
    resting_ = true;
    for (il::Object* c : views_) calls_->SetEnabled(c, false);
    if (scriptable_) {
        // With none of its cameras on, the pipeline draws nothing and clears nothing.
        pipelineUi_->Take();
        vr_->ClearScreen();
        if (stackedHud_.empty()) return true;
        HoldClear(calls_->Depth(follow.front()));
        calls_->SetRect(clear_, calls_->Rect(follow.front()));
        stacks_->Stack(clear_, stackedHud_);
        return true;
    }
    for (std::size_t i = scene; i < cameras.size(); ++i) screen_->TakeOffHdr(cameras[i]);
    HoldClear(layers.splitDepth);
    return true;
}

void Vr::CollectStackedHud(const std::vector<il::Object*>& follow) {
    stackedHud_.clear();
    if (!stacks_) return;
    struct {
        const Vr& vr;
        const std::vector<il::Object*>& follow;
        bool DrawnWithAnother(il::Object* cam) const { return vr.stacks_->DrawnWithAnother(cam); }
        Rect Part(il::Object* cam) const { return vr.calls_->Rect(cam); }
        bool Flat(il::Object* cam) const { return vr.engine_.Orthographic(cam); }
        std::vector<il::Object*> Over(il::Object* cam) const { return vr.stacks_->Over(cam); }
        Stacked Looks(il::Object* cam) const { return {.orthographic = Flat(cam), .post = vr.stacks_->Post(cam), .cullingMask = vr.calls_->CullingMask(cam)}; }
        bool GoesWithHead(il::Object* cam) const {
            return std::ranges::any_of(follow, [&](il::Object* f) { return Among(vr.engine_.ComponentsInChildren(f, vr.engine_.CameraClass(), true), cam); });
        }
    } const cameras{*this, follow};
    stackedHud_ = StackedHud(screen_->All(), calls_->Rect(follow.front()), cameras);
}

// Those that draw into textures come first, as in Unity's own frame, whatever their depths: the scene has their pictures in it.
void Vr::CollectViews(const std::vector<il::Object*>& follow, std::size_t scene) {
    views_.clear();
    toScreen_.clear();
    viewHolds_.clear();
    if (scene == 0) return;
    std::vector<float> depths;
    for (il::Object* c : follow) {
        if (!calls_->ToTexture(c) || !calls_->ActiveAndEnabled(c)) continue;
        const float depth = calls_->Depth(c);
        const auto at = std::upper_bound(depths.begin(), depths.end(), depth) - depths.begin();
        depths.insert(depths.begin() + at, depth);
        views_.insert(views_.begin() + at, c);
    }
    toScreen_.assign(views_.size(), false);
    std::copy_if(screen_->All().begin(), screen_->All().begin() + static_cast<std::ptrdiff_t>(scene), std::back_inserter(views_),
                 [this](il::Object* c) { return !Among(stackedHud_, c); });
    toScreen_.resize(views_.size(), true);
    for (il::Object* c : views_) viewHolds_.emplace_back(rt_.Api(), c);
}

// HDRP draws a camera without its component by the defaults, with which an eye's lens cannot be told.
bool Vr::HaveLenses() {
    if (!hdrpSettings_) return true;
    for (il::Object* c : views_) {
        if (hdrpSettings_->Has(c)) continue;
        const std::string line = "vr: camera " + engine_.Name(c) + " has none of HDRP's own settings, which an eye's lens needs, so the picture is flat while it draws";
        if (said_.insert(line).second) log::Line("%s", line.c_str());
        return false;
    }
    return true;
}

// Once for each such set of cameras.
void Vr::Say(std::size_t scene, bool ours) {
    std::vector<il::Object*> asked = views_;
    asked.push_back(nullptr);
    asked.insert(asked.end(), screen_->All().begin(), screen_->All().end());
    if (asked == asked_) return;
    asked_ = std::move(asked);
    const auto named = [this](const std::vector<il::Object*>& cams, auto&& more) {
        std::string names;
        for (std::size_t i = 0; i < cams.size(); ++i) names += (names.empty() ? "" : ", ") + engine_.Name(cams[i]) + more(i);
        return names;
    };
    std::vector<il::Object*> huds(screen_->All().begin() + static_cast<std::ptrdiff_t>(scene), screen_->All().end());
    if (scene != 0) huds.insert(huds.end(), stackedHud_.begin(), stackedHud_.end());
    const std::string hud = named(huds, [](std::size_t) { return ""; });
    const std::string views = named(views_, [this](std::size_t i) { return toScreen_[i] ? "" : " (into a texture)"; });
    const std::string line = scene == 0 ? "vr: no camera draws a scene across the screen, so the picture is flat; the cameras: " + hud
                             : !ours    ? "vr: the scene is not drawn by the camera the head moves, so the picture is flat; what draws it: " + views
                                        : "vr: drawn for each eye: " + views + "; the HUD's: " + (hud.empty() ? "none" : hud);
    if (said_.insert(line).second) log::Line("%s", line.c_str());
}

void Vr::HoldClear(float depth) {
    if (!clear_ || rt_.Destroyed(clear_)) {
        clear_ = calls_->MakeEmptyCamera(stacks_ ? stacks_->Data() : nullptr);
        clearHold_ = GcHold(rt_.Api(), clear_);
        vr_->ClearsTo(clear_, {0, 0, 0, 0});
        calls_->SetRect(clear_, {0, 0, 1, 1});
    }
    calls_->SetDepth(clear_, depth);
    calls_->SetEnabled(clear_, true);
}

void Vr::BeforeCamera(il::Object* cam) {
    if (!holds_) return;
    if (pipelineUi_) pipelineUi_->Take();
    eyes_->BeforeCamera(cam);
}

bool Vr::LookAgain() {
    // The game's code finds them as it left them in what runs while they draw for the eyes.
    Wake();
    return vr_frames::Look(true, game_.centred, &seen_) > 0 && seen_.id != 0;
}

bool Vr::StillDraws(il::Object* cam) {
    for (std::size_t i = views_.size(); i-- > 0;) {
        if (!rt_.Destroyed(views_[i]) && calls_->ActiveAndEnabled(views_[i])) continue;
        const auto at = static_cast<std::ptrdiff_t>(i);
        views_.erase(views_.begin() + at);
        toScreen_.erase(toScreen_.begin() + at);
    }
    return Among(views_, cam);
}

bool Vr::DrawEyes(const std::vector<il::Object*>& follow, const Stand& stand, const Glass* glass, const std::function<void(const Placed& head)>& eachEye,
                  const std::function<void()>& after) {
    magnified_ = nullptr;
    MatchTextures();
    Placed at[2];
    for (int eye = 0; eye < 2; ++eye) at[eye] = vr_frames::Place(eye, stand.from, stand.level, stand.lean, stand.scale);
    const Placed head{{(at[0].position.x + at[1].position.x) / 2, (at[0].position.y + at[1].position.y) / 2, (at[0].position.z + at[1].position.z) / 2},
                      at[0].rotation};
    bool drew = true;
    DrawAndPutBack(
        [&] {
            for (il::Object* c : views_) {
                if (hdrpSettings_) hdrpSettings_->LikeAnEye(c);
                const int path = calls_->RenderingPath(c);
                if (!DrawsAside(hdrp_, path)) continue;
                paths_.push_back({c, path});
                calls_->SetRenderingPath(c, kPlayerSettings);
            }
            // URP leaves out of a stack what is off.
            for (il::Object* c : stackedHud_) {
                if (rt_.Destroyed(c) || !calls_->ActiveAndEnabled(c)) continue;
                calls_->SetEnabled(c, false);
                quiet_.push_back(c);
            }
            std::vector<il::Object*> toEye;
            std::copy_if(views_.begin(), views_.end(), std::back_inserter(toEye), [&](il::Object* c) { return GoesToEye(c, follow); });
            canvases_->Find(toEye);
            lifted_ = canvases_->Lift();
            eyes_->Begin(follow, views_, toScreen_, stand.nearest);
            for (int eye = 0; drew && eye < 2; ++eye) {
                drew = DrawEye(eye, at[eye], stand, [&] { eachEye(head); });
                after();
            }
            if (!drew || !glass || noGlass_) return;
            // Both eyes are drawn by now, and are worth more than what is seen in the glass.
            const auto none = [this](const std::string& why) {
                noGlass_ = true;
                log::Line("vr: a scope magnifies nothing in the headset until the game is started again: %s", why.c_str());
            };
            try {
                DrawGlass(*glass, stand.from, follow, [&] { eachEye(head); });
            } catch (const std::exception& e) {
                none(e.what());
            } catch (const Il2CppExceptionWrapper& w) {
                none(il::Describe(static_cast<il::Object*>(w.ex)));
            }
            after();
            drew = !failed_;
        },
        [&] {
            calls_->BindScreen();
            DrawAndPutBack([&] { eyes_->End(); }, [&] {
                canvases_->GiveBack();
                for (const Path& p : paths_)
                    if (!rt_.Destroyed(p.cam)) calls_->SetRenderingPath(p.cam, p.path);
                paths_.clear();
                for (il::Object* c : quiet_)
                    if (!rt_.Destroyed(c)) calls_->SetEnabled(c, true);
                quiet_.clear();
            });
        });
    return drew;
}

bool Vr::GoesToEye(il::Object* cam, const std::vector<il::Object*>& follow) const {
    if (engine_.Orthographic(cam)) return false;
    il::Object* const t = engine_.TransformOf(cam);
    return std::any_of(follow.begin(), follow.end(), [&](il::Object* f) { return f == cam || engine_.IsChildOf(t, engine_.TransformOf(f)); });
}

void Vr::PutOnPanel(const SceneCanvases::One& c, const Vector3& eye, const Stand& stand) const {
    // It may be on the camera's near clip, and what is there comes behind it as the head turns.
    const float reach = std::max(c.reach, 2 * engine_.NearClip(c.cam));
    const OnPanel to = vr_frames::CanvasOnPanel(eye, stand.from, stand.level, stand.scale, reach, c.across);
    engine_.SetPosition(c.transform, to.at.position);
    engine_.SetRotation(c.transform, to.at.rotation);
    const float grow = to.grow * reach / c.reach;
    canvases_->SetScale(c.transform, {c.localScale.x * grow, c.localScale.y * grow, c.localScale.z * grow});
}

bool Vr::DrawEye(int eye, const Placed& at, const Stand& stand, const std::function<void()>& eachEye) {
    const float aspect = static_cast<float>(seen_.width) / static_cast<float>(seen_.height);
    eyes_->LookFrom({at, [this, eye](float nearPlane, float farPlane) { return Lens(eye, nearPlane, farPlane); }, vr_frames::FieldOfView(eye, aspect), aspect,
                     pictures_->Target(eye)});
    for (const SceneCanvases::One& c : lifted_) PutOnPanel(c, at.position, stand);
    eachEye();
    // The backend has failed in it, or in a camera's hooks below, and stopped this with it.
    if (failed_) return false;
    if (sayWhatMoved_) Call<void>(sayWhatMoved_);
    if (!DrawViews(views_, pictures_->Target(eye))) return false;
    pictures_->Drew(eye);
    return true;
}

bool Vr::DrawViews(const std::vector<il::Object*>& views, il::Object* into) {
    for (il::Object* c : views) {
        if (rt_.Destroyed(c)) return false;
        if (stacks_) {
            if (stacks_->DrawnWithAnother(c)) continue;
            stacks_->EmitCanvases(c);
        }
        // A game may clear what is bound as its camera starts (Wobbly Life does, for its split screens): that is the
        // eye's picture, and not the screen with the HUD on it.
        vr_->Bind(into);
        calls_->Render(c);
        if (failed_) return false;
    }
    return true;
}

void Vr::DrawGlass(const Glass& glass, const Vector3& from, const std::vector<il::Object*>& follow, const std::function<void()>& eachEye) {
    // HDRP keeps the exposure and the last picture for each camera, so the eyes would go on from what the glass showed.
    if (hdrp_) throw std::runtime_error("a scope would change the eyes' exposure in a game on HDRP");
    il::Object* const into = pictures_->Glass(vr_frames::GlassPixels());
    const float up = std::tan(glass.field / 2 / 57.29577951f);
    const float depth = calls_->Depth(follow.front());
    std::vector<il::Object*> seen;
    for (il::Object* c : views_) {
        if (rt_.Destroyed(c)) return;
        if (DrawsInGlass(Among(glass.held, c), GoesToEye(c, follow), c == follow.front(), calls_->Depth(c), depth)) {
            seen.push_back(c);
        } else if (stacks_ && calls_->ActiveAndEnabled(c) && stacks_->DrawnWithAnother(c)) {
            // URP draws what is stacked over a camera with it.
            calls_->SetEnabled(c, false);
            quiet_.push_back(c);
        }
    }
    // One stacked over a camera that is left out is drawn by nothing.
    if (std::none_of(seen.begin(), seen.end(), [&](il::Object* c) {
            return toScreen_[static_cast<std::size_t>(std::find(views_.begin(), views_.end(), c) - views_.begin())] && !(stacks_ && stacks_->DrawnWithAnother(c));
        }))
        throw std::runtime_error("no camera that draws the world draws it to the screen");
    eyes_->LookFrom({{from, glass.turn}, [up](float n, float f) { return FromColumns(vr::Projection({-up, up, up, -up}, n, f)); }, glass.field, 1, into});
    // The HUD is on its panel for the eyes alone.
    for (const SceneCanvases::One& c : lifted_) canvases_->SetScale(c.transform, {0, 0, 0});
    eachEye();
    if (failed_) return;
    if (sayWhatMoved_) Call<void>(sayWhatMoved_);
    if (!DrawViews(seen, into)) return;
    magnified_ = pictures_->DrewGlass();
    glassTurn_ = glass.turn;
    glassAim_ = glass.aim;
}

void Vr::ShowWorld(const Vector3* aim) {
    // Unity resolves the last texture that was drawn into as well, for that.
    calls_->BindScreen();
    if (magnified_) vr_frames::Magnify(magnified_, glassTurn_, glassAim_);
    calls_->OnRenderThread(vr_frames::Events(), vr_frames::World(pictures_->Left(), pictures_->Right(), aim != nullptr, aim ? *aim : Vector3{}));
}

void Vr::ShowScreen() {
    calls_->BindScreen();
    calls_->OnRenderThread(vr_frames::Events(), vr_frames::Flat());
}

void Vr::TakePace() {
    if (!up_ || paced_) return;
    frameRate_ = vr_->FrameRate();
    vr_->SetFrameRate(kUnlimited);
    paced_ = true;
}

void Vr::GivePaceBack() {
    if (std::exchange(paced_, false) && vr_->FrameRate() == kUnlimited) vr_->SetFrameRate(frameRate_);
}

int Vr::Samples() const {
    // HDRP resolves its own before it writes to a camera's texture.
    if (hdrp_ || (vr_frames::Direct3D12() && !vr_->Resolves())) return 1;
    if (scriptable_) {
        const il::Object* const asset = engine_.PipelineAsset();
        if (!asset) throw std::runtime_error("the game has let go of its render pipeline's asset");
        return *reinterpret_cast<const int*>(reinterpret_cast<const char*>(asset) + samples_);
    }
    for (std::size_t i = 0; i < views_.size(); ++i)
        if (toScreen_[i] && vr_->Deferred(views_[i])) return 1;
    return std::max(vr_->AntiAliasing(), 1);
}

void Vr::MatchTextures() {
    const int samples = Samples();
    if (!pictures_->Fit(seen_.width, seen_.height, samples)) pictures_->Make(seen_.width, seen_.height, samples);
}

void Vr::Wake() {
    if (std::exchange(resting_, false))
        for (il::Object* c : views_)
            if (!rt_.Destroyed(c)) calls_->SetEnabled(c, true);
    if (clear_ && !rt_.Destroyed(clear_)) calls_->SetEnabled(clear_, false);
}

void Vr::GiveBack() {
    holds_ = false;
    // Each whatever the one before it threw, which is thrown on from here.
    DrawAndPutBack([this] { Wake(); }, [this] {
        DrawAndPutBack([this] { temporal_->Release(); }, [this] {
            DrawAndPutBack(
                [this] {
                    if (hdrpSettings_) hdrpSettings_->Release();
                    if (pipelineUi_) pipelineUi_->GiveBack();
                },
                [this] { screen_->GiveBack(); });
        });
    });
}

void Vr::Fail(const std::string& why) {
    failed_ = true;
    // Where no headset has been, there is nothing to say of one.
    if (seen_.width > 0) log::Line("vr: %s; the headset gets nothing more from this game until it is started again", why.c_str());
    // Runs inside a game call's handler, so what it throws would reach the game.
    try {
        Stop();
    } catch (...) {
        log::Line("vr: putting the game's own back threw as well; what was not put back stays as the last frame left it");
    }
}

}  // namespace uht::unity
