// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <string>

#include <cameraunlock/rendering/aim_ndc_projection.h>

#include "discover.h"

// The HUD's own reticle (Dialog_PLG_HUD/Reticle, a CPLGReticle_G window), moved
// off the screen's centre to where the clean aim shows on the drawn view.
//
// The game draws it at the centre of the picture whatever the camera does: the
// standalone mod measured the clean aim at ndc (-0.31, +0.01) with the head
// turned 15 degrees while the diamond stayed at (0, 0)
// (a-plague-tale-innocence-headtracking's notes, "What the aim is",
// 2026-10-04). The window is found every frame by walking the HUD dialog's
// window tree from the image's global that holds the dialog, never kept across
// frames, and moved through the game's own position setters.
namespace uht::asobo::reticle {

class Reticle {
public:
    Reticle(const cameraunlock::memory::pe::Image& image, const found::Gui& gui);

    // Moves the reticle by (`dx`, `dy`) from where the game put it, added to the
    // window's own position, in fractions of the HUD's width and height, right
    // and down (see found::Gui); the HUD covers the whole picture. (0, 0) puts it back
    // where the game has it, and leaves it alone once it is there. Returns
    // false, with Missing() saying why, when there is no reticle to move this
    // frame. Called only while the view is posed in play or the reticle is
    // away: the HUD is looked for then and not in the menus.
    bool Place(double dx, double dy);
    bool Away() const { return away_; }
    // While the pose is held for a HUD dialog not found, looks for it now and then.
    void LookWhileHeld();
    const std::string& Missing() const { return missing_; }

private:
    std::uintptr_t FindHud();
    std::uintptr_t FindReticle(std::uintptr_t hud) const;

    const cameraunlock::memory::pe::Image& image_;
    found::Gui gui_;
    // The global in the image's data that holds the HUD dialog, once found.
    std::uint32_t global_ = 0;
    bool holding_ = false;
    // When the global was last looked for, and for how long it has been looked for.
    std::uint64_t lastLookMs_ = 0, lookedMs_ = 0;
    // The reticle last moved, where the game had it, and where it was left.
    std::uintptr_t moved_ = 0;
    float gameX_ = 0, gameY_ = 0, leftX_ = 0, leftY_ = 0;
    bool away_ = false;
    bool seen_ = false;
    std::string missing_ = "the HUD is not looked for yet";
};

// Where the clean aim, a direction at infinity, shows on the drawn view: its
// offset from the picture's centre in fractions of the picture's width and
// height, right and down. `tanHalfX` and `tanHalfY` are the drawn view's
// half-angle tangents. A direction behind the drawn view is put on the
// picture's edge on its side.
struct Offset {
    double dx = 0, dy = 0;
};
inline Offset AimOffset(const double aim[3], const double right[3], const double up[3], const double forward[3], double tanHalfX,
                        double tanHalfY) {
    namespace rendering = ::cameraunlock::rendering;
    const auto vec = [](const double v[3]) { return ::cameraunlock::unreal::FVector{v[0], v[1], v[2]}; };
    // Near the drawn view's side plane the ratio runs off towards infinity and
    // then flips: from there on the point goes to the edge it lies towards.
    constexpr double kNearSide = 0.05;
    const std::optional<rendering::NdcPoint> p = rendering::ProjectOffsetToNdcEdgePinned(
        vec(aim), {vec(forward), vec(right), vec(up)}, tanHalfX, tanHalfY,
        {{kNearSide, 0}, rendering::EdgeDirection::ViewUnits, true, 0});
    if (!p) return {};
    return {p->x / 2.0, -p->y / 2.0};
}

}  // namespace uht::asobo::reticle
