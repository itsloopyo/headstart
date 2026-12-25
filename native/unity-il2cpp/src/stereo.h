// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <unordered_set>
#include <vector>

#include "camera_stacks.h"
#include "frame_ends.h"
#include "pipeline_ui.h"
#include "profile.h"
#include "runtime.h"
#include "scene_canvases.h"
#include "screen_cameras.h"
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
    static std::unique_ptr<Stereo> Create(Runtime& rt, Engine& engine, FrameEnds& ends, const profile::Stereo& section, const std::string& renderer,
                                          const std::string& pipeline);

    // Whether the player has it on, and nothing of it has failed.
    bool Wanted() const { return !stopped_ && pictures_.Wanted(); }

    // Whether this frame is drawn in 3D.
    bool On() const { return slot_ >= 0; }
    // The scene's cameras are drawing from the right eye now.
    bool SecondEye() const { return secondEye_; }
    // How far to its right the camera that is drawing stands for the second eye, or 0.
    float Right() const { return moved_ ? right_ : 0; }

    // Once a frame, on a tick that does not wait. `start` runs once, before the first frame in 3D.
    void BeginFrame(bool atEye, const std::function<void()>& start);
    // No frame in 3D, as a VR headset has the picture. What 3D holds goes back.
    void Rest();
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
    // cameras; what it put on stays on after. `before` runs then, ahead of the cameras' drawing from the right eye.
    void FrameDrawn(const std::function<void()>& poseAgain, const std::function<void()>& before);
    // In `before`: runs that with the camera, which has the head pose on it, at the right eye.
    void AtRight(il::Object* cam, const std::function<void()>& run);

    // Whatever 3D holds of the game's goes back, and no more is drawn.
    void Fail(const std::string& why);
    void Stop();

private:
    Stereo(Runtime& rt, Engine& engine, FrameEnds& ends, StereoEngine calls, const profile::Stereo& section, const std::string& renderer, const std::string& pipeline);

    void Off();
    void GiveBack();
    void Say();
    void DrawRight(const std::function<void()>& poseAgain, const std::function<void()>& before);
    void RememberCameras();
    bool DrawCameras();
    void Move(il::Object* cam);
    // Whether the scene's camera `at` goes to the second eye. A background stays at the horizon.
    bool Moves(std::size_t at) const;
    void HoldCanvases();
    // Whether the scene's camera `at` draws over one with depth, and is no background.
    bool OverDepth(std::size_t at) const;
    void MoveRight(il::Object* cam, float move);
    void PutBack();
    void StandAsBefore();

    Runtime& rt_;
    Engine& engine_;
    FrameEnds& ends_;
    const StereoEngine calls_;
    StereoPictures pictures_;
    const profile::Stereo section_;
    const bool scriptable_;
    // It sets a camera's view up before it says the camera is about to draw, so the eye is moved ahead of that.
    const bool hdrp_;
    // Made with the first frame that is drawn in 3D.
    std::unique_ptr<TemporalEffects> temporal_;
    std::unique_ptr<SceneCanvases> canvases_;

    // Null in the built-in pipeline.
    std::unique_ptr<PipelineUi> pipelineUi_;
    std::unique_ptr<CameraStacks> stacks_;

    ScreenCameras screen_;
    // How many of the first of those draw the scene.
    std::size_t scene_ = 0;
    std::unordered_set<std::size_t> said_;

    int slot_ = -1;
    stereo::Plan plan_;
    bool started_ = false;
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
    float right_ = 0;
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
