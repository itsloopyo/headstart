// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>

#include "dti.h"
#include "image.h"
#include "mtf_math.h"
#include "profile.h"
#include "props.h"
#include "reticle_find.h"
#include "state.h"
#include "view.h"

// [reticle] gui: the game's crosshair is a HUD of its own, a uGUI unit of one
// of the classes named or a class under one, which the backend moves whole by
// its uCoord.mPos.
// Monster Hunter: World leaves mPos at 0 for every HUD and draws the HUD that
// many canvas units over, y down: writing (-300, 200) to uGUIHudOperations
// moved its "Move" prompt from (1170, 74) to (870, 274) in a 1280x720 window
// (rig run t11, 2026-11-12).
//
// The HUD is moved by where the clean aim, taken out to a point far enough to
// count as at infinity, falls in the view the frame was drawn with. That is
// the crosshair on the shot for a head turn at any range. Any move of the eye
// off the clean one adds an error of that move over the range, which this does
// not take out, since the game keeps no shot's hit the backend reads: small
// for a lean, but in first person the eye is the hunter's head, metres from
// the clean camera behind him, so near targets are missed by a wide margin. It
// takes the crosshair to be at the clean view's centre.
namespace uht::mtf::reticle {

// Where the clean aim at infinity falls in the drawn view, as the move from
// the canvas's centre (y down) in its units, with the picture `drawn` on the
// screen and the canvas laid over it as `canvas` says (hud_frame.h); nothing
// when the frame was not posed or the aim is not ahead of the drawn view.
inline constexpr double kFarCm = 1e7;
std::optional<Move> AimShift(const view::Frame& frame, const rendering::DrawnPicture& drawn, const rendering::HudSpace& canvas);

// How the canvas is laid over the screen is seen at one size only (a 1280x720
// window, rig run t11), so it is placed on, stretched over the screen, only
// while it, the drawn picture (`pictureShape` wide over high) and the screen
// are one shape (hud_shape.h). Why not, or empty.
std::string CanvasUnsettled(const std::optional<std::pair<double, double>>& canvas, double pictureShape, double screenW, double screenH);

// The canvas's width and height from a rect field read as four dwords (left,
// top, right, bottom); nothing when that is no size from 16 to 16384 a side.
std::optional<std::pair<double, double>> CanvasOfRect(const std::int32_t rect[4]);

class GuiReticle {
public:
    // Throws when the game has no class or field the section names.
    GuiReticle(const image::Image& img, const dti::Registry& reg, const profile::Reticle& section, state::Singletons& singletons);
    ~GuiReticle() { PutBack(); }
    GuiReticle(const GuiReticle&) = delete;
    GuiReticle& operator=(const GuiReticle&) = delete;

    // Moves every live HUD of the classes by the frame's AimShift, or puts
    // each back where the game left it when the frame was not posed or the
    // canvas is unsettled on a `screenW` by `screenH` window (CanvasUnsettled),
    // which puts the crosshair out of place until it is settled (aim_hold.h:
    // tracking goes on, with the HUD where the game leaves it): checked on posed frames
    // and, while it holds, on every frame. From the camera update, after the
    // pose is made, posed or not.
    void Move(const view::Frame& frame, double screenW, double screenH);

private:
    // Whether the unit is of a class named, or one under it.
    bool IsCrosshair(std::uintptr_t unit) const;
    void PutBack();

    const dti::Registry* reg_;
    state::Singletons* singletons_;
    std::set<std::uintptr_t> dtis_;
    // The class the live units are walked from: the nearest above them all.
    const dti::Class* walk_ = nullptr;
    std::uint32_t posAt_ = 0;
    const dti::Class* canvasClass_ = nullptr;
    std::uint32_t canvasAt_ = 0;
    // Each HUD moved: its mPos as the game left it, and as written over that.
    struct Moved {
        V3 original, written;
    };
    std::map<std::uintptr_t, Moved> moved_;
    std::optional<std::pair<double, double>> canvas_;
    // Why the crosshair is out of place (CanvasUnsettled), or empty.
    std::string unsettled_;
};

}  // namespace uht::mtf::reticle
