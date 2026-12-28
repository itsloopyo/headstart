// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <Windows.h>
#include <d3d9.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <deque>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <vector>

#include <cameraunlock/hooks/vtable_slot.h>
#include <cameraunlock/memory/memory_view.h>

#include "vr/headset.h"
#include "stereo/stereo_presenter_d3d9.h"
#include "stereo/stereo_split_d3d9.h"
#include "ue3_glass.h"
#include "ue3_headset_effects.h"
#include "ue3_inside.h"
#include "ue3_reflection.h"
#include "ue3_speed_blur.h"
#include "ue3_two_eyes.h"

namespace uht::ue3 {

// 3D in an Unreal Engine 3 game. The engine draws both eyes as it draws two players on one screen: as two views of one
// frame, side by side, here in a render target of its own twice as wide as the screen. Its HUD goes to the back buffer as
// ever, where it is taken apart from the rest. One for the process.
//
// For a player who stands inside the game with a VR headset on it is the same with the eyes where HeadStart's app has them,
// each picture as large as ue3inside::ShapeFor says. The game lays out its HUD for the view that CalcSceneView answers, so
// it is made to work out a third one, as large as the screen, which is not drawn.
class Stereo {
public:
    using Call = std::function<void(std::uintptr_t object, std::uintptr_t function, void* params)>;
    // The engine's CalcSceneView for the frame's player, with where it is to say the view is.
    using Calc = std::function<void*(float* location, std::int32_t* rotation)>;
    // The horizontal scale of a view's projection, or nothing for a view without perspective.
    using ScaleOf = std::function<std::optional<double>(void* view)>;
    // What the shot meets in the view just worked out: its place on the picture, 0 to 1 from the top left, and how far ahead
    // it is in the engine's units. Nothing where the frame has no crosshair, or its shot meets nothing near.
    struct AimedAt {
        float x = 0, y = 0;
        double ahead = 0;
    };
    using AimOf = std::function<std::optional<AimedAt>()>;

    // What a view that CalcSceneView worked out is seen through, and where in the engine's picture.
    struct Seen {
        double tanH = 0, tanV = 0;
        double x = 0, y = 0, width = 0, height = 0;
        // Where the view says so: x, y, width and height.
        float* place = nullptr;
    };
    // What the game's side of a player inside the game does, all of it on the game thread within Draw.
    struct Game {
        // Works out an eye's view with the camera held to a picture `tanH` wide to each side, and nothing where it cannot be.
        std::function<void*(std::uintptr_t player, const Calc& calc, float* location, std::int32_t* rotation, double tanH)> eye;
        std::function<std::optional<Seen>(void* view)> seen;
        // With all three worked out: has the HUD's one place marks on the world where the player sees them through its panel,
        // and answers where each eye sees what the game is aimed at.
        std::function<std::array<vr::Mark, 2>(void* hud)> finish;
        // Null for a game whose profile knows no glass. With the left eye worked out: what the player sees through glass in
        // this frame, or nothing.
        struct Glass {
            double lens = 0;  // the tangent of half its field of view, either way
            std::array<vr::Glass, 2> glass;
        };
        std::function<std::optional<Glass>()> glass;
    };
    // Which view is being worked out for a player inside the game.
    enum class View { None, Left, Right, Glass, Hud };

    // Throws std::runtime_error with the reason where this engine has not got what it takes.
    // `eyeByEye` is for an engine whose renderer draws the first of a frame's views and no other: it is handed the frame once
    // for each eye.
    Stereo(const Reflection& refl, const cameraunlock::memory::ModuleMap& module, std::uintptr_t engine, double screenAt, bool eyeByEye, Call call,
           ScaleOf scaleOf, AimOf aimOf, Game game);

    // The game thread, before Draw: where the engine's call for the view of a frame that is drawn on screen returns to, and how
    // many parameters it has after the frame.
    void DrawnFrom(std::uintptr_t viewsReturn, int further) { viewsReturn_ = viewsReturn, furtherParameters_ = further; }

    // The game thread: the view of a frame that is drawn on screen, which is the left eye's in 3D.
    void* Draw(std::uintptr_t player, std::uintptr_t family, std::uintptr_t viewport, float* location, std::int32_t* rotation, const Calc& calc);
    // Within that: whether the view that is being worked out is the right eye's, whose place ToRightEye then says.
    bool InRightEye() const { return right_; }
    void ToRightEye(float* location, std::int32_t* rotation) const;
    // Where the game thread has put the left one.
    void AtLeftEye(const float* location, const std::int32_t* rotation);

    // The game thread, as a frame's view is worked out. Whether the player's headset is what it is for.
    bool HeadsetUp() const { return headset_.Up(); }
    View Inside() const { return inside_; }
    // What the frame that is Inside is drawn from, and whose panel its HUD is laid out for.
    const vr::View& HeadsetView() const { return *headset_.Now(); }
    bool KeepsGlass(bool through) { return headset_.KeepsGlass(through); }
    const vr::View& HudView() const { return *headset_.OfHud(); }
    // Whether the game is being played, by which the next frame is drawn for the eyes or flat. One that is being drawn for
    // them when it is not is not shown.
    void InPlay(bool plays) { plays_ = plays; }
    // The engine's renderer has the frame's views by now, and the engine is about to draw its HUD.
    void HudDraws();
    // The player cannot be inside this game.
    void CannotBeInside(const std::string& why) { headset_.CannotBe(why); }
    // Any thread: nothing can be seen through glass in this game. VR goes on without.
    void NoGlass(const std::string& why);
    bool ShowsGlass() const { return !noGlass_; }
    // Mirror's Edge's blur is kept apart for the two eyes. Before the first frame.
    void KeepSpeedBlur(SpeedBlur* kept);

private:
    struct Picture {
        std::uintptr_t object = 0;    // the TextureRenderTarget2D
        std::uintptr_t resource = 0;  // what the engine's renderer has of it
        std::uintptr_t target = 0;    // the FRenderTarget in that
        Extent size;                  // of one eye
        int glass = 0;                // how much of it lies beside both, for what is seen through glass
        Extent made;                  // of the whole, which the engine may have made larger than it was asked to
        // The Direct3D object that has the surface split_ watches. No reference is held here, which would keep the game
        // from resetting its device.
        std::uintptr_t direct3D = 0;
    };

    // What of the picture is seen through glass, and how many pixels wide and high that is shown: 0 where there is no glass.
    struct GlassPart {
        ue3glass::Square from;
        int pixels = 0;
    };

    bool Begin(std::uintptr_t player, std::uintptr_t family, std::uintptr_t viewport);
    void* DrawInside(std::uintptr_t player, std::uintptr_t family, std::uintptr_t viewport, float* location, std::int32_t* rotation, const Calc& calc);
    bool WholeScreen(std::uintptr_t player) const;
    void ViewsLie(const Seen& left, const Seen& right);
    bool KeepsShape(const Seen& seen, Extent asked);
    void StartOverlay();
    bool Prepare(std::uintptr_t player, std::uintptr_t family, std::uintptr_t viewport, std::optional<Extent> eye = std::nullopt, int glass = 0);
    bool OnePlayer(std::uintptr_t player) const;
    void Make(Extent eye, int glass);
    bool FindTarget(std::uintptr_t viewport);
    bool FindSurface();
    void ListenToWindow(std::uintptr_t viewport);
    void TellScreen(std::uintptr_t viewport);
    std::uintptr_t MakeViewState(std::uintptr_t player, std::vector<std::uint8_t>& with);
    std::optional<ue3glass::Square> DrawGlass(std::uintptr_t player, const Calc& calc, const Game::Glass& through, Extent screen, void*& view, float*& place);
    IDirect3DSurface9* InGlass(IDirect3DDevice9* device, IDirect3DSurface9* all, const GlassPart& part);
    void KeepAlive(std::uintptr_t object) const;
    void LoudAgain();
    void Refuse(const std::string& why);
    void MatchBrightness();

    bool Late(bool ready);
    Views& ListIn(std::uintptr_t family) const;
    bool HookFrameDraw(std::string& why);
    static void OnPictureAsked();
    static void __cdecl OnFrameDraw(void* canvas, std::uintptr_t family);
    static const void* __fastcall OnWindowSurface(void* window);
    static bool Present9(IDirect3DDevice9* device, const view::Mark& mark);
    static void BeforeReset(IDirect3DDevice9* device, D3DPRESENT_PARAMETERS* params);
    bool PresentFrame(IDirect3DDevice9* device, const view::Mark& mark);
    bool PresentPictures(IDirect3DDevice9* device, IDirect3DSurface9* screen, const view::Mark& mark);
    void ShowInside(IDirect3DDevice9* device, IDirect3DSurface9* screen, SIZE window, const stereo::SplitD3D9::Pictures& frame, int slot);

    const Reflection& refl_;
    const cameraunlock::memory::ModuleMap& module_;
    const std::uintptr_t engine_;
    const double screenAt_;
    const bool eyeByEye_;
    std::uintptr_t viewsReturn_ = 0;
    int furtherParameters_ = 0;
    const Call call_;
    const ScaleOf scaleOf_;
    const AimOf aimOf_;
    const Game game_;

    // LocalPlayer's Origin, its Size, and its ViewState.
    std::int32_t originAt_ = 0, sizeAt_ = 0, viewStateAt_ = 0, playersAt_ = 0;
    std::int32_t flagsAt_ = 0, resourceAt_ = 0;
    SurfacePlaces surfacePlaces_;
    std::int32_t gammaAt_ = -1;       // the TextureRenderTarget2D's, where it has one
    const float* display_ = nullptr;  // the player's own brightness
    // The engine lets go of a picture on its renderer's thread, long after this has: none of these is deleted.
    std::deque<Answers> answers_;
    std::uintptr_t targetClass_ = 0, targetMaker_ = 0, create_ = 0;
    std::optional<std::size_t> familyTargetAt_;
    std::optional<RenderTargetPart> part_;
    bool listening_ = false;
    cameraunlock::hooks::SlotSwaps windowSlot_;
    std::vector<std::uint8_t> player_, glassPlayer_;  // what the view states of the right eye and the glass came with
    std::uintptr_t viewState_ = 0, glassState_ = 0;

    stereo::PresenterD3D9 presenter_;
    stereo::SplitD3D9 split_;
    std::optional<SpeedBlurOfEyes> speedBlur_;
    std::optional<Picture> picture_;
    bool on_ = false, right_ = false, shown_ = false;
    double separation_ = 0;
    std::array<float, 3> leftAt_{};
    std::array<std::int32_t, 3> leftTurned_{};
    std::optional<stereo::Plan> plan_;

    headset::Headset headset_;
    View inside_ = View::None;
    bool plays_ = false;
    std::optional<double> across_;  // how many times as wide as high the game draws, where it is not as it is asked to
    int misshapen_ = 0;             // eyes in a row that came out in another shape than asked for
    // The HUD's view of the frame being drawn, which is no longer in the engine's list and goes back before that is let go of.
    struct TakenOut {
        Views* list = nullptr;
        Views as{};  // the list without it
        std::uintptr_t view = 0;
    };
    std::optional<TakenOut> takenOut_;
    QuietEffects quiet_;
    QuickPace pace_;
    // The frame that is not handed to the renderer yet, where that is ours to watch.
    std::optional<Turns> turns_;
    int undrawn_ = 0;  // frames in a row that it never was, with pictures coming all the same
    std::uint32_t cameSeen_ = 0;
    int unseen_ = 0;  // frames in a row, in play, with a view that does not say what it is seen through
    bool triedFrameDraw_ = false;
    int lostViews_ = 0;  // frames in a row that it did not get back in

    // The screen's size and how often the device was reset, by the thread that presents.
    std::atomic<std::uint64_t> screen_{0};
    std::atomic<int> resets_{0};
    int resetsSeen_ = 0;
    // The vtables of Direct3D's surfaces. Zeros before the first Present.
    std::array<std::atomic<std::uintptr_t>, 2> surfaces_{};
    std::atomic<std::uint32_t> presents_{0};
    std::atomic<std::uint32_t> came_{0};  // pictures with both eyes
    std::uint32_t presentsSeen_ = 0;
    std::atomic<std::uint32_t> begun_{0};  // frames the game thread began
    // The presenting thread's: the last of those it saw, and how many frames have come since.
    std::uint32_t begunSeen_ = 0;
    int unbegun_ = 0;
    int waited_ = 0;  // frames in a row the game thread had to draw flat
    int missed_ = 0;  // frames in 3D in a row that came to Present without the eyes
    std::array<bool, 2> arrived_{};  // on the screen and in the headset: one has come with them
    bool saidMissed_ = false;
    // The frames in 3D that are on their way to Present.
    std::mutex lock_;
    Coming coming_{2};  // the renderer is one frame behind the game's thread at most
    Resizing resizing_;
    // What the headset gets of the pictures in each slot of its own, which come after the presenter's in coming_.
    std::array<ue3inside::Cuts, headset::Headset::kSlots> cuts_{};
    // The same of what is seen through glass.
    std::array<GlassPart, headset::Headset::kSlots> glassAt_{};
    std::atomic<bool> noGlass_{false};
    ue3glass::Misses glassMisses_;
    // The presenting thread's: those parts of both, side by side.
    Microsoft::WRL::ComPtr<IDirect3DSurface9> forLenses_, forGlass_, forWindow_;
};

}  // namespace uht::ue3
