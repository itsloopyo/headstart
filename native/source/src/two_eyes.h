// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>

#include <cameraunlock/unreal/ue_math.h>

#include "eyes_math.h"
#include "pose.h"
#include "stereo/stereo_frames.h"
#include "view_setup.h"
#include "vr/vr_glass.h"
#include "vr/vr_math.h"
#include "vr/vr_publisher_d3d11.h"
#include "vr/vr_view.h"

// What one RenderView of the game becomes: the frame as it was, with the head's pose in it, or the frame once for each
// eye. What the game and the two pictures do is behind Game and Screen. The game's own thread only.
namespace uht::source {

// Of RenderView's whatToDraw.
inline constexpr int kDrawWeapon = 1, kDrawHud = 2, kNoMonitors = 4;

// RenderView's integer arguments as an x64 detour has them. The x64 count of arguments is the slots the method reads, which
// can miss one it only hands on, so every slot that either RenderView could take is handed on. What to draw is the last of
// the method's own.
struct DrawArguments {
    std::uintptr_t second = 0, third = 0, fourth = 0;
    bool three = false;  // the method takes the view, the clear flags and what to draw

    int What() const { return static_cast<int>(three ? third : fourth); }
    DrawArguments With(int what) const {
        DrawArguments a = *this;
        (three ? a.third : a.fourth) = static_cast<std::uintptr_t>(static_cast<std::uint32_t>(what));
        return a;
    }
};

// One local player's last frame.
struct PlayerView {
    std::optional<FrameViews> last;
    bool carried = false;  // the view model was carried for the view being set up
};

// What a view's pose changes, from Fields()'s fov on: fov, fovViewmodel, origin and angles.
using SavedView = std::array<std::uint8_t, ViewFields::kThroughAngles>;

// The eye whose RenderView runs, for the views it hands the renderer.
struct EyeDrawn {
    bool inside = false;
    Vec3 origin;  // where the eye is
    Rot angles;
    Vec3 weapon;  // where the held weapon's pass is drawn from
    Part part;    // of a frame that is drawn for a lens, as the next two
    float fov = 0, aspect = 0;
};

class TwoEyes {
public:
    // What has the two pictures.
    struct Screen {
        virtual ~Screen() = default;
        virtual const EyeFields& Fields() const = 0;
        // A player's view is about to be drawn: whether 3D or VR is on.
        virtual bool FrameBegins() = 0;
        // Whether a view `width` x `height` is all of the picture and can be drawn twice.
        virtual bool Ready(int width, int height) = 0;
        // Neither 3D nor VR from now on, for a reason the player is shown.
        virtual void Refuse(const std::string& why) = 0;
        virtual bool HeadsetUp() const = 0;
        virtual const vr::View* Lenses() const = 0;
        // Once in each frame for the lenses: whether to draw the glass that the player looks `through`.
        virtual bool KeepsGlass(bool through) = 0;
        // The slot of a frame drawn for the lenses, whose HUD is laid out over `width` x `height`. With `glass` the player looks
        // through a scope, where each eye sees it.
        virtual int BeginInside(int width, int height, const std::array<vr::Mark, 2>& marks, const std::optional<std::array<vr::Glass, 2>>& glass) = 0;
        // Before and after the RenderView of what is seen in it, ahead of the left eye's.
        virtual void GlassDraws() = 0;
        virtual void GlassDrawn() = 0;
        // The frame's depth where 3D is on, and after it what the crosshair is on.
        virtual std::optional<stereo::Plan> BeginDeep() = 0;
        virtual stereo::Depth AimAt(int slot, float x, float y, double distance) = 0;
        // Before the left eye's RenderView of a frame for the lenses.
        virtual void LeftDraws() = 0;
        // After the left eye's RenderView, before the right one's, and after that.
        virtual void LeftDrawn() = 0;
        virtual void RightDraws(int slot, bool inside, double shape) = 0;
        virtual void RightDrawn() = 0;
    };

    struct Game {
        virtual ~Game() = default;
        // The slot of the local player who is being drawn, and what is kept for one. Null for a slot that has none.
        virtual int Slot() const = 0;
        virtual PlayerView* ViewOf(int slot) = 0;
        // No other local player has a part of the screen.
        virtual bool Alone() const = 0;
        // Null until they are found, and once the pose is off for good.
        virtual const ViewFields* Fields() const = 0;
        // Puts the head's pose into a view, with what it changes there in `saved`. False where none goes in.
        virtual bool Pose(std::uint8_t* setup, SavedView& saved) = 0;
        // Whether the player is in play, for a frame drawn for the lenses.
        virtual bool Plays() = 0;
        // How many times the game magnifies what the player looks at through glass, in its own view `clean` of `width` x `height`,
        // or 1. Once in each frame for the lenses.
        virtual double Magnifies(const SourceView& clean, int width, int height) = 0;
        // The game's own flag that it draws a scope over the whole picture, while that is up. Null else.
        virtual std::uint8_t* OwnScope() = 0;
        // As much of `lean` from there as the walls let the head have. Centimetres.
        virtual cameraunlock::unreal::FVector Lean(const Vec3& from, const cameraunlock::unreal::FVector& lean, float zNear) = 0;
        // The same for headset::Rise.
        virtual cameraunlock::unreal::FVector Rise(const Vec3& from, const cameraunlock::unreal::FVector& rise, float zNear) = 0;
        // The head as it is turned from the clean view in a frame for the lenses.
        virtual void Stands(const pose::HeadPose& head) = 0;
        // A frame's serial and what its aim passes through.
        virtual FrameViews NewFrame() = 0;
        // How far along the clean aim of `frame` what it is on is, or `reach`. Inches.
        virtual double AimedAt(const FrameViews& frame, double reach) = 0;
        virtual double NowMs() = 0;
    };

    struct Scale {
        double reticleCm = 0;   // how far off what the crosshair is on is looked for
        double cmPerMetre = 100;  // of the player's own room, for the lenses
        bool glassCross = true;   // a scope's glass has a cross where the shot goes
    };

    using Draw = std::function<void(std::uint8_t* setup, int whatToDraw)>;

    TwoEyes(Game& game, const Scale& scale) : game_(game), scale_(scale) {}
    TwoEyes(const TwoEyes&) = delete;
    TwoEyes& operator=(const TwoEyes&) = delete;

    void Show(Screen* screen) { screen_.store(screen); }

    // One RenderView of the game's, which `draw` is.
    void DrawFrame(std::uint8_t* setup, int whatToDraw, const Draw& draw);

    // The engine leaves a frame it gives up on by a longjmp, which runs no destructor in the 32-bit builds. Where nothing of
    // a frame can be running still.
    void Abandon();

    const std::optional<EyeDrawn>& Eye() const { return eye_; }
    // Whether what this thread draws is an eye's picture for a headset.
    bool ForLens() const;
    // Whether a frame is being drawn once for each eye.
    bool Twice() const { return twice_; }

    // The renderer's stack of views. What these call has to be there still when the engine has jumped out of a frame.
    struct ViewStack {
        std::function<const std::uint8_t*()> top;
        std::size_t size = 0;  // of a view
        std::function<void(const std::uint8_t* view)> push;
        std::function<void()> pop;
    };

    // The engine lists what the world draws in a view by the doorways it sees, and has those by the middle of the view, which
    // is not a lens's. A lens's view on top of `stack` is there whole for the length of `build`. Off the thread that draws
    // the frame it only builds: an engine that queues work could come here from another one.
    void ListWorld(const ViewStack& stack, const std::function<void()>& build);

    // The most a view of the engine's own takes, and of the fields of it that are changed.
    static constexpr std::size_t kMostView = 0x400, kMostSpan = 0x200;

private:
    friend class PushedForLens;

    // A whole view that ListWorld put on the engine's stack, for as long as it may be there.
    struct Pushed {
        ViewStack stack;
        const std::uint8_t* at = nullptr;
    };
    void TakeBack();

    // One RenderView. The game can draw another view in the middle of a player's (a camera's picture, a script's), which has
    // no eye. In a frame drawn twice, what it leaves behind is not to be taken for the player's.
    class Drawing {
    public:
        explicit Drawing(TwoEyes& eyes);
        ~Drawing();
        Drawing(const Drawing&) = delete;
        Drawing& operator=(const Drawing&) = delete;
        bool Outer() const { return outer_; }

    private:
        TwoEyes& eyes_;
        bool outer_ = false;
        int slot_ = 0;
        std::optional<EyeDrawn> eye_;
        PlayerView view_;
    };

    bool OnePlayerFrame(const std::uint8_t* setup, int whatToDraw);
    bool Fits(const std::uint8_t* setup, int width, int height);
    bool DrawInside(std::uint8_t* setup, int whatToDraw, const Draw& draw);
    bool DrawDeep(std::uint8_t* setup, int whatToDraw, const Draw& draw);

    Game& game_;
    const Scale scale_;
    Screen* Shown() const { return screen_.load(); }

    std::atomic<Screen*> screen_{nullptr};

    const Drawing* outermost_ = nullptr;
    std::atomic<std::uint32_t> thread_{0};  // that draws the player's frame
    std::optional<Pushed> pushed_;
    std::optional<EyeDrawn> eye_;
    bool twice_ = false;
    bool saidAbandoned_ = false;
    bool saidOwnScope_ = false;

    std::optional<bool> fits_;
    int misshapen_ = 0;  // views in a row

    std::optional<cameraunlock::unreal::FQuat4d> body_;
    vr::AimDepth aimDepth_;
    vr::GlassDepth glassDepth_;
};

// A view that RenderView makes out of a lens's, given its part of the lens. The held weapon's comes with the shape of the
// whole screen. The caller gets its own back.
class PushedForLens {
public:
    PushedForLens(const TwoEyes& eyes, std::uint8_t* view);
    ~PushedForLens();
    PushedForLens(const PushedForLens&) = delete;
    PushedForLens& operator=(const PushedForLens&) = delete;

private:
    std::uint8_t* view_ = nullptr;
    std::size_t size_ = 0;
    std::array<std::uint8_t, TwoEyes::kMostSpan> bytes_;
};

}  // namespace uht::source
