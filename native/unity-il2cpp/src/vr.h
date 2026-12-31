// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <functional>
#include <memory>
#include <string>
#include <unordered_set>
#include <vector>

#include "camera_stacks.h"
#include "eye_pictures.h"
#include "hdrp_settings.h"
#include "own_matrices.h"
#include "pipeline_ui.h"
#include "runtime.h"
#include "screen_cameras.h"
#include "stereo_engine.h"
#include "scene_canvases.h"
#include "temporal_effects.h"
#include "unity_engine.h"
#include "unity_vr_frames.h"
#include "vr_engine.h"
#include "vr_eyes.h"

namespace uht::unity {

// The player stands inside the game with a VR headset on, for as long as HeadStart's app says so. The game's own
// frame has the HUD alone in it, over nothing. Once it is done, the scene's cameras are drawn again from each of the
// player's eyes, into textures of ours, and native/common's unity_vr_frames.h hands the three to the app. A frame
// with no world in it goes out as it is on the screen. With VR down nothing here touches the game. The Mono host's
// Seams/Vr.cs.
//
// A scriptable pipeline draws the HUD's cameras into the scene's own picture, so there the eyes have those as well,
// and the HUD is the canvases that lie over the screen. URP's stacked cameras that draw the HUD are the exception: they
// can be stacked over another camera, and are, over one of ours that draws nothing.
class Vr {
public:
    struct Game {
        // Why the player cannot be inside this game, or empty; and Unity's name for the graphics API it draws with.
        // Both are asked for once, when VR first comes up.
        std::function<std::string()> refusal;
        std::function<std::string()> renderer;
        // Before the first picture for a headset.
        std::function<void()> start;
        // Unity's own is empty.
        std::string pipeline;
        // [vr] centred.
        bool centred = false;
    };
    Vr(Runtime& rt, Engine& engine, Game game);

    // VR is up, and what the game draws goes to the headset.
    bool Up() const { return up_; }
    // It is known as well where the player's head is.
    bool KnowsHead() const { return up_ && seen_.id != 0; }
    // In metres from where the player's eyes are with no lean: to the right, up and ahead.
    const Vector3& Head() const { return seen_.head; }
    // How many metres above the game's camera that is, for one who has their eyes set higher.
    float Raise() const { return seen_.raise; }
    Matrix4x4 Lens(int eye, float nearPlane, float farPlane) const;

    // Before any of the game's code runs in a frame: its frame rate limit is its own again.
    void GivePaceBack();
    // At the frame's start. Whether VR has gone up or down.
    bool BeginFrame();
    // Before any camera draws: leaves the HUD alone on the screen. `follow` are the cameras that go where the head
    // goes, first the one it moves. False, with nothing changed, when no camera draws a scene across the screen, or
    // that first one is not among those that do: the game shows another view.
    bool TakeScene(const std::vector<il::Object*>& follow);
    // Before each camera draws.
    void BeforeCamera(il::Object* cam);

    // The frame is drawn: reads once more where the head is, as late as can be, and waits for that where the last
    // picture was drawn from the same. False when it is not known, or the headset has gone since the frame began.
    bool LookAgain();
    // Whether `cam` is still there to draw the scene TakeScene found, as the game's own code has run since. Leaves
    // out what is not.
    bool StillDraws(il::Object* cam);
    struct Stand {
        // The game's camera, and the way the player's own room is turned there.
        Vector3 from;
        Quaternion level;
        // How far the head has moved from there in that room, in the game's units, of which a metre has `scale`.
        Vector3 lean;
        float scale;
        VrEyes::Near nearest;
    };
    // What the player looks at through a scope or binoculars: the world as the game's own camera sees it from Stand::from.
    struct Glass {
        Quaternion turn;
        // How high and wide that is, in degrees.
        float field;
        // Where the shot goes.
        Vector3 aim;
        // The cameras that draw the gun in the player's hands, which stands between the eye and the glass.
        std::vector<il::Object*> held;
    };
    // Draws the scene from both eyes, and then what is in `glass`, null for none. `eachEye` runs with the cameras at each, before they draw, and is given the middle
    // of the head. `after` runs once the eye is drawn. False if the game took a camera away meanwhile, and there are no
    // two eyes to show.
    bool DrawEyes(const std::vector<il::Object*>& follow, const Stand& stand, const Glass* glass, const std::function<void(const Placed& head)>& eachEye,
                  const std::function<void()>& after);
    // While an eye is about to be drawn: whether the camera the head moves sees through a lens that is centred where it
    // looks and holds all the eye sees, or through the eye's own.
    void CentreLens(bool centred) { eyes_->CentreLens(centred); }
    // Before the eyes are drawn, what the player sees from there, with the room and the head as in Stand.
    Sight SightOf(bool hud, const Vector3& from, const Quaternion& level, float scale) const;
    // Has that camera see it, for what the game works out by the camera until LookAway. False, and nothing changed,
    // while an eye is drawn, or it does so already. For what goes on the HUD only what a point of the world is
    // projected by goes to the head, and else the camera itself.
    bool LookIn(il::Object* cam, bool hud, const Vector3& from, const Quaternion& level, float scale);
    void LookAway();
    // LookAway for the time being: what is answered has the camera see it again. Null where it does not.
    std::function<void()> LookAside();
    // The scene is being drawn from one of the eyes.
    bool AtEye() const { return eyes_ && eyes_->AtEye(); }
    // The camera itself is at an eye, or where the player's head is, and not where the game has it.
    bool Away() const { return eyes_ && (eyes_->AtEye() || looking_->AtEye()); }
    // Hands over what DrawEyes drew and the HUD that is on the screen, with a mark where the game is aimed.
    void ShowWorld(const Vector3* aim);
    // Hands over the screen as it is.
    void ShowScreen();
    // What the game has for itself between two frames.
    void GiveBack();
    // Before Unity waits by the game's frame rate limit: the headset sets the pace (LookAgain waits for its next
    // frame). GivePaceBack ends it. Vsync is left out where the frame is presented.
    void TakePace();

    // After something threw: no more VR in this game until it is started again.
    void Fail(const std::string& why);

private:
    void LookFrom(il::Object* cam, bool hud, const Sight& s);
    void Begin();
    // Why it cannot, or empty.
    std::string Prepare();
    void Stop();
    void CollectStackedHud(const std::vector<il::Object*>& follow);
    void CollectViews(const std::vector<il::Object*>& follow, std::size_t scene);
    bool HaveLenses();
    void Say(std::size_t scene, bool ours);
    void HoldClear(float depth);
    void Wake();
    void MatchTextures();
    int Samples() const;
    void FindResidentDrawer();
    bool DrawEye(int eye, const Placed& at, const Stand& stand, const std::function<void()>& eachEye);
    // False where a camera is gone, or the backend has failed in what the cameras run as they draw.
    bool DrawViews(const std::vector<il::Object*>& views, il::Object* into);
    void DrawGlass(const Glass& glass, const Vector3& from, const std::vector<il::Object*>& follow, const std::function<void()>& eachEye);
    void PutOnPanel(const SceneCanvases::One& c, const Vector3& eye, const Stand& stand) const;
    // Whether `cam` sees the world from the eye with `follow`. What another one draws, a flat HUD, it draws over each eye as
    // it is.
    bool GoesToEye(il::Object* cam, const std::vector<il::Object*>& follow) const;

    Runtime& rt_;
    Engine& engine_;
    const Game game_;
    const bool scriptable_;
    const bool hdrp_;

    // From here on, made once VR first comes up.
    std::unique_ptr<StereoEngine> calls_;
    std::unique_ptr<VrEngine> vr_;
    std::unique_ptr<ScreenCameras> screen_;
    std::unique_ptr<TemporalEffects> temporal_;
    std::unique_ptr<SceneCanvases> canvases_;
    std::unique_ptr<VrEyes> eyes_;
    // LookIn's.
    std::unique_ptr<VrEyes> looking_;
    std::function<void()> lookAgain_;
    il::Object* projects_ = nullptr;
    OwnMatrices own_;
    std::unique_ptr<EyePictures> pictures_;
    // Null in the built-in pipeline.
    std::unique_ptr<PipelineUi> pipelineUi_;
    // Unity 6's GPU Resident Drawer draws meshes by a record of its own of where each one is, and brings that up to
    // date once a frame, before the eyes are drawn. This step of it does so again for what moved for an eye, and does
    // nothing while the game has the drawer off. Null where there is none.
    const il::Method* sayWhatMoved_ = nullptr;
    // URP's, and null elsewhere.
    std::unique_ptr<CameraStacks> stacks_;
    // The samples to a pixel its asset asks for.
    std::size_t samples_ = 0;
    // HDRP's, and null elsewhere.
    std::unique_ptr<HdrpSettings> hdrpSettings_;

    vr_frames::Seen seen_{};
    bool up_ = false;
    bool failed_ = false;
    bool noGlass_ = false;

    // What draws from the player's view, in the order it draws: what draws into textures for the scene's cameras,
    // and those.
    std::vector<il::Object*> views_;
    std::vector<bool> toScreen_;
    std::vector<GcHold> viewHolds_;
    // They are off for the game's own frame.
    bool resting_ = false;
    // URP's stacked cameras that draw the HUD, which `screen_` keeps.
    std::vector<il::Object*> stackedHud_;
    // Those that are off while the eyes are drawn.
    std::vector<il::Object*> quiet_;
    // Between TakeScene and GiveBack.
    bool holds_ = false;
    // Under HDRP, those with a rendering path of their own.
    struct Path {
        il::Object* cam;
        int path;
    };
    std::vector<Path> paths_;
    // While the eyes are drawn.
    std::vector<SceneCanvases::One> lifted_;
    // What is in the glass that was drawn with the eyes, null for none, and how it is turned and aimed.
    IUnknown* magnified_ = nullptr;
    Quaternion glassTurn_{};
    Vector3 glassAim_{};
    // A camera of ours that clears the screen in the scene's place, to nothing. In URP, only under a stacked HUD.
    il::Object* clear_ = nullptr;
    GcHold clearHold_;
    // Application.targetFrameRate as the game has it, while ours stands in for it.
    bool paced_ = false;
    int frameRate_ = 0;
    std::unordered_set<std::string> said_;
    // What Say was last asked about.
    std::vector<il::Object*> asked_;
};

}  // namespace uht::unity
