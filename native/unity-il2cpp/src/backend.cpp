// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "vector3.h"
#include "vr/vr_math.h"
#include "backend.h"

#include <Windows.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <functional>
#include <iterator>
#include <memory>
#include <stdexcept>
#include <unordered_map>
#include <unordered_set>
#include <utility>
#include <vector>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "aim.h"
#include "aim_hold.h"
#include "aim_marker_overlay.h"
#include "body.h"
#ifdef UHT_DEV_INPUT
#include "dev_calls.h"
#endif
#include "feature_log.h"
#include "first_person.h"
#include "frame_ends.h"
#include "frame_hooks.h"
#include "game_fov.h"
#include "gates.h"
#include "hotkeys.h"
#include "inside.h"
#include "once_log.h"
#include "player_seats.h"
#include "pose_applier.h"
#include "put_away.h"
#include "runtime.h"
#include "scopes.h"
#include "stereo.h"
#include "stereo_pictures.h"
#include "stereo_screen12.h"
#include "swoop.h"
#include "trackers.h"
#include "unity_engine.h"
#include "trailmakers_camera.h"
#include "unity_vr_frames.h"
#include "vector3.h"
#include "vr.h"
#include "vr_lean.h"
#include "vrising_camera.h"
#include "weapon_pass.h"
#include "widescreen.h"

namespace uht::unity {
namespace {

namespace log = ::cameraunlock::logging;
using profile::ApplyMode;

constexpr double kCameraSettleMs = 1500.0;
constexpr const char* kCameraSettling = "camera settling after a change";
// Inside a VR headset the eye has gone somewhere else, and the walls it was among say nothing of those there, after a
// gap this long or a move this far, in the player's own metres.
constexpr double kCutGapMs = 250.0;
constexpr float kCutMetres = 1.0f;
// Frames that may go by without their end before what each_eye methods kept for it is dropped.
constexpr int kFramesKept = 2;
// The game may build its layer masks late, so they are read again this often.
constexpr double kMaskRereadMs = 1000.0;
#ifdef UHT_DEV_INPUT
constexpr int kDevCallsEveryFrames = 30;
constexpr int kDevLogEveryFrames = 60;
#endif

const char* ModeName(ApplyMode m) {
    return m == ApplyMode::ViewMatrix ? "view_matrix" : m == ApplyMode::Transform ? "transform" : "transform_relative";
}

double NowMs() {
    static const double msPerTick = [] {
        LARGE_INTEGER freq{};
        QueryPerformanceFrequency(&freq);
        return 1000.0 / static_cast<double>(freq.QuadPart);
    }();
    LARGE_INTEGER now{};
    QueryPerformanceCounter(&now);
    return static_cast<double>(now.QuadPart) * msPerTick;
}

void SayFeature(const char* name, bool on, const std::string& off) {
    if (on) feature::On(name);
    else feature::Off(name, off);
}

// How a camera is moved from where the game left it to where the head puts it.
struct Pose {
    Matrix4x4 viewInverse{};
    Matrix4x4 viewMove{};
    Quaternion viewTurn{0, 0, 0, 1};
    // The same pose in the frame of the camera it was worked out for.
    LocalPose local;
};

// The pose that takes a camera at `position` and `rotation` to `eye` and `tracked`.
Pose PoseBetween(const Vector3& position, const Quaternion& rotation, const Vector3& eye, const Quaternion& tracked) {
    const Matrix4x4 game = Trs(position, rotation);
    const Matrix4x4 moved = Trs(eye, tracked);
    Pose pose;
    pose.viewInverse = Mul(game, RigidInverse(moved));
    pose.viewMove = Mul(moved, RigidInverse(game));
    pose.viewTurn = Mul(tracked, Inverse(rotation));
    pose.local = ToLocal(position, rotation, eye, tracked);
    return pose;
}

class Backend final : public FrameListener {
public:
    Backend(const Config& config, profile::Profile p)
        : profile_(std::move(p)),
          rt_(il2cpp::Get()),
          engine_(rt_),
          trackers_(config, profile_.players ? profile_.players->count : 1),
          applier_(trackers_.Of(0)),
          gates_(rt_, engine_, profile_, roots_) {
        rt_.FindObject = [this](il::Class* c) { return engine_.FindObject(c); };
        pipeline_ = engine_.RenderPipeline();
        ChoosePoseMode(pipeline_);
        gates_.CheckAtStart();
        log::Line("view: render pipeline %s, the pose goes on by %s%s", pipeline_.empty() ? "built-in" : pipeline_.c_str(), ModeName(mode_),
                  framePose_ ? " for the whole render" : " per camera");
        applier_.SetHorizonLean(profile_.positionOnHorizon);
        applier_.SetZoomCompensation(profile_.zoom.enabled);
        if (profile_.worldSpaceYaw) view::PinWorldSpaceYaw(*profile_.worldSpaceYaw);
        else view::SetWorldSpaceYaw(config.world_space_yaw);
        view::SetTrackingEnabled(config.enable_on_startup);
        ApplyAxes(trackers_.Of(0));
        roots_ = [this](const std::string& name, Value& out) { return Root(name, out); };
        if (profile_.players) seats_ = std::make_unique<PlayerSeats>(rt_, engine_, *profile_.players, roots_);
        aimsFlat_ = profile_.collision.enabled || profile_.reticle || profile_.ads || OwnReticles() || profile_.vrisingCamera;
        if (aimsFlat_ || !profile_.vr.glass.empty())
            aim_ = std::make_unique<Aim>(rt_, engine_, profile_, roots_);
        if (aim_)
            aim_->SetPosed(
                [this](il::Object* cam) {
                    // The frame's mirrors are collected after the crosshair is placed.
                    CollectMirrors();
                    return Tracks(cam) || std::any_of(players_.begin(), players_.end(), [cam](const Player& p) { return p.camera == cam; });
                },
                mode_ != ApplyMode::ViewMatrix);
        body_ = std::make_unique<Body>(rt_, engine_, profile_, roots_);
        if (!profile_.putAway.empty()) {
            try {
                putAway_ = std::make_unique<PutAway>(rt_, engine_, gates_, profile_.putAway, roots_);
            } catch (const std::exception& e) {
                log::Line("put away: what the player puts away stays drawn, as %s", e.what());
            }
        }
        if (profile_.firstPerson) firstPerson_ = std::make_unique<FirstPerson>(rt_, engine_, *body_, *profile_.firstPerson, roots_);
        std::string firstPersonOff;
        if (profile_.vrisingCamera) {
            try {
                vrising_ = std::make_unique<VRisingCamera>(rt_, engine_, *profile_.vrisingCamera, roots_);
            } catch (const std::exception& e) {
                firstPersonOff = std::string("the view stays the game's top-down one, as ") + e.what();
                firstPerson_.reset();
            }
        }
        if (profile_.trailmakersCamera) {
            try {
                trailmakers_ = std::make_unique<TrailmakersCamera>(rt_, engine_, *body_, *profile_.trailmakersCamera, roots_);
            } catch (const std::exception& e) {
                firstPersonOff = std::string("only the game's own camera key switches its first person, as ") + e.what();
                firstPerson_.reset();
            }
        }
        if (!profile_.scopes.empty() || (profile_.reticle && profile_.reticle->pointer))
            scopes_ = std::make_unique<Scopes>(rt_, profile_, roots_, MakeScopeTarget());
        vr_frames::Hooks hooks;
        hooks.standAside = &StandAsideForVr;
        hooks.compose12 = &ShowPresenter12;
        vr_frames::Begin(hooks);
        vr_ = std::make_unique<Vr>(rt_, engine_,
                                   Vr::Game{[this] { return profile::NoInside(profile_); }, [this] { return RendererName(); },
                                            [this] {
                                                if (!markerStarted_) StartMarker();
                                            },
                                            pipeline_, profile_.vr.centred});
        SayFeature("head", profile_.head.enabled, "the profile turns it off");
        if (profile_.players) {
            for (int i = 1; i < profile_.players->count; ++i) players_.push_back(Player{i});
            log::Line("players: %d local players, trackers on UDP ports %d to %d", profile_.players->count, config.udp_port,
                      config.udp_port + profile_.players->count - 1);
        }
        // V Rising's crosshair is its cursor: a click lands on what is under it in the drawn
        // view, and in first person the marker shows where the game's aim lands.
        SayFeature("crosshair", profile_.reticle || OwnReticles() || vrising_, "no profile names the game's crosshair");
        SayFeature("light-follow", !profile_.follows.empty(), "no profile names a light that turns with the head");
        SayFeature("lean-collision", profile_.collision.enabled, "the profile turns it off, so a lean can go through walls");
        SayFeature("zoom", profile_.zoom.enabled, "the profile turns zoom compensation off");
        SayFeature("ads", profile_.ads.has_value(), profile_.adsAbsent.empty() ? "no profile says when the sights are up" : profile_.adsAbsent);
        if (profile_.widescreen) {
            try {
                widescreenOn_ = config.widescreen;
                widescreen_ = std::make_unique<Widescreen>(rt_, engine_, *profile_.widescreen, roots_, config.widescreen);
                if (config.widescreen) feature::On("widescreen");
                else feature::Off("widescreen", Widescreen::kOffInSettings);
                config::Listen([this](const Config& c) { widescreenOn_ = c.widescreen; });
            } catch (const std::exception& e) {
                feature::Off("widescreen", std::string("the game's bars stay, as ") + e.what());
            }
        }
        if (firstPerson_) feature::On("first-person");
        else if (!firstPersonOff.empty()) feature::Off("first-person", firstPersonOff);
    }

    FirstPerson* FirstPersonView() { return firstPerson_.get(); }

    view::Trackers& Trackers() { return trackers_; }

    // A throw part-way leaves the hooks already made running, so it stops the
    // backend as any other failure does before it goes on up.
    void Install() {
        try {
            StartWeaponPass();
            InstallFrameHooks(rt_, engine_, srp_, framePose_, *this);
        } catch (const std::exception& e) {
            Fail(e);
            throw;
        }
    }

    void Tick() override { Tick(false); }

    // `now` is for a camera about to draw with the pose, which cannot wait for 3D to begin: such a frame has none.
    void Tick(bool now) {
        if (failed_ || Scopes::Running()) return;
        Guarded([this, now] {
            const int frame = engine_.FrameCount();
            if (frame == frame_ || (!now && (vr_->Up() || (stereo_ && stereo_->Wanted())) && frameEnds_.Awaits(frame))) return;
            frame_ = frame;
            // The last frame's pose stays on if no camera rendered to take it off.
            if (framePose_) UndoAll();
#ifdef UHT_DEV_INPUT
            if (frame_ % kDevCallsEveryFrames == 0) devCalls_.Run();
#endif
            if ((profile_.ads || vrising_ || Dot()) && !markerStarted_) StartMarker();
            if (scopes_) {
                scopes_->Update();
                // Where the frame's end no longer comes, nothing else takes what is kept for the right eye.
                if (!Scopes::Waits() && frame_ - keptAt_ > kFramesKept) {
                    Scopes::Repeat(false);
                    scopes_->ForgetWaiting();
                }
            }
            BeginVr();
            if (vr_->Up()) InStereo([](Stereo& s) { s.Rest(); });
            else BeginStereo();
            Frame();
            if (widescreen_) widescreen_->Frame(camera_, widescreenOn_);
            if (markerStarted_) view::PublishAimMarker(marker_.visible, marker_.x, marker_.y, marker_.opacity);
            if (framePose_) ApplyForWholeRender();
        });
    }

    void PreRender(il::Object* cam) override {
        if (failed_) return;
        Guarded([this, cam] {
            Tick(PoseFor(cam) || FovOn(cam));
            // Camera.name makes a managed string, so each camera is named for the log only once.
            if (rendered_.insert(cam).second) {
                const std::string name = engine_.Name(cam);
                once_.Line("renders|" + name, "render: camera " + name + " renders");
            }
            if (!PoseFor(cam) && !FovOn(cam)) return;
            if (!applied_.count(cam)) Apply(cam);
            if (drawn_.insert(cam).second) {
                const std::string name = engine_.Name(cam);
                once_.Line("drawn|" + name, "view: the pose is drawn on camera " + name);
            }
        });
        InStereo([cam](Stereo& s) { s.BeforeCamera(cam); });
        InVr([this, cam] { vr_->BeforeCamera(cam); });
    }

    void PostRender(il::Object* cam) override {
        InStereo([cam](Stereo& s) { s.AfterCamera(cam); });
        if (failed_ || framePose_) return;
        Guarded([this, cam] {
            Undo(cam);
            // In 3D and in a VR headset the body faces the view for the next eye too; FrameDrawn drops it.
            if (cam == camera_ && !inside_.Now() && !(stereo_ && stereo_->On())) body_->DropBody();
        });
    }

    void EndFrame(il::Object* cameras) override {
        InStereo([cameras](Stereo& s) { s.PipelineDrew(cameras); });
        // Each camera of the right eye's ends a round of its own, with the pose still wanted for the next.
        if (failed_ || !framePose_ || (stereo_ && stereo_->SecondEye())) return;
        Guarded([this] { UndoAll(); });
    }

    void FrameBegan() override {
        InVr([this] { vr_->GivePaceBack(); });
    }

    void LateUpdated() override {
        if (!failed_) Guarded([this] { frameEnds_.LateUpdated(); });
    }

    void FrameDrawn() override {
        if (failed_) return;
        Guarded([this] { frameEnds_.Drawn(); });
        if (vr_->Up())
            InVr([this] { ShowVr(); });
        else
            InStereo([this](Stereo& s) {
                s.FrameDrawn(
                    [this] {
                        if (framePose_) ApplyForWholeRender();
                    },
                    [this, &s] { RepeatForRight(s); });
            });
        KeepForRight();
        if (failed_) return;
        Guarded([this] {
            inside_.Drawn();
            if (framePose_) UndoAll();
            body_->DropBody();
        });
    }

private:
    struct Marker {
        bool visible = false;
        float x = 0, y = 0, opacity = 0;
    };

    // [players]: a local player after the first, its own tracker and camera. Player
    // one is the backend's own state; aim, body, follows and first person are its.
    struct Player {
        int index = 0;
        std::unique_ptr<view::PoseApplier> applier;
        il::Object* camera = nullptr;
        double sinceMs = 0;
        bool active = false;
        Pose pose;
    };

    struct Applied {
        // False when only GameFov is drawn on the camera, the game's own pose standing.
        bool posed = false;
        // The transform took the pose's LocalPose, not its move in the world.
        bool local = false;
        // GameFov reset the camera's projection, so it is reset again with the FOV put back.
        bool fovReset = false;
        Pose pose;
        Vector3 position;
        Quaternion rotation;
        float nearClip = 0;
        bool nearChanged = false;
        bool projected = false;
        bool orthographic = false;
        float fov = 0;
        // [weapon] cameras given a view of their own, put back to their transform's with this one.
        std::vector<il::Object*> weapons;
    };

    // Whatever a game call or the backend throws stops the backend; nothing reaches the game.
    template <class F>
    void Guarded(F&& body) {
        try {
            body();
        } catch (const std::exception& e) {
            Fail(e);
        } catch (const Il2CppExceptionWrapper& w) {
            Fail(std::runtime_error("a UnityEngine call threw " + il::Describe(static_cast<il::Object*>(w.ex))));
        } catch (...) {
            Fail(std::runtime_error("a UnityEngine call threw something that is neither a managed nor a C++ exception"));
        }
    }

    // What 3D throws ends 3D alone.
    template <class F>
    void InStereo(F&& body) {
        if (failed_ || !stereo_) return;
        try {
            body(*stereo_);
        } catch (const std::exception& e) {
            stereo_->Fail(std::string("drawing the second eye failed: ") + e.what());
        } catch (const Il2CppExceptionWrapper& w) {
            stereo_->Fail("a UnityEngine call threw " + il::Describe(static_cast<il::Object*>(w.ex)));
        } catch (...) {
            stereo_->Fail("a UnityEngine call threw something that is neither a managed nor a C++ exception");
        }
    }

    // What VR throws ends VR alone.
    template <class F>
    void InVr(F&& body) {
        if (failed_) return;
        const auto fail = [this](const std::string& why) {
            inside_.Say(false);
            vr_->Fail("a step of the frame threw " + why);
            Guarded([this] {
                body_->DropFollows();
                WaitForEyes(false);
                if (scopes_) scopes_->ForgetWaiting();
                RestoreReticle();
            });
        };
        try {
            body();
        } catch (const std::exception& e) {
            fail(e.what());
        } catch (const Il2CppExceptionWrapper& w) {
            fail(il::Describe(static_cast<il::Object*>(w.ex)));
        } catch (...) {
            fail("something that is neither a managed nor a C++ exception");
        }
    }

    void BeginVr() {
        InVr([this] {
            const bool changed = vr_->BeginFrame();
            // Asked in menus too, as that is what has the frame's end come.
            vrFrameEnds_ = vr_->Up() && frameEnds_.Ready();
            if (!changed) return;
            vrLean_.Reset();
            vrRise_.Reset();
            WaitForEyes(vr_->Up());
        });
    }

    // Whether each_eye methods wait. What waited runs now once they no longer do.
    void WaitForEyes(bool wait) {
        if (!scopes_ || Scopes::Waits() == wait) return;
        Scopes::Wait(wait);
        Scopes::Repeat(false);
        // What is kept until then has run as the game called it.
        if (wait) scopes_->ForgetWaiting();
        else RunWaiting();
    }

    // The left eye's picture in 3D is the game's own frame, so each_eye methods run in it, and once more for the right one.
    void KeepForRight() {
        if (!scopes_) return;
        keptAt_ = frame_;
        if (!Scopes::Waits()) scopes_->ForgetWaiting();
        Scopes::Repeat(!failed_ && !vr_->Up() && stereo_ && stereo_->Wanted());
    }

    void RepeatForRight(Stereo& s) {
        if (!scopes_ || !Scopes::HasWaiting() || !camera_ || rt_.Destroyed(camera_)) return;
        const bool on = applied_.count(camera_) > 0;
        DrawAndPutBack(
            [&] {
                if (!on) Apply(camera_);
                s.AtRight(camera_, [this] { scopes_->RunWaiting(); });
            },
            [&] {
                if (!on) Undo(camera_);
            });
    }

    void RunWaiting() {
        if (!scopes_) return;
        scopes_->RunWaiting();
        scopes_->ForgetWaiting();
    }

    // Whether this frame's scene is left to the player's eyes, once it is known that the game is in play.
    bool Inside() {
        if (!vr_->KnowsHead() || !vrFrameEnds_) return false;
        if (engine_.Orthographic(camera_)) {
            once_.Line("vr|flat", "vr: the game's camera draws without depth, so the picture is flat while it does");
            return false;
        }
        if (SharesScreen()) return false;
        float scale = 1;
        Quaternion level;
        if (!VrScale(scale) || !VrLevel(level)) return false;
        CollectMirrors();
        // A mark in the world shows the aim in the crosshair's place. One on a canvas in the world is moved through the
        // camera that draws it, which TakeScene switches off. Where that refuses, FramePlayerOne puts the crosshair back.
        if (Marks()) {
            const Matrix4x4 clean = engine_.WorldToCameraMatrix(camera_);
            const Aim::View view{cleanPosition_, cleanRotation_, clean, clean};
            if (profile_.reticle) aim_->PlaceAway(camera_, view);
            if (HasOwnReticle()) aim_->PlaceOwnAway(0, camera_, view, seats_->Reticle(0), OwnReticleName());
        }
        return vr_->TakeScene(EyeCameras());
    }

    // [players]: another one's view is on the screen beside player one's.
    bool SharesScreen() {
        for (std::size_t i = 1; seats_ && i < seats_->Count(); ++i) {
            il::Object* const cam = seats_->Camera(i);
            if (!cam || rt_.Destroyed(cam) || !engine_.ActiveAndEnabled(cam)) continue;
            once_.Line("vr|shares", "vr: the screen has several players' views on it, so the picture is flat while it does");
            return true;
        }
        return false;
    }

    std::vector<il::Object*> EyeCameras() {
        std::vector<il::Object*> cameras{camera_};
        // The game's own code runs between the frame's start and the eyes.
        std::copy_if(mirrors_.begin(), mirrors_.end(), std::back_inserter(cameras), [this](il::Object* m) { return !rt_.Destroyed(m); });
        return cameras;
    }

    // The game's units to a metre as the player's character is now.
    bool VrScale(float& scale) {
        scale = static_cast<float>(profile_.vr.scale);
        if (!profile_.vr.scalePath) return true;
        return VrPath("scale", *profile_.vr.scalePath, [&](const Value& v) {
            scale = static_cast<float>(rt_.Number(v));
            return scale > 0 ? std::string() : "reads " + std::to_string(scale);
        });
    }

    // The clean view with neither its pitch nor its roll, or as it is where nothing but the camera says what is up.
    bool VrLevel(Quaternion& level) {
        level = cleanRotation_;
        if (profile::CameraSaysUp(profile_.vr, !cameraYaw_.empty())) return true;
        Vector3 up{0, 1, 0};
        if (profile_.vr.upPath && !VrPath("up", *profile_.vr.upPath, [&](const Value& v) {
                if (rt_.FullName(v.klass) != "UnityEngine.Vector3") return "is a " + rt_.FullName(v.klass) + ", not a Vector3";
                up = *static_cast<const Vector3*>(rt_.Api().object_unbox(v.object));
                return unity::Dot(up, up) > 1e-6f ? std::string() : std::string("reads no direction");
            }))
            return false;
        level = vr_frames::Body(cleanRotation_, up, profile_.reticle || OwnReticles());
        return true;
    }

    // `take` answers what is wrong with the value. False where the path does not read now, as while a level is changed for another.
    template <class Take>
    bool VrPath(const char* key, const MemberPath& path, Take&& take) {
        const PathValue v = rt_.Evaluate(path, roots_);
        std::string why;
        try {
            why = v.Ok() ? take(v.value) : "is unreadable: " + v.detail;
        } catch (const std::exception& e) {
            why = std::string("reads something else: ") + e.what();
        }
        if (why.empty()) return true;
        once_.Line(std::string("vr|") + key, std::string("vr: [vr] ") + key + " " + path.text + " " + why + "; the picture is flat while it does");
        return false;
    }

    // The frame is drawn.
    void ShowVr() {
        const bool there = vr_->LookAgain();
        if (!inside_.Now()) vr_->ShowScreen();
        else if (there) DrawVr();
        // The last picture stays up.
        else WaitForEyes(false);
        // A game may move its crosshair on from where it now is, and would take the way out of the picture for its own.
        if (inside_.Now()) RestoreReticle();
        vr_->GiveBack();
        vr_->TakePace();
        WaitForEyes(vr_->Up());
    }

    void DrawVr() {
        // The game's own code has run since the frame's gates were read.
        Vr::Stand stand;
        if (rt_.Destroyed(camera_) || !vr_->StillDraws(camera_) || !VrScale(stand.scale)) {
            WaitForEyes(false);
            return;
        }
        const bool ownNear = firstPersonView_ || flying_;
        ReadStand();
        if (!VrLevel(stand.level)) {
            WaitForEyes(false);
            return;
        }
        stand.from = cleanPosition_;
        const float least = static_cast<float>(profile_.camera.minNearClip);
        stand.nearest.first = ownNear ? static_cast<float>(firstPerson_->Section().nearClipM) : std::max(engine_.NearClip(camera_), least);
        stand.nearest.most = stand.nearest.first;
        const Vector3& head = vr_->Head();
        stand.lean = {head.x * stand.scale, head.y * stand.scale, head.z * stand.scale};
        float raise = vr_->Raise() * stand.scale;
        if (profile_.collision.enabled && view::CollisionEnabled()) KeepOutOfWalls(stand, raise, ownNear ? stand.nearest.first : least);
        stand.lean.y += raise;
        vr_frames::RaisedBy(raise / stand.scale);
        const bool aimed = Marks();
        const float field = GlassField();
        const Vector3 aim = aimed || field > 0 ? aim_->PointOn(cleanPosition_, cleanRotation_, uht::vr::kFarAimMetres * stand.scale) : Vector3{};
        // What the game's code calls while an eye draws is for that eye alone.
        Scopes::Wait(false);
        const std::optional<Vr::Glass> glass = field > 0 ? std::optional(Vr::Glass{cleanRotation_, field, aim, HeldCameras()}) : std::nullopt;
        const bool drew = vr_->DrawEyes(
            EyeCameras(), stand, glass ? &*glass : nullptr,
            [this](const Placed& at) {
                if (scopes_) scopes_->RunWaiting([this](bool centred) { vr_->CentreLens(centred); });
                body_->CarryFollows({cleanPosition_, at.position, Mul(at.rotation, Inverse(cleanRotation_))});
            },
            [this] { body_->DropFollows(); });
        if (scopes_) scopes_->ForgetWaiting();
        if (drew) vr_->ShowWorld(aimed ? &aim : nullptr);
    }

    // How high what the player sees through glass is, in degrees, or 0 where they look through none.
    float GlassField() {
        if (profile_.vr.glass.empty()) return 0;
        return vr_frames::GlassField(engine_.FieldOfView(camera_), gates_.AllTruthy(profile_.vr.glass), profile_.ads && Aiming(), static_cast<float>(ReadZoomBase()));
    }

    // [weapon]'s that are there now.
    std::vector<il::Object*> HeldCameras() {
        std::vector<il::Object*> held;
        if (!profile_.weapon) return held;
        for (const MemberPath& p : profile_.weapon->cameras) {
            const PathValue v = rt_.Evaluate(p, roots_);
            if (il::Object* const c = v.Ok() ? engine_.CameraOf(v.value) : nullptr; c && c != camera_) held.push_back(c);
        }
        return held;
    }

    // Where the game's camera is by now.
    void ReadStand() {
        if (firstPersonView_ || flying_) return;
        il::Object* const t = engine_.TransformOf(camera_);
        cleanPosition_ = engine_.Position(t);
        cleanRotation_ = engine_.Rotation(t);
    }

    // For what the game works out by its camera while the player is inside, before the eyes are drawn.
    bool StandsInside(float& scale, Quaternion& level) {
        if (failed_ || !inside_.ForScripts() || !camera_ || rt_.Destroyed(camera_) || !vr_->KnowsHead() || vr_->Away() || !VrScale(scale)) return false;
        ReadStand();
        return VrLevel(level);
    }

    // Stops the raise, and then the lean from there, short of what is in its way, and brings the near clips in to where they show nothing of what is behind that.
    void KeepOutOfWalls(Vr::Stand& stand, float& raise, float leastNear) {
        const float radius = static_cast<float>(profile_.collision.radiusCm / 100.0) * stand.scale;
        const Standoff held = StandoffOf(radius, leastNear, std::max(CornerOf(vr_->Lens(0, 1, 2)), CornerOf(vr_->Lens(1, 1, 2))), kEyeAside * stand.scale);
        stand.nearest.most = std::max(held.nearClip, leastNear);
        const double now = NowMs();
        const float cut = kCutMetres * stand.scale;
        const Vector3 moved = Difference(stand.from, vrLeanFrom_);
        if (now - vrLeanAtMs_ > kCutGapMs || unity::Dot(moved, moved) > cut * cut) {
            vrLean_.Reset();
            vrRise_.Reset();
        }
        const float dt = static_cast<float>((now - vrLeanAtMs_) / 1000.0);
        vrLeanAtMs_ = now;
        vrLeanFrom_ = stand.from;
        const view::LeanQuery query = aim_->Query(held.radius);
        const auto stopped = [&](cameraunlock::camera::LeanClamp& clamp, float skin, const Vector3& start, const Vector3& way) {
            // The sphere that is swept has the standoff in it.
            clamp.SetSettings({skin, view::CollisionReleaseSmoothing()});
            const Vec3 from = ToShared(start);
            const Vec3 wanted = ToShared(Rotate(stand.level, way));
            const cameraunlock::math::Vec3 wants{static_cast<float>(wanted.x), static_cast<float>(wanted.y), static_cast<float>(wanted.z)};
            const cameraunlock::math::Vec3 kept =
                clamp.Apply({static_cast<float>(from.x), static_cast<float>(from.y), static_cast<float>(from.z)}, wants, dt, query.query, query.context);
            // The clamp shortens it along its own way.
            const float whole = wants.Magnitude();
            const float share = whole > 0 ? kept.Magnitude() / whole : 1.0f;
            return Vector3{way.x * share, way.y * share, way.z * share};
        };
        // In shared units, of which a metre has a hundred, as ToShared has them.
        raise = stopped(vrRise_, kRaiseSkinCm * stand.scale, stand.from, {0, raise, 0}).y;
        const Vector3 up = Rotate(stand.level, {0, raise, 0});
        stand.lean = stopped(vrLean_, 0, {stand.from.x + up.x, stand.from.y + up.y, stand.from.z + up.z}, stand.lean);
    }

    void BeginStereo() {
        if (!stereoLooked_) {
            stereoLooked_ = true;
            stereo_ = Stereo::Create(rt_, engine_, frameEnds_, profile_.stereo, RendererName(), pipeline_);
        }
        InStereo([this](Stereo& s) {
            s.BeginFrame(firstPersonView_ || flying_, [this] {
                if (!markerStarted_) StartMarker();
            });
        });
    }

    // The depth 3D gives the crosshair: that of what the clean aim is on, where the drawn view shows it.
    void AimStereo(Stereo& s) {
        if (!s.On() || !inPlay_ || !aimsFlat_ || !camera_) return;
        if (!std::exchange(stereoAimLooked_, true)) {
            try {
                aim_->FindProjection();
                stereoAim_ = true;
            } catch (const std::exception& e) {
                log::Line("3d: a crosshair is as deep as the rest of the HUD, as %s", e.what());
            }
        }
        if (!stereoAim_) return;
        const Matrix4x4 clean = s.WorldToCamera(camera_);
        float x = 0, y = 0, ahead = 0;
        if (!aim_->Project(camera_, cleanPosition_, cleanRotation_, active_ ? Mul(clean, pose_.viewInverse) : clean, x, y, ahead)) return;
        const Rect view = s.ViewOf(camera_);
        s.AimAt(view.x + view.width * (x * 0.5f + 0.5f), 1 - (view.y + view.height * (y * 0.5f + 0.5f)), ahead);
    }

    void ChoosePoseMode(const std::string& pipeline) {
        srp_ = !pipeline.empty();
        if (profile_.apply) {
            mode_ = *profile_.apply;
        } else {
            mode_ = pipeline.find("HDRenderPipeline") != std::string::npos ? ApplyMode::Transform : ApplyMode::ViewMatrix;
        }
        // HDRP sets up a camera's view before it raises beginCameraRendering, so a transform
        // written there moves only what draws later (Jump Space's held item, not the world).
        // On a scriptable pipeline the transform is posed once the game's frame is done, and
        // put back once every camera has rendered.
        framePose_ = srp_ && mode_ != ApplyMode::ViewMatrix;
        // Posed per camera, a weapon camera's view would be put back when the tracked camera
        // finishes, before a camera that renders after it draws.
        if (profile_.weapon && !profile_.weapon->cameras.empty() && !framePose_)
            throw std::runtime_error("profile " + profile_.name + " (" + profile_.source + ") has [weapon] cameras, which needs the pose held for the whole render: a scriptable pipeline with the transform or transform_relative mode");
    }

    // The backend's own objects a profile's paths start from ($name).
    bool Root(const std::string& name, Value& out) {
        if (name == "camera") {
            out = camera_ ? Value{camera_, camera_->klass} : Value{};
            return true;
        }
        if (name == "item") {
            out = seats_ ? seats_->Item() : Value{};
            return true;
        }
        if (name == "player" && seats_) {
            out = seats_->PlayerOne();
            return true;
        }
        if (name == "vrising_character" && profile_.vrisingCamera) {
            // [[module]] unity.vrising.camera: the local vampire's GameObject.
            il::Object* c = vrising_ ? vrising_->Character() : nullptr;
            out = c ? Value{c, c->klass} : Value{};
            return true;
        }
        if (name == "vrising_alone" && profile_.vrisingCamera) {
            // [[module]] unity.vrising.camera: true while the player is the one user
            // connected on the server, null otherwise.
            out = vrising_ ? vrising_->Alone() : Value{};
            return true;
        }
        if (name == "camera_root") {
            out = {};
            if (!camera_) return true;
            il::Object* t = engine_.TransformOf(camera_);
            for (il::Object* parent = engine_.Parent(t); parent; parent = engine_.Parent(parent)) t = parent;
            out = {t, t->klass};
            return true;
        }
        return false;
    }

    // What a [[scope]] and [reticle] pointer do to the camera while their method runs.
    ScopeTarget MakeScopeTarget() {
        ScopeTarget target;
        target.applied = [this] { return AppliedCameras(); };
        target.apply = [this](il::Object* cam) {
            if (!applied_.count(cam)) Apply(cam, true);
        };
        target.undo = [this](il::Object* cam) { Undo(cam); };
        // The drawn FOV stays on the render while the pose is held (Tick), so a tracked scope takes it then too.
        target.tracked = [this]() -> il::Object* {
            return !failed_ && camera_ && !rt_.Destroyed(camera_) && !applied_.count(camera_) && (active_ || FovOn(camera_)) ? camera_ : nullptr;
        };
        target.lookIn = [this](bool onHud) {
            float scale = 1;
            Quaternion level;
            return StandsInside(scale, level) && vr_->LookIn(camera_, onHud, cleanPosition_, level, scale);
        };
        target.lookAway = [this] { vr_->LookAway(); };
        target.lookAside = [this] { return vr_->LookAside(); };
        target.forward = [this](Vector3& out) {
            float scale = 1;
            Quaternion level;
            if (StandsInside(scale, level)) {
                // The glass shows what lies along the aim, which is the game's own answer.
                if (gates_.AllTruthy(profile_.vr.glass)) return false;
                out = Rotate(vr_->SightOf(false, cleanPosition_, level, scale).at.rotation, {0, 0, 1});
                return true;
            }
            if (!failed_ && camera_ && !rt_.Destroyed(camera_) && vr_->Away()) {
                out = Rotate(engine_.Rotation(engine_.TransformOf(camera_)), {0, 0, 1});
                return true;
            }
            if (failed_ || !active_ || !camera_) return false;
            out = Rotate(tracked_, {0, 0, 1});
            return true;
        };
        target.aimPoint = [this](float& x, float& y) {
            const bool on = !failed_ && aim_ && aim_->PointerAt(x, y);
#ifdef UHT_DEV_INPUT
            if (on && frame_ % kDevLogEveryFrames == 0 && pointerLogged_ != frame_) {
                pointerLogged_ = frame_;
                log::Line("dev: pointer drawn in game frame %d from the aim placed in frame %d", engine_.FrameCount(), frame_);
            }
#endif
            return on;
        };
        target.fail = [this](const std::exception& e) { Fail(e); };
        return target;
    }

    void ApplyAxes(view::Session& session) {
        session.GetPositionProcessor().SetTrackerPivotForward(static_cast<float>(profile_.axes.pivotForwardM));
    }

    std::vector<il::Object*> AppliedCameras() const {
        std::vector<il::Object*> cams;
        for (const auto& [cam, a] : applied_) cams.push_back(cam);
        return cams;
    }

    void UndoAll() {
        for (il::Object* cam : AppliedCameras()) Undo(cam);
    }

    void FramePutAway(bool applying) {
        if (!putAway_) return;
        try {
            putAway_->Frame(applying, CleanView());
        } catch (const std::exception& e) {
            DropPutAway(e.what());
        } catch (const Il2CppExceptionWrapper& w) {
            DropPutAway("a UnityEngine call threw " + il::Describe(static_cast<il::Object*>(w.ex)));
        } catch (...) {
            DropPutAway("a call to the game threw");
        }
    }

    // Everything else goes on without it.
    void DropPutAway(const std::string& why) {
        log::Line("put away: what the player puts away is drawn from now on, as %s", why.c_str());
        const std::unique_ptr<PutAway> dropped = std::move(putAway_);
        // Each throw is over one renderer, which is let go of, so this comes to an end.
        for (bool all = false; !all;) {
            try {
                dropped->Frame(false, CleanView());
                all = true;
            } catch (...) {
                log::Line("put away: one part could not be drawn again and stays hidden");
            }
        }
    }

    void Fail(const std::exception& e) {
        failed_ = true;
        log::Line("FATAL: %s; the backend stops and leaves the camera to the game", e.what());
        if (markerStarted_) view::PublishAimMarker(false, 0, 0, 0);
        if (stereo_) stereo_->Stop();
        inside_.Say(false);
        vr_->Fail("the backend has stopped");
        Scopes::Wait(false);
        Scopes::Repeat(false);
        const std::vector<il::Object*> cams = AppliedCameras();
        FramePutAway(false);
        // Fail runs inside a game call's handler, so what it throws would reach the game.
        try {
            if (vrising_) vrising_->Release();
            for (il::Object* cam : cams) Undo(cam);
            if (aim_) aim_->RestoreAll();
            if (camera_ && !rt_.Destroyed(camera_)) body_->TurnHead(camera_, nullptr, false, {0, 0, 0, 1});
            body_->HideOwnHead(false);
            if (widescreen_) widescreen_->Restore();
            body_->DropBody();
            if (trailmakers_) trailmakers_->Release();
        } catch (...) {
            log::Line("FATAL: putting the camera and crosshair back threw as well; they stay as the last frame left them");
        }
    }

    il::Object* ResolveCamera() {
        il::Object* found = nullptr;
        if (seats_) {
            found = seats_->Camera(0);
        } else if (!profile_.camera.path) {
            found = engine_.MainCamera();
        } else {
            const PathValue v = rt_.Evaluate(*profile_.camera.path, roots_);
            if (v.Ok()) found = engine_.CameraOf(v.value);
            else once_.Line("camera|" + v.detail, "view: camera " + profile_.camera.path->text + " unreadable: " + v.detail);
            if (!found && profile_.camera.elseMain) found = engine_.MainCamera();
        }
        if (found && rt_.Destroyed(found)) found = nullptr;
        if (found != camera_) {
            if (camera_ && !rt_.Destroyed(camera_)) Undo(camera_);
            camera_ = found;
            body_->CameraChanged();
            flight_ = {};
            log::Line(found ? "view: camera %s" : "view: no camera", found ? engine_.Name(found).c_str() : "");
            cameraSinceMs_ = NowMs();
        }
        return camera_;
    }

    // The clean view the gates measure from, as it was last worked out.
    GateView CleanView() const { return {camera_ != nullptr, cleanPosition_, cleanRotation_}; }

    std::string HeldBy() {
        if (NowMs() - cameraSinceMs_ < kCameraSettleMs) return kCameraSettling;
        if (vrising_) {
            std::string menu = vrising_->MenuOpen();
            if (!menu.empty()) return menu;
        }
        return gates_.GameHeld(CleanView());
    }

    // [players]: what holds only player `i`'s view, the gates read on its own item.
    std::string PlayerHeld(std::size_t i) {
        if (!seats_ || !seats_->Seated(i)) return {};
        return seats_->WithItemOf(i, [this] { return gates_.PlayerHeld(CleanView()); });
    }

    // [[camera_yaw]]: the yaw mode gives way to the camera's own up while one holds; said
    // once each time the answer changes.
    void FollowCameraYaw() {
        std::string why = gates_.CameraYaw(CleanView());
        applier_.ForceLocalYaw(!why.empty());
        if (why == cameraYaw_) return;
        if (why.empty()) log::Line("yaw: follows the yaw mode again");
        else log::Line("yaw: turns about the camera's own up: %s", why.c_str());
        cameraYaw_ = std::move(why);
    }

    bool Aiming() {
        for (const MemberPath& p : profile_.ads->aiming) {
            const PathValue v = rt_.Evaluate(p, roots_);
            if (v.Ok() && rt_.Truthy(v.value)) return true;
        }
        return false;
    }

    // On the game thread: Unity names the graphics API it opened the device with.
    std::string RendererName() {
        const MemberPath path = MemberPath::Parse("UnityEngine.SystemInfo.graphicsDeviceType");
        const PathValue v = rt_.Evaluate(path, roots_);
        rt_.Forget(path);
        return v.Ok() ? rt_.EnumName(v.value) : "a graphics API this build does not name (" + v.detail + ")";
    }

    void StartMarker() {
        markerStarted_ = true;
        const std::string name = RendererName();
        const view::Renderer renderer = name == "Direct3D11"   ? view::Renderer::D3D11
                                        : name == "Direct3D12" ? view::Renderer::D3D12
                                                               : view::Renderer::Other;
        view::StartAimMarker(renderer, name.c_str());
    }

    void Frame() {
        mirrors_.clear();
        mirrorHolds_.clear();
        weapons_.clear();
        marker_ = {};
        zoomBase_ = 0;
        if (seats_) AssignPlayers();
        inside_.Say(false);
        gates_.SayHeadset(vr_->KnowsHead());
        // Read only by the players after the first; player one's HeldBy reads the gates itself.
        if (!players_.empty()) gameHeld_ = gates_.GameHeld(CleanView());
        if (vrising_) {
            pvpHeld_ = gates_.PvpHeld(CleanView());
            vrising_->Frame(firstPerson_ && firstPerson_->On() && pvpHeld_.empty(), engine_.FrameCount());
        }
        FramePlayerOne();
        // Outside, a method that waited for the eyes runs where the game's own camera is, and one that is still to come
        // in this frame at once.
        InVr([this] {
            if (vr_->Up() && !inside_.Now()) WaitForEyes(false);
        });
        InStereo([this](Stereo& s) { AimStereo(s); });
        // Players after the first keep the game's own FOV (GameFov is player one's camera's).
        if (aim_) aim_->SetFovScale(1.0f);
        for (Player& p : players_) FramePlayer(p);
    }

    // The frame's pose on every camera it is for, to stay on until every camera has rendered.
    void ApplyForWholeRender() {
        if (active_) {
            Apply(camera_);
            for (il::Object* m : mirrors_) Apply(m);
        } else if (FovOn(camera_)) {
            Apply(camera_);
            for (il::Object* m : mirrors_)
                if (FovOn(m)) Apply(m);
        }
        for (const Player& p : players_)
            if (p.active && !applied_.count(p.camera)) Apply(p.camera);
    }

    bool OwnReticles() const { return profile_.players && profile_.players->reticle; }
    bool HasOwnReticle() const { return OwnReticles() && !seats_->Reticle(0).Null(); }
    std::string OwnReticleName() const { return "player 1's " + profile_.players->reticle->text; }
    // Whether a mark in the world shows the aim to a player who is inside the game.
    bool Marks() const { return profile_.reticle || HasOwnReticle(); }
    bool Dot() const { return profile_.reticle && profile_.reticle->dot; }

    // Player one's crosshair back where the game put it.
    void RestoreReticle() {
        if (profile_.reticle) aim_->Restore();
        if (OwnReticles()) aim_->RestoreOwn(0);
    }

    // The clean view for this frame: from the eye while first person is on and drawn, the
    // camera flying between the game's camera and the eye for a while after the player
    // switches it, else the game's camera. True while drawn from the eye; `flying` while
    // under way.
    bool FirstPersonFrame(il::Object* cam, const std::string& held, float gameFov, bool& flying) {
        cleanPosition_ = cameraPosition_;
        cleanRotation_ = cameraRotation_;
        flying = false;
        if (!firstPerson_) return false;
        const profile::FirstPerson& fp = firstPerson_->Section();
        using View = flight::Flight::View;
        View view = View::Held;
        Vector3 eye = cameraPosition_;
        Quaternion facing = cameraRotation_;
        bool waiting = false;
        if (trailmakers_) {
            // The game's first-person camera is on only while nothing holds first person back, so
            // a gate cuts to the game's own view and back.
            trailmakers_->Frame(*firstPerson_, held, cameraPosition_, cameraRotation_);
            if (!held.empty()) {
                view = View::Held;
            } else if (!firstPerson_->On()) {
                view = View::SwitchedOff;
            } else if (trailmakers_->AtEye()) {
                view = View::Drawn;
                eye = trailmakers_->Eye();
            } else if (trailmakers_->Taking()) {
                view = trailmakers_->Swoops() ? View::SwitchedOff : View::Held;
                waiting = true;
            }
        } else if (fp.gameEye) {
            // The game's camera is the eye once the module has had it there a frame. Until
            // then the game's last top-down view stands, which the flight in starts from (the
            // game jumps its camera to the eyes at once). A pvp gate keeps the game's camera;
            // any other gate holds only the head pose.
            if (!pvpHeld_.empty()) view = View::Held;
            else if (!firstPerson_->On()) view = View::SwitchedOff;
            else if (vrising_->AtEye()) view = View::Drawn;
            else {
                view = View::SwitchedOff;
                waiting = vrising_->Taking();
            }
        } else if (!firstPerson_->On()) {
            view = View::SwitchedOff;
        } else if (held.empty() && firstPerson_->TryView(eye, facing)) {
            view = View::Drawn;
        }
        // Trailmakers flies around the character's head, which a fast vehicle carries along.
        const Vector3 around = trailmakers_ ? trailmakers_->Head() : Vector3{};
        const flight::Flown live{ToShared(Difference(cameraPosition_, around)), ToShared(cameraRotation_), gameFov};
        // The frozen view is the game's from the frame before the wait began; an older one (build
        // mode, a world loaded under the same camera) is stale, and the live view stands.
        if (waiting && !waitedLastFrame_) waitFresh_ = lastGameFrame_ >= frame_ - 1;
        waitedLastFrame_ = waiting;
        if (waiting && !waitFresh_) waiting = false;
        if (waiting && flight_.Going() == flight::Flight::Way::None) {
            cleanPosition_ = Sum(FromShared(lastGame_.location), around);
            cleanRotation_ = FromShared(lastGame_.rotation);
            flight::Flown unused;
            flight_.Step(NowMs(), view, live, live, unused);
            return false;
        }
        if (view != View::Drawn && !waiting) {
            lastGame_ = live;
            lastGameFrame_ = frame_;
        }
        // An orthographic camera has no place to fly from: switching cuts.
        if (!engine_.Orthographic(cam)) {
            const flight::Flown game = fp.gameEye && view == View::Drawn ? lastGame_ : live;
            const flight::Flown at{ToShared(Difference(eye, around)), ToShared(facing), fp.fov > 0 ? fp.fov : gameFov};
            flight::Flown flown;
            const flight::Flight::Way was = flight_.Going();
            flying = flight_.Step(NowMs(), view, game, at, flown);
            if (flight_.Going() != was && flight_.Going() != flight::Flight::Way::None)
                log::Line(flight_.Going() == flight::Flight::Way::In ? "first person: the camera flies in to the eye"
                                                                     : "first person: the camera flies out to the game's");
            if (flying) {
                cleanPosition_ = Sum(FromShared(flown.location), around);
                cleanRotation_ = FromShared(flown.rotation);
                flownFov_ = flown.fov;
                return false;
            }
        }
        if (view != View::Drawn) return false;
        cleanPosition_ = eye;
        cleanRotation_ = facing;
        return true;
    }

    void RereadMasks() {
        if (!aim_ || NowMs() - masksAtMs_ < kMaskRereadMs) return;
        masksAtMs_ = NowMs();
        aim_->ReadMasks();
    }

    // [zoom] base: the game's un-zoomed FOV where the profile names it, else 0.
    double ReadZoomBase() {
        if (!profile_.zoom.base) return 0;
        const PathValue v = rt_.Evaluate(*profile_.zoom.base, roots_);
        return v.Ok() ? rt_.Number(v.value) : 0;
    }

    // What player one's camera is drawn at this frame, for the applier: the game's FOV, first
    // person's own, or the flight's between them. GameFov rescales it; where that changes the
    // FOV, drawnFov_ holds the one to draw. The aim's projections are scaled to the FOV drawn.
    view::DrawnFov DrawFov(il::Object* cam, float gameFov, double zoomBase, bool flying, bool firstPerson, const std::string& held) {
        // A first person that keeps the game's FOV flies at it too, so both are the game camera's.
        const double ownFov = firstPerson_ ? firstPerson_->Section().fov : 0;
        const view::DrawnFov fov = ownFov > 0 && flying        ? view::DrawnFov::Flown(flownFov_, flight_.Share())
                                   : ownFov > 0 && firstPerson ? view::DrawnFov::FirstPerson(ownFov)
                                   : flying                    ? view::DrawnFov(flownFov_)
                                                               : view::DrawnFov(gameFov);
        // In first person at the profile's FOV, that FOV is the un-zoomed one GameFov replaces,
        // and in a swoop to it the un-zoomed one goes there with the flight.
        fov_.SetBase(zoomBase);
        fov_.SetOwn(fov.whose == view::DrawnFov::Whose::GameCamera ? 0.0 : ownFov,
                    fov.whose == view::DrawnFov::Whose::FirstPerson ? 1.0 : fov.share);
        // GameFov: Camera.fieldOfView is vertical. The applier keeps the game's own FOV, so
        // zoom compensation's factor is the same at any GameFov; the camera is drawn at the
        // rescaled one, and every projection here goes through it.
        // A frame a gate holds (a menu, a load, a scripted camera) is kept out of the un-zoomed reference too: its camera is not the play camera.
        // So is a scope looked through in a headset, which no gate holds.
        const bool scoped = vr_->Up() && gates_.AllTruthy(profile_.vr.glass);
        const double drawn = fov_.Draw(fov.deg, flying || !held.empty() || scoped || (profile_.ads && Aiming()), ::cameraunlock::camera::FovAxis::Vertical, 1.0);
        const bool orthographic = engine_.Orthographic(cam);
        if (drawn != fov.deg && !orthographic) {
            drawnFov_ = static_cast<float>(drawn);
            gameFov_ = gameFov;
        }
        // The aim projects through the camera's projection as the game left it, at gameFov,
        // before Apply puts first person's or the flight's FOV on the camera for the render.
        if (aim_ && drawn != gameFov && !orthographic)
            aim_->SetFovScale(static_cast<float>(std::tan(gameFov * ::cameraunlock::camera::fov::kHalfDegToRad) / std::tan(drawn * ::cameraunlock::camera::fov::kHalfDegToRad)));
        return fov;
    }

    // V Rising: the views its cursor's aim is moved between; `on` only outside first person.
    void GiveVRisingViews(bool on, float gameFov, const Vec3& location, const Rot& rotation) {
        VRisingCamera::Views v;
        v.on = on;
        v.cleanEye = cleanPosition_;
        v.clean = cleanRotation_;
        v.verticalFov = gameFov;
        v.drawnVerticalFov = drawnFov_ > 0 ? drawnFov_ : gameFov;
        if (v.on) {
            v.trackedEye = FromShared(location);
            v.tracked = FromShared(rotation);
        }
        vrising_->SetViews(v);
    }

    void FramePlayerOne() {
        drawnFov_ = 0;
        inPlay_ = false;
        if (aim_) aim_->SetFovScale(1.0f);
        il::Object* cam = ResolveCamera();
        if (!cam) {
            active_ = false;
            firstPersonView_ = false;
            flying_ = false;
            flight_ = {};
            RestoreReticle();
            body_->HideOwnHead(false);
            FramePutAway(false);
            return;
        }
        // A camera still carrying last frame's pose or GameFov (a render with no post) is put
        // back first, so what is read below is the game's own.
        if (applied_.count(cam)) Undo(cam);
        RereadMasks();
        il::Object* t = engine_.TransformOf(cam);
        cameraPosition_ = engine_.Position(t);
        cameraRotation_ = engine_.Rotation(t);
        // What holds the whole view back (the game is not in play) also holds first person;
        // what holds only the head pose back (the toggle, no tracker) leaves it on.
        const auto heldBy = [this] {
            std::string why = HeldBy();
            return why.empty() ? PlayerHeld(0) : why;
        };
        // First person and the pose take the cutscene gates differently (CutsceneLifted); the
        // pose asks again when first person reached one.
        const ::uht::profile::FirstPersonAnswer asked =
            firstPerson_ ? ::uht::profile::AskForFirstPerson(heldBy) : ::uht::profile::FirstPersonAnswer{"", false};
        const std::string held = asked.standsForPose ? asked.held : heldBy();
        const std::string& firstPersonHeld = asked.held;
        inPlay_ = held.empty();
        const float gameFov = engine_.FieldOfView(cam);
        bool flying = false;
        const bool firstPerson = FirstPersonFrame(cam, firstPersonHeld, gameFov, flying);
        if (firstPerson != firstPersonView_) {
            firstPersonView_ = firstPerson;
            log::Line(firstPerson ? "first person: the view is from the character's eyes" : "first person: the game's own view");
        }
        flying_ = flying;
        Vec3 location = ToShared(cleanPosition_);
        Rot rotation = ToShared(cleanRotation_);
        zoomBase_ = ReadZoomBase();
        applier_.SetZoomBase(zoomBase_);
        const std::function<bool()> aiming = profile_.ads ? std::function<bool()>([this] { return Aiming(); }) : std::function<bool()>{};
        const view::DrawnFov fov = DrawFov(cam, gameFov, zoomBase_, flying, firstPerson, held);
        if (!profile_.cameraYaw.empty()) FollowCameraYaw();
        InVr([this] { inside_.Say(inPlay_ && Inside()); });
        // Inside, the head is the headset's, and the lens too.
        if (inside_.Now()) drawnFov_ = 0;
        static const std::string kInside = "the player's head is in the game itself";
        static const std::string kFlat = "the picture in the VR headset is flat";
        const std::string& poseHeld = !held.empty() || !vr_->Up() ? held : inside_.Now() ? kInside : kFlat;
        applier_.Compute(static_cast<std::uintptr_t>(frame_), location, rotation, fov, [&poseHeld] { return poseHeld; },
                         profile_.collision.enabled ? aim_->Query() : view::LeanQuery{}, aiming);
        pose::HeadPose head;
        const bool drawing = applier_.Last(head) && !vr_->Up();
        active_ = !inside_.Now() && (drawing || firstPerson || flying);
        FramePutAway(active_ || inside_.Now());
        il::Object* animator = firstPerson && !firstPerson_->Section().gameEye ? firstPerson_->Animator() : nullptr;
        if (vrising_) GiveVRisingViews(drawing && !firstPerson && !flying, gameFov, location, rotation);
        if (inside_.Now()) {
            // The head is not on the cameras until the eyes are drawn, and still turns the character's.
            Quaternion turn{0, 0, 0, 1};
            bool known = false;
            InVr([&] {
                float scale = 1;
                Quaternion level;
                known = StandsInside(scale, level);
                if (known) turn = Mul(vr_->SightOf(false, cleanPosition_, level, scale).at.rotation, Inverse(cleanRotation_));
            });
            body_->TurnHead(cam, animator, known, turn);
            body_->HideOwnHead(!profile_.firstPerson || firstPerson);
            return;
        }
        if (!active_) {
            if (profile_.reticle && aim_->Stuck()) {
                const Matrix4x4 clean = engine_.WorldToCameraMatrix(cam);
                aim_->Place(cam, {cleanPosition_, cleanRotation_, clean, clean}, 0, 0);
            }
            RestoreReticle();
            body_->TurnHead(cam, animator, false, {0, 0, 0, 1});
            body_->HideOwnHead(false);
            // GameFov draws the layer cameras too while the pose is off, so they stay lined up.
            CollectMirrors();
            if (weaponStuck_) CollectWeapons();
            return;
        }
        const Vector3 eye = FromShared(location);
        tracked_ = FromShared(rotation);
        pose_ = PoseBetween(cameraPosition_, cameraRotation_, eye, tracked_);
        move_ = {cleanPosition_, eye, Mul(tracked_, Inverse(cleanRotation_))};
        body_->TurnHead(cam, animator, drawing, move_.turn);
        // With first person the head shows until the camera is at the eye.
        body_->HideOwnHead(!profile_.firstPerson || firstPerson);
        PlaceReticle(cam, drawing, held);
        if (vrising_ && firstPerson && aim_) MarkVRisingAim(cam);
        CollectMirrors();
        CollectWeapons();
    }

    // Player one's crosshair, pointer and aim marker onto where the clean aim lands in the drawn view.
    void PlaceReticle(il::Object* cam, bool drawing, const std::string& held) {
        // [reticle] dot, for a game with no crosshair: the marker shows while the head pose is drawn
        // and no gate holds it, and gives way to the sights as they come up, where the free look
        // marker takes over in its mode.
        const float marker = profile_.ads ? applier_.MarkerOpacity() : 0.0f;
        const float opacity = Dot() && drawing && held.empty() ? std::max(marker, 1.0f - applier_.SightsUp()) : marker;
        const bool ownReticle = HasOwnReticle();
        if (OwnReticles() && !ownReticle) aim_->RestoreOwn(0);
        if (!profile_.reticle && !(opacity > 0) && !ownReticle) return;
        float x = 0, y = 0, ahead = 0;
        const Matrix4x4 clean = engine_.WorldToCameraMatrix(cam);
        const Aim::View view{cleanPosition_, cleanRotation_, clean, Mul(clean, pose_.viewInverse)};
        const bool seen = aim_->Project(cam, view.eye, view.rotation, view.tracked, x, y, ahead);
        if (ownReticle) {
            if (seen) aim_->PlaceOwn(0, cam, view, seats_->Reticle(0), OwnReticleName(), x, y);
            else aim_->RestoreOwn(0);
#ifdef UHT_DEV_INPUT
            if (frame_ % kDevLogEveryFrames == 0) log::Line("dev: player 1's crosshair %s at ndc %.3f %.3f", seen ? "placed" : "behind the eye", x, y);
#endif
        }
        if (profile_.reticle) {
            if (seen) aim_->Place(cam, view, x, y);
            else aim_->Restore();
            if (profile_.reticle->pointer)
                aim_->Point(cam, seen, x, y, Rotate(Inverse(tracked_), Rotate(cleanRotation_, {0, 0, 1})));
        }
#ifdef UHT_DEV_INPUT
        float px = 0, py = 0;
        if (profile_.reticle && frame_ % kDevLogEveryFrames == 0 && aim_->PointerAt(px, py))
            log::Line("dev: pointer at %.1f %.1f px (ndc %.3f %.3f, %s)", px, py, x, y, seen ? "in front" : "behind the eye");
#endif
        marker_ = {seen, x, y, opacity};
#ifdef UHT_DEV_INPUT
        if (opacity > 0 && frame_ % kDevLogEveryFrames == 0)
            log::Line("dev: marker %s at ndc %.3f %.3f, opacity %.2f", seen ? "seen" : "behind the eye", x, y, opacity);
#endif
    }

    // V Rising in first person: the cursor is hidden, so the marker shows where the
    // game's own aim lands, through the drawn view.
    void MarkVRisingAim(il::Object* cam) {
        Vector3 aimPoint{};
        if (!vrising_->AimPoint(aimPoint)) return;
        float x = 0, y = 0, ahead = 0;
        const bool seen = aim_->ProjectPoint(cam, aimPoint, Mul(engine_.WorldToCameraMatrix(cam), pose_.viewInverse), x, y, ahead);
        marker_ = {seen, x, y, 1.0f};
#ifdef UHT_DEV_INPUT
        if (frame_ % kDevLogEveryFrames == 0)
            log::Line("dev: aim marker %s at ndc %.3f %.3f on %.2f %.2f %.2f", seen ? "seen" : "behind the eye", x, y, aimPoint.x, aimPoint.y,
                      aimPoint.z);
#endif
    }

    // A player after the first: its own camera, tracker and lean, the game's gates,
    // and its own crosshair; the rest is player one's.
    void FramePlayer(Player& p) {
        const auto seat = static_cast<std::size_t>(p.index);
        il::Object* cam = seats_->Camera(seat);
        if (cam && rt_.Destroyed(cam)) cam = nullptr;
        if (cam != p.camera) {
            if (p.camera && !rt_.Destroyed(p.camera)) Undo(p.camera);
            p.camera = cam;
            p.sinceMs = NowMs();
            if (cam) log::Line("player %d: view: camera %s", p.index + 1, engine_.Name(cam).c_str());
            else log::Line("player %d: view: no camera", p.index + 1);
        }
        p.active = false;
        if (!cam) {
            if (OwnReticles()) aim_->RestoreOwn(p.index);
            return;
        }
        if (!p.applier) {
            // The player's port opens the first time it has a view to draw.
            view::Session& session = trackers_.Of(p.index);
            ApplyAxes(session);
            p.applier = std::make_unique<view::PoseApplier>(session);
            p.applier->SetHorizonLean(profile_.positionOnHorizon);
            p.applier->SetZoomCompensation(profile_.zoom.enabled);
        }
        il::Object* t = engine_.TransformOf(cam);
        const Vector3 position = engine_.Position(t);
        const Quaternion rotation = engine_.Rotation(t);
        std::string held = NowMs() - p.sinceMs < kCameraSettleMs ? std::string(kCameraSettling) : gameHeld_;
        if (held.empty()) held = PlayerHeld(seat);
        Vec3 location = ToShared(position);
        Rot turned = ToShared(rotation);
        p.applier->SetZoomBase(zoomBase_);
        p.applier->Compute(static_cast<std::uintptr_t>(frame_), location, turned, engine_.FieldOfView(cam), [&held] { return held; },
                           profile_.collision.enabled ? aim_->Query() : view::LeanQuery{}, {});
        pose::HeadPose head;
        p.active = p.applier->Last(head);
        if (!p.active) {
            if (OwnReticles()) aim_->RestoreOwn(p.index);
            return;
        }
        p.pose = PoseBetween(position, rotation, FromShared(location), FromShared(turned));
        if (!OwnReticles()) return;
        const Value& reticle = seats_->Reticle(seat);
        float x = 0, y = 0, ahead = 0;
        const Matrix4x4 clean = engine_.WorldToCameraMatrix(cam);
        const Aim::View view{position, rotation, clean, Mul(clean, p.pose.viewInverse)};
        const bool seen = !reticle.Null() && aim_->Project(cam, view.eye, view.rotation, view.tracked, x, y, ahead);
        if (seen) aim_->PlaceOwn(p.index, cam, view, reticle, "player " + std::to_string(p.index + 1) + "'s " + profile_.players->reticle->text, x, y);
        else aim_->RestoreOwn(p.index);
#ifdef UHT_DEV_INPUT
        if (frame_ % kDevLogEveryFrames == 0)
            log::Line("dev: player %d's crosshair %s at ndc %.3f %.3f", p.index + 1, seen ? "placed" : "not placed", x, y);
#endif
    }

    // [players]: this frame's seats, and a crosshair handed to another player put back first.
    void AssignPlayers() {
        if (!seats_->Assign() || !OwnReticles()) return;
        for (std::size_t i = 0; i < seats_->Count(); ++i) aim_->RestoreOwnUnless(static_cast<int>(i), seats_->Reticle(i));
    }

    void CollectMirrors() {
        for (const MemberPath& p : profile_.camera.mirror) {
            const PathValue v = rt_.Evaluate(p, roots_);
            if (!v.Ok()) {
                once_.Line("mirror|" + v.detail, "view: mirror " + p.text + " unreadable: " + v.detail);
                continue;
            }
            for (const Value& item : rt_.Items(v.value)) AddMirror(engine_.CameraOf(item));
        }
    }

    void AddMirror(il::Object* c) {
        if (!c || c == camera_ || engine_.Orthographic(c) || !engine_.Enabled(c)) return;
        if (std::find(mirrors_.begin(), mirrors_.end(), c) != mirrors_.end()) return;
        mirrors_.push_back(c);
        // The game's own code runs between here and the eyes.
        if (vr_->Up()) mirrorHolds_.emplace_back(rt_.Api(), c);
    }

    // [weapon] pass. With the pose put on per camera, the one entry in applied_ during a pass is
    // the camera it draws for.
    void StartWeaponPass() {
        if (!profile_.weapon || profile_.weapon->passType.empty()) return;
        if (!srp_ || framePose_)
            throw std::runtime_error("profile " + profile_.name + " (" + profile_.source + ") has [weapon] pass, which needs the pose put on per camera: a scriptable pipeline with the view_matrix mode");
        uht::hold::Require("weapon-view");
        try {
            InstallWeaponPass(rt_, profile_.weapon->passType, profile_.weapon->passMethod, [this](const Matrix4x4& own) {
                Matrix4x4 drawn = own;
                if (failed_ || weaponPassStopped_) return drawn;
                try {
                    drawn = HeldDrawn(own);
                } catch (const std::exception& e) {
                    StopWeaponPass(e.what());
                } catch (const Il2CppExceptionWrapper& w) {
                    StopWeaponPass("a UnityEngine call threw " + il::Describe(static_cast<il::Object*>(w.ex)));
                } catch (...) {
                    StopWeaponPass("a UnityEngine call threw something that is neither a managed nor a C++ exception");
                }
                return drawn;
            });
        } catch (const std::exception& e) {
            uht::hold::Missing("weapon-view", e.what());
        }
    }

    Matrix4x4 HeldDrawn(const Matrix4x4& own) {
        Matrix4x4 drawn;
        if (vr_->AtEye()) {
            il::Object* t = engine_.TransformOf(camera_);
            drawn = HeldFromEye(own, engine_.ProjectionMatrix(camera_), ToLocal(cleanPosition_, cleanRotation_, engine_.Position(t), engine_.Rotation(t)));
        } else {
            const bool posed = applied_.size() == 1 && applied_.begin()->second.posed;
            const float right = stereo_ ? stereo_->Right() : 0;
            // A level's first frames are drawn before the player's camera is known.
            if (!posed && (right == 0 || !camera_ || rt_.Destroyed(camera_))) return own;
            const LocalPose head = posed ? applied_.begin()->second.pose.local : LocalPose{};
            drawn = HeldProjection(own, engine_.ProjectionMatrix(posed ? applied_.begin()->first : camera_), ToTheRight(head, right));
        }
        if (!std::exchange(weaponPassDrawn_, true)) uht::hold::Installed("weapon-view");
        return drawn;
    }

    void StopWeaponPass(const std::string& why) {
        weaponPassStopped_ = true;
        uht::hold::Missing("weapon-view", "what the player holds is drawn by the game's own projection: " + why);
    }

    // [weapon] cameras: only a camera under the tracked one is drawn from the posed transform, so only
    // that one can be turned from the drawn view. A mirror is posed whole, which would undo the turn.
    void CollectWeapons() {
        if (!profile_.weapon || profile_.weapon->cameras.empty()) return;
        il::Object* under = engine_.TransformOf(camera_);
        // Only a path the game lacks holds the pose: a camera that is not one this frame, or
        // not under the tracked camera (a third-person view), is the game's state, not a fault.
        std::string stuck;
        for (const MemberPath& p : profile_.weapon->cameras) {
            const PathValue v = rt_.Evaluate(p, roots_);
            if (!v.Ok()) {
                once_.Line("weapon|" + p.text + "|" + v.detail, "weapon: camera " + p.text + " unreadable: " + v.detail);
                if (v.status == PathStatus::Missing && stuck.empty()) stuck = "[weapon] " + p.text + " names what the game does not have: " + v.detail;
                continue;
            }
            il::Object* c = engine_.CameraOf(v.value);
            if (!c) {
                once_.Line("weapon|none|" + p.text, "weapon: " + p.text + " is no camera");
                continue;
            }
            const bool mirror = std::find(mirrors_.begin(), mirrors_.end(), c) != mirrors_.end();
            if (c == camera_ || mirror || engine_.Orthographic(c)) {
                once_.Line("weapon|own|" + p.text, "weapon: " + p.text + " is " +
                                                       (c == camera_ ? "the tracked camera itself" : mirror ? "a [camera] mirror" : "orthographic") +
                                                       ", so it is not turned for the weapon");
                continue;
            }
            if (!engine_.IsChildOf(engine_.TransformOf(c), under)) {
                once_.Line("weapon|apart|" + p.text,
                           "weapon: camera " + engine_.Name(c) + " (" + p.text + ") is not under the tracked camera, so the head pose never reaches it; drawn as the game left it");
                continue;
            }
            if (std::find(weapons_.begin(), weapons_.end(), c) == weapons_.end()) weapons_.push_back(c);
        }
        weaponStuck_ = !stuck.empty();
        if (stuck.empty()) uht::hold::Ready("weapon-view");
        else uht::hold::Missing("weapon-view", stuck);
    }

    // Each [weapon] camera drawn with player one's pose: its view from the drawn one (the posed
    // transform it hangs under), turned so the clean aim, the one the reticle is placed on, lands
    // on the weapon where the world's projection puts it. The camera's own projection is the one
    // it last drew with, as the game sets a weapon pass's FOV inside the render (Jump Space's
    // FirstPersonCamera.Execute); while that FOV eases, the turn is a frame behind it.
    void TurnWeapons(il::Object* cam, Applied& a) {
        const Matrix4x4 world = engine_.ProjectionMatrix(cam);
        const Vector3 aim = Rotate(cleanRotation_, {0, 0, 1});
        for (il::Object* w : weapons_) {
            engine_.ResetWorldToCameraMatrix(w);
            const Matrix4x4 drawn = engine_.WorldToCameraMatrix(w);
            const Matrix4x4 own = engine_.ProjectionMatrix(w);
            engine_.SetWorldToCameraMatrix(w, WeaponView(drawn, aim, world.At(0, 0) / own.At(0, 0), world.At(1, 1) / own.At(1, 1)));
            a.weapons.push_back(w);
            if (turned_.insert(w).second) {
                const std::string name = engine_.Name(w);
                once_.Line("weapon|on|" + name, "weapon: camera " + name + " is drawn turned from the posed view, so the clean aim lands on the weapon where the world's projection puts it");
            }
        }
    }

    bool Tracks(il::Object* cam) const {
        return camera_ && (cam == camera_ || std::find(mirrors_.begin(), mirrors_.end(), cam) != mirrors_.end());
    }

    // The pose a camera is drawn with this frame, or null when it is drawn as the game left it.
    const Pose* PoseFor(il::Object* cam) const {
        if (active_ && Tracks(cam)) return &pose_;
        for (const Player& p : players_)
            if (p.active && p.camera == cam) return &p.pose;
        return nullptr;
    }

    // GameFov is drawn on player one's camera this frame, with or without the head pose, and on
    // a camera tracked with it at the same FOV (a layer of the same picture); one at another FOV
    // (a weapon's own) keeps it, as the game's FOV setting leaves it.
    bool FovOn(il::Object* cam) const {
        if (!cam || drawnFov_ <= 0) return false;
        if (cam == camera_) return true;
        return Tracks(cam) && !engine_.Orthographic(cam) && engine_.FieldOfView(cam) == gameFov_;
    }

    void Apply(il::Object* cam, bool fromScope = false) {
        const Pose* pose = PoseFor(cam);
        const bool fovOn = FovOn(cam);
        if (!pose && !fovOn) return;
        Applied a;
        if (pose) ApplyPose(cam, pose, a, fromScope);
        if (fovOn) {
            if (!a.projected) {
                a.projected = true;
                a.fov = engine_.FieldOfView(cam);
            }
            engine_.SetFieldOfView(cam, drawnFov_);
            // A projection the game set before the render (temporal antialiasing's jitter) was
            // built at its own FOV and would stand; its jitter is lost for the frames GameFov is set.
            if (!engine_.ResetProjectionMatrix(cam)) once_.Line("fov|reset", "fov: Camera.ResetProjectionMatrix is stripped from this build; a projection the game sets itself keeps its own FOV");
            a.fovReset = true;
        }
        // A [[scope]] runs in the game's update, before this frame's weapon cameras are read; only the render needs them.
        if (pose && cam == camera_ && !fromScope && !weapons_.empty()) TurnWeapons(cam, a);
        applied_[cam] = a;
        if (pose && cam == camera_) body_->CarryFollows(move_);
    }

    // `pose` is pose_ for player one (first person and flight are its) or a player's own.
    void ApplyPose(il::Object* cam, const Pose* pose, Applied& a, bool fromScope) {
        a.posed = true;
        a.pose = *pose;
        if (mode_ == ApplyMode::ViewMatrix) {
            engine_.ResetWorldToCameraMatrix(cam);
            engine_.SetWorldToCameraMatrix(cam, Mul(engine_.WorldToCameraMatrix(cam), a.pose.viewInverse));
        } else {
            il::Object* t = engine_.TransformOf(cam);
            a.position = engine_.Position(t);
            a.rotation = engine_.Rotation(t);
            // A [[scope]] can run after the game has moved the camera and before this frame's
            // pose is worked out, so player one's camera takes last frame's pose relative to
            // where it is now. First person and flight keep the world move: their eye is not
            // near the game camera, and a turn of it would swing the eye by metres.
            a.local = fromScope && cam == camera_ && !firstPersonView_ && !flying_;
            if (a.local) {
                Vector3 eye;
                Quaternion turned;
                FromLocal(a.pose.local, a.position, a.rotation, eye, turned);
                engine_.SetPosition(t, eye);
                engine_.SetRotation(t, turned);
            } else {
                engine_.SetPosition(t, MultiplyPoint(a.pose.viewMove, a.position));
                engine_.SetRotation(t, Mul(a.pose.viewTurn, a.rotation));
            }
        }
        const float nearClip = engine_.NearClip(cam);
        float nearPlane = nearClip;
        if ((firstPersonView_ || flying_) && pose == &pose_) {
            const profile::FirstPerson& fp = firstPerson_->Section();
            nearPlane = static_cast<float>(fp.nearClipM);
            a.orthographic = engine_.Orthographic(cam);
            if (a.orthographic && fp.fov <= 0)
                throw std::runtime_error("[first_person] camera " + engine_.Name(cam) + " is orthographic, so the profile must give a fov");
            a.projected = true;
            a.fov = engine_.FieldOfView(cam);
            // Only an orthographic camera is switched: some builds strip the setter.
            if (a.orthographic) engine_.SetOrthographic(cam, false);
            if (flying_) engine_.SetFieldOfView(cam, static_cast<float>(flownFov_));
            else if (fp.fov > 0) engine_.SetFieldOfView(cam, static_cast<float>(fp.fov));
        } else if (nearClip < profile_.camera.minNearClip) {
            nearPlane = static_cast<float>(profile_.camera.minNearClip);
        }
        if (nearPlane != nearClip) {
            a.nearClip = nearClip;
            a.nearChanged = true;
            engine_.SetNearClip(cam, nearPlane);
        }
    }

    void Undo(il::Object* cam) {
        auto it = applied_.find(cam);
        if (it == applied_.end()) return;
        const Applied a = it->second;
        applied_.erase(it);
        if (a.posed && cam == camera_) body_->DropFollows();
        for (il::Object* w : a.weapons)
            if (!rt_.Destroyed(w)) engine_.ResetWorldToCameraMatrix(w);
        if (rt_.Destroyed(cam)) return;
        if (a.posed) UndoPose(cam, a);
        if (a.nearChanged) engine_.SetNearClip(cam, a.nearClip);
        if (a.projected) {
            if (a.orthographic) engine_.SetOrthographic(cam, true);
            engine_.SetFieldOfView(cam, a.fov);
            if (a.fovReset) engine_.ResetProjectionMatrix(cam);
        }
    }

    void UndoPose(il::Object* cam, const Applied& a) {
        if (mode_ == ApplyMode::ViewMatrix) {
            engine_.ResetWorldToCameraMatrix(cam);
            return;
        }
        il::Object* t = engine_.TransformOf(cam);
        if (mode_ == ApplyMode::Transform) {
            engine_.SetPosition(t, a.position);
            engine_.SetRotation(t, a.rotation);
        } else if (a.local) {
            Vector3 position;
            Quaternion rotation;
            BackFromLocal(a.pose.local, engine_.Position(t), engine_.Rotation(t), position, rotation);
            engine_.SetPosition(t, position);
            engine_.SetRotation(t, rotation);
        } else {
            engine_.SetPosition(t, MultiplyPoint(RigidInverse(a.pose.viewMove), engine_.Position(t)));
            engine_.SetRotation(t, Mul(Inverse(a.pose.viewTurn), engine_.Rotation(t)));
        }
    }

    profile::Profile profile_;
    Runtime rt_;
    Engine engine_;
    view::Trackers trackers_;
    view::PoseApplier applier_;
    std::string cameraYaw_;
    Runtime::Roots roots_;
    Gates gates_;
    std::unique_ptr<PlayerSeats> seats_;
    std::unique_ptr<Aim> aim_;
    std::unique_ptr<Body> body_;
    std::unique_ptr<PutAway> putAway_;
    std::unique_ptr<FirstPerson> firstPerson_;
    std::unique_ptr<VRisingCamera> vrising_;
    std::unique_ptr<TrailmakersCamera> trailmakers_;
    std::unique_ptr<Widescreen> widescreen_;
    // Widescreen as the watcher last read it, set on its thread.
    std::atomic<bool> widescreenOn_{true};
    std::unique_ptr<Scopes> scopes_;
#ifdef UHT_DEV_INPUT
    DevCalls devCalls_{rt_, roots_};
    int pointerLogged_ = -1;
#endif
    OnceLog once_;
    // The cameras already named in the log as rendering, drawn with the pose, and turned for [weapon].
    std::unordered_set<il::Object*> rendered_;
    std::unordered_set<il::Object*> drawn_;
    std::unordered_set<il::Object*> turned_;

    // 3D, null where the game has none; looked for on the first tick, as Unity answers on the game's thread.
    std::unique_ptr<Stereo> stereo_;
    bool stereoLooked_ = false;
    bool stereoAimLooked_ = false;
    // aim_ is for more than what is in a headset's glass.
    bool aimsFlat_ = false;
    bool stereoAim_ = false;

    FrameEnds frameEnds_{rt_, engine_};
    // The player inside the game with a VR headset on.
    std::unique_ptr<Vr> vr_;
    // This frame's end is sure to come, for what is drawn after it.
    bool vrFrameEnds_ = false;
    // This frame's scene is left to the player's eyes.
    InsideAnswer inside_;
    cameraunlock::camera::LeanClamp vrLean_, vrRise_;
    Vector3 vrLeanFrom_{};
    double vrLeanAtMs_ = 0;

    // How the pose goes on a camera, fixed at startup.
    std::string pipeline_;
    ApplyMode mode_ = ApplyMode::ViewMatrix;
    bool srp_ = false;
    bool framePose_ = false;

    bool failed_ = false;
    int frame_ = -1;
    // The last frame whose end took what each_eye methods kept.
    int keptAt_ = -1;
    bool markerStarted_ = false;
    Marker marker_;

    // Player one's camera as the game left it this frame, and the cameras drawn with it.
    il::Object* camera_ = nullptr;
    double cameraSinceMs_ = 0;
    Vector3 cameraPosition_{};
    Quaternion cameraRotation_{0, 0, 0, 1};
    std::vector<il::Object*> mirrors_;
    std::vector<GcHold> mirrorHolds_;
    std::vector<il::Object*> weapons_;
    bool weaponStuck_ = false;
    bool weaponPassDrawn_ = false;
    bool weaponPassStopped_ = false;
    double masksAtMs_ = 0;

    // First person and the flight between the game's camera and the eye.
    flight::Flight flight_;
    // The game's camera on the last frame that was not drawn from the eye: where a flight
    // in starts when the game's own camera is the eye (eye = "game"). For Trailmakers it is
    // measured from the character's head.
    flight::Flown lastGame_{};
    int lastGameFrame_ = -10;
    bool waitedLastFrame_ = false;
    bool waitFresh_ = false;
    bool firstPersonView_ = false;
    bool flying_ = false;
    double flownFov_ = 0;

    // This frame's holds and player one's pose.
    std::string gameHeld_;
    std::string pvpHeld_;
    // Nothing of the game's holds player one's view: its own camera is in play.
    bool inPlay_ = false;
    bool active_ = false;
    Vector3 cleanPosition_{};
    Quaternion cleanRotation_{0, 0, 0, 1};
    Quaternion tracked_{0, 0, 0, 1};
    Pose pose_;
    HeadMove move_{};
    std::vector<Player> players_;

    double zoomBase_ = 0;
    // GameFov on player one's camera; drawnFov_ is this frame's, 0 for the game's own.
    view::FovOverride fov_{"the view", profile_.keepGameFov};
    float drawnFov_ = 0;
    // Player one's camera's own FOV this frame, for the cameras tracked with it.
    float gameFov_ = 0;

    std::unordered_map<il::Object*, Applied> applied_;
};

Backend* g_backend = nullptr;

}  // namespace

void Start(const Config& config, profile::Profile profile) {
    if (const std::string no = profile::Unsupported(profile); !no.empty()) throw std::runtime_error(profile.source + ": " + no);
    const bool aiming = profile.ads.has_value();
    const bool firstPerson = profile.firstPerson.has_value();
    // Before the backend is built: the V Rising camera module hooks the game while it is made.
    cameraunlock::hooks::InitializeHooksOrThrow();
    {
        Runtime rt(il2cpp::Get());
        WaitForFirstFrame(rt);
    }
    g_backend = new Backend(config, std::move(profile));
    g_backend->Install();
    std::function<void()> toggleFirstPerson;
    if (firstPerson)
        toggleFirstPerson = [] {
            if (FirstPerson* f = g_backend->FirstPersonView()) f->Toggle();
        };
    hotkeys::Register(config, g_backend->Trackers(), aiming, std::move(toggleFirstPerson));
}

}  // namespace uht::unity
