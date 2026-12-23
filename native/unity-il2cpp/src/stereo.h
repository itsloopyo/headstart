// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <unordered_set>
#include <vector>

#include "profile.h"
#include "runtime.h"
#include "stereo_engine.h"
#include "stereo_pictures.h"
#include "temporal_effects.h"
#include "unity_engine.h"

namespace uht::unity {

// 3D; the Mono host's Seams/Stereo.cs. The frame the game draws is the left eye's. Once it is done, HUD and
// all, the scene's cameras are drawn again from the right eye, each through the backend's own camera hooks,
// so the head pose goes on as it did the first time. native/common's stereo_presenter.h packs the pictures as
// the frame is shown.
//
// A call that throws leaves a frame half drawn: call Fail, and 3D is off until the game is started again.
class Stereo {
public:
    // Null, with the feature line saying why, in a game 3D cannot be drawn in. `renderer` is Unity's name for
    // the graphics API the game draws with, `pipeline` its render pipeline's class, empty for the built-in one.
    static std::unique_ptr<Stereo> Create(Runtime& rt, Engine& engine, const profile::Stereo& section, const std::string& renderer,
                                          const std::string& pipeline);

    // Whether this frame is drawn in 3D.
    bool On() const { return slot_ >= 0; }
    // The scene's cameras are drawing from the right eye now.
    bool SecondEye() const { return secondEye_; }

    // Every script's LateUpdate has run this frame.
    void LateUpdated();
    // Whether the frame's tick has come before that and is to wait for the next.
    bool Waits(int frame);
    // Once a frame, on a tick that does not wait. `start` runs once, before the first frame in 3D.
    void BeginFrame(const std::function<void()>& start);
    // Where the crosshair is in the left eye's picture, 0 to 1 from the top left, and how far off what it is on is.
    void AimAt(float x, float y, float distance);
    // The part of the screen a camera draws, from the bottom left.
    Rect ViewOf(il::Object* cam) const { return calls_.Rect(cam); }
    Matrix4x4 WorldToCamera(il::Object* cam) const { return calls_.View(cam); }
    // A camera is about to draw, with the head pose on it already; and has drawn, with it still on.
    void BeforeCamera(il::Object* cam);
    void AfterCamera(il::Object* cam);
    // A scriptable pipeline has drawn `cameras`.
    void PipelineDrew(il::Object* cameras);
    // The frame is drawn, HUD and all, and is no longer On. `poseAgain` puts back on what the head pose puts on ahead of the
    // cameras; what it put on stays on after.
    void FrameDrawn(const std::function<void()>& poseAgain);

    // Whatever 3D holds of the game's goes back, and no more is drawn.
    void Fail(const std::string& why);
    void Stop();

private:
    Stereo(Runtime& rt, Engine& engine, StereoEngine calls, double screenM, const std::string& renderer, const std::string& pipeline);

    void Off();
    void GiveBack();
    void Collect();
    void RaiseHud();
    void Say();
    // Whether everything a frame in 3D needs is in place.
    bool Ready(const std::function<void()>& start);
    void DrawRight(const std::function<void()>& poseAgain);
    void RememberCameras();
    bool DrawCameras();
    void EmitStackedCanvases(il::Object* base);
    bool DrawnWithAnother(il::Object* cam);
    void Move(il::Object* cam);
    // Whether the scene's camera `at` draws over one with depth, and is no background.
    bool OverDepth(std::size_t at) const;
    void MoveRight(il::Object* cam, float move);
    // Notes where a transform under the moved camera stands; one that `rides` goes with the camera.
    void Note(il::Object* transform, bool rides);
    void NoteChildren(il::Object* transform);
    void PutBack();
    void StandAsBefore();
    void TakePipelineUi();

    Runtime& rt_;
    Engine& engine_;
    const StereoEngine calls_;
    StereoPictures pictures_;
    const double screenM_;
    const bool scriptable_;
    // It sets a camera's view up before it says the camera is about to draw, so the eye is moved ahead of that.
    const bool hdrp_;
    // Made with the first frame that is drawn in 3D.
    std::unique_ptr<TemporalEffects> temporal_;

    // The canvases that lie over the screen, which URP and HDRP draw into the scene's own picture since
    // Unity 2021.2. Told not to, Unity draws them once the pipeline is done, as it always did.
    const il::Method* features_ = nullptr;
    il::Field* drawsUi_ = nullptr;
    bool tookUi_ = false;
    // URP's kind of a camera, null without a URP that stacks cameras: one that draws over another's picture
    // draws with that one and never by itself.
    il::Class* cameraData_ = nullptr;
    il::Field* cameraKind_ = nullptr;
    // The cameras stacked over one of URP's.
    il::Field* cameraStack_ = nullptr;
    // Gives a camera the canvases it shows, which Unity does itself for a frame's cameras and for the one that
    // Camera.Render draws, and not for those stacked over that one.
    StaticMember emitCanvases_;

    // The cameras that draw to the screen, in the order they draw.
    std::vector<il::Object*> cameras_;
    std::vector<float> depths_;
    std::vector<bool> flat_;
    GcHold camerasHold_;
    std::size_t scene_ = 0;
    // The views of those with depth, and whether they are one picture.
    std::vector<unity::Rect> views_;
    bool onePicture_ = false;
    // HUD cameras that draw over the whole scene for this frame, the depths the game has them at and ours.
    struct Raised {
        il::Object* cam;
        float depth;
        float over;
        GcHold hold;
    };
    std::vector<Raised> raised_;
    std::unordered_set<std::size_t> said_;

    int slot_ = -1;
    stereo::Plan plan_;
    bool started_ = false;
    // The frames LateUpdated and FrameDrawn last came in.
    int lateUpdatedIn_ = -2;
    int drawnIn_ = -2;
    unsigned long long watchAgain_ = 0;
    bool watched_ = false;
    bool saidPutBack_ = false;
    bool tookLeft_ = false;
    bool secondEye_ = false;
    bool stopped_ = false;

    // Where a camera's transform was, under its parent.
    struct Stood {
        il::Object* transform;
        Vector3 local;
        GcHold hold;
    };
    // The scene's cameras before they drew the second eye.
    std::vector<Stood> before_;
    // Those with a rendering path of their own under HDRP.
    struct Path {
        il::Object* cam;
        int path;
        GcHold hold;
    };
    std::vector<Path> paths_;
    // The camera that stands at the right eye now, with what goes back after it.
    il::Object* moved_ = nullptr;
    Vector3 movedFrom_{}, movedTo_{}, along_{};
    // What is under it, each parent ahead of its children.
    struct Under {
        il::Object* transform;
        Vector3 local;
        Vector3 at;
        bool rides;
        GcHold hold;
    };
    std::vector<Under> under_;
    // It and the cameras under it that draw as part of it, with the views they had.
    struct View {
        il::Object* cam;
        GcHold hold;
        Matrix4x4 was{};
        // What we set, for a view that does not follow its transform.
        std::optional<Matrix4x4> set;
    };
    std::vector<View> movedViews_;
};

}  // namespace uht::unity
