// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <optional>
#include <string>

#include <cameraunlock/math/angle_utils.h>
#include <cameraunlock/unreal/ue_math.h>

#include "game_fov.h"

// What MinimalViewInfo.FOV measures, and what follows from it, with no engine
// read in it.
namespace uht::view {

// EAspectRatioAxisConstraint's entries in this backend's own numbering, which
// the game's values are put into by the entries' names (view_hook.cpp).
constexpr std::uint8_t kMaintainYFov = 0;
constexpr std::uint8_t kMaintainXFov = 1;
constexpr std::uint8_t kMajorAxisFov = 2;
// AspectRatio_BestAxisFOV, which The Ascent adds to the engine's three.
constexpr std::uint8_t kBestAxisFov = 3;

struct FovMeasure {
    ::cameraunlock::camera::FovAxis axis = ::cameraunlock::camera::FovAxis::Horizontal;
    double aspect = 0;
    // tan(FOV/2) across the drawn picture over tan(FOV/2) of the measured FOV; 0 on a window
    // with no area.
    double across = 0;
};

// In the exe of a build whose MaintainYFOV can take the FOV as horizontal at the view info's
// AspectRatio: Ghostrunner 2's UE 4.27 has it, and takes it so with the switch off.
inline constexpr char kMaintainYFovSwitch[] = "r.UseLegacyMaintainYFOVViewMatrix";

// What MinimalViewInfo.FOV measures, as the engine's
// FMinimalViewInfo::CalculateProjectionMatrixGivenView takes it: horizontal across the
// viewport for MaintainXFOV, and for MajorAxisFOV on a view wider than tall; for MaintainYFOV
// horizontal at the view info's AspectRatio on UE5 and on a UE4 build with
// kMaintainYFovSwitch (`atViewAspect`), where the ratio is set and the switch is off, its
// default; vertical otherwise. BestAxisFOV keeps the FOV horizontal across a viewport no wider
// than the view info's AspectRatio, and on a wider one takes it as horizontal at that ratio and
// shows more at the sides (The Ascent's own function, RVA 0x2a639c0, where entry 3 compares the
// viewport's ratio with MinimalViewInfo.AspectRatio). `constraint` is the local
// player's AspectRatioAxisConstraint, `constrained` and `viewAspect` the view info's
// bConstrainAspectRatio and AspectRatio (0 where it is not reflected), `width` and `height`
// the viewport's. Nothing for a constraint the engine does not have.
inline std::optional<FovMeasure> MeasuredFov(std::uint8_t constraint, bool constrained, float viewAspect, long width,
                                             long height, bool atViewAspect) {
    if (constraint > kBestAxisFov) return std::nullopt;
    const double window = width > 0 && height > 0 ? static_cast<double>(width) / height : 0.0;
    // A view that constrains its aspect ratio (a letterboxed cutscene, a game locked to 16:9)
    // is projected horizontally at its own AspectRatio whatever the player's constraint says.
    if (constrained) {
        if (!(viewAspect > 0) || !std::isfinite(viewAspect)) return std::nullopt;
        return FovMeasure{::cameraunlock::camera::FovAxis::Horizontal, viewAspect, 1.0};
    }
    if (constraint == kMaintainXFov || (constraint == kMajorAxisFov && width > height))
        return FovMeasure{::cameraunlock::camera::FovAxis::Horizontal, window, 1.0};
    if (constraint == kBestAxisFov) {
        if (window <= viewAspect) return FovMeasure{::cameraunlock::camera::FovAxis::Horizontal, window, 1.0};
        atViewAspect = true;
    }
    if (atViewAspect && viewAspect > 0 && std::isfinite(viewAspect))
        return FovMeasure{::cameraunlock::camera::FovAxis::Horizontal, viewAspect, window / viewAspect};
    return FovMeasure{::cameraunlock::camera::FovAxis::Vertical, 1.0, window};
}

// The shape the frame is projected at, as the log says it: the game window's client area,
// the screen the window is on, what the local player's constraint keeps as the window
// widens, and an aspect ratio the view holds itself (the engine bars the window to it). The
// frame is drawn at the window's shape; a screen of another shape shows it as its display
// and driver are set to.
inline std::string ViewShapeLine(std::uint8_t constraint, bool constrained, float viewAspect, long width, long height,
                                 long screenWidth, long screenHeight) {
    char buf[160];
    std::string line = "the game window is ";
    std::snprintf(buf, sizeof buf, "%ldx%ld (%.2f:1)", width, height, height > 0 ? static_cast<double>(width) / height : 0.0);
    line += buf;
    if (screenWidth > 0 && screenHeight > 0) {
        std::snprintf(buf, sizeof buf, " on a %ldx%ld screen (%.2f:1)", screenWidth, screenHeight,
                      static_cast<double>(screenWidth) / screenHeight);
        line += buf;
    }
    line += constraint == kMaintainYFov   ? "; the local player keeps the vertical FOV (MaintainYFOV), so a wider window shows more at the sides"
            : constraint == kMaintainXFov ? "; the local player keeps the horizontal FOV (MaintainXFOV), so a wider window shows less above and below"
            : constraint == kMajorAxisFov ? "; the local player keeps the FOV across the window's longer side (MajorAxisFOV)"
            : constraint == kBestAxisFov  ? "; the local player keeps the FOV the view has at its own aspect ratio (BestAxisFOV), so a wider window shows more at the sides"
                                          : "; the local player's AspectRatioAxisConstraint is not one this backend knows";
    if (constrained && !(std::isfinite(viewAspect) && viewAspect > 0)) {
        line += "; the view holds its own aspect ratio, but its AspectRatio does not read as one";
    } else if (constrained) {
        std::snprintf(buf, sizeof buf, "; the view holds its own aspect ratio, %.2f:1, and the engine bars the window to it", viewAspect);
        line += buf;
    } else {
        line += "; the view holds no aspect ratio of its own";
    }
    return line;
}

// tan of half the horizontal FOV of a view whose view info's FOV is `deg`; 0 where what it
// measures is not known, or the window has no area and the FOV spreads with it.
inline double HorizontalTan(double deg, const std::optional<FovMeasure>& measure) {
    return measure ? std::tan(deg * ::cameraunlock::camera::fov::kHalfDegToRad) * measure->across : 0.0;
}

// The view info's FOV that draws `tan` across, in degrees: HorizontalTan the other way round.
inline double DegAcross(double tan, const FovMeasure& measure) {
    return std::atan(tan / measure.across) / ::cameraunlock::camera::fov::kHalfDegToRad;
}

// That horizontal FOV in degrees.
inline double AcrossDeg(double deg, const std::optional<FovMeasure>& measure) {
    return 2.0 * std::atan(HorizontalTan(deg, measure)) * ::cameraunlock::math::kRadToDeg;
}

// How far the forward of `drawn` is turned to the side of `clean`'s, in degrees: the turn to
// the side alone, in the clean view's frame, so looking down turns nothing.
inline double TurnedToSideDeg(const ::cameraunlock::unreal::FRotator& clean, const ::cameraunlock::unreal::FRotator& drawn) {
    namespace cu = ::cameraunlock::unreal;
    const auto frame = cu::QuatFromEulerDeg(clean.Pitch, clean.Yaw, clean.Roll);
    const cu::FVector forward = cu::QuatRotateVec(frame, {1, 0, 0});
    const cu::FVector right = cu::QuatRotateVec(frame, {0, 1, 0});
    const cu::FVector a = cu::QuatRotateVec(cu::QuatFromEulerDeg(drawn.Pitch, drawn.Yaw, drawn.Roll), {1, 0, 0});
    return std::atan2(std::abs(a.X * right.X + a.Y * right.Y + a.Z * right.Z),
                      a.X * forward.X + a.Y * forward.Y + a.Z * forward.Z) *
           ::cameraunlock::math::kRadToDeg;
}

}  // namespace uht::view
