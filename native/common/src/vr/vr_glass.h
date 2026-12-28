// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <numbers>
#include <optional>

#include <cameraunlock/camera/zoom_reference.h>

#include "vr_math.h"
#include "vr_view.h"

// What a game's scope, binoculars or suit zoom is for a player who stands inside it: a round glass before the aim with a
// magnified picture of the world in it. The world round it stays as wide as the lenses have it.
//
// A backend asks Zoom once a frame how much the game magnifies. While that is something, it has the engine draw one more
// view, square, GlassLens wide, from the game's own clean camera along its clean aim, and hands that picture over with
// where each eye sees the glass (GlassAt). The publishers draw the glass into the eyes, over everything but the HUD, with
// a cross in its middle, which is where the shot goes. The aim mark is left out meanwhile.
namespace uht::vr {

// How far the glass is from the head and how much of the view it takes up. Nearer than half a metre two eyes tire of it,
// and the HUD is behind it at 2 m.
inline constexpr float kGlassMetres = 1, kGlassAcrossDeg = 30;

// A glass as one eye has it, in metres and by OpenXR's axes: x to the right, y up and z back.
struct Glass {
    bool shown = false;
    Vec middle{};
    // From the middle to its rim.
    Vec right{}, up{};
    // A cross marks where the shot goes. What does not shoot, as a camera, may have none.
    bool cross = true;
};

// The tangent of half the field of view of the picture in it, which is square, for the glass to magnify that many times.
inline float GlassLens(double magnification) {
    return static_cast<float>(std::tan(kGlassAcrossDeg / 2 * std::numbers::pi / 180) / magnification);
}

// The same as a field of view, in degrees, wide and high.
inline float GlassFovDeg(double magnification) { return static_cast<float>(2 * std::atan(GlassLens(magnification)) * 180 / std::numbers::pi); }

// How wide and high that picture is to be for one eye of a View: as sharp as the picture round it.
inline int GlassPixels(const View& view) {
    const Fov& f = view.eyes[0].fov;
    const Edges e = EdgesOf(f.left, f.right, f.up, f.down);
    const float across = 2 * std::tan(kGlassAcrossDeg / 2 * std::numbers::pi_v<float> / 180) * static_cast<float>(view.width) / (e.right - e.left);
    return std::clamp((static_cast<int>(across) + 63) / 64 * 64, 256, 1024);
}

// The glass for an eye that is `eye` from the head's middle and has `ahead`, `right` and `up` for the way from the head
// to what is aimed at and the clean camera's own sides, unit vectors all, by that eye's axes.
inline Glass GlassAt(const Vec& eye, const Vec& ahead, const Vec& right, const Vec& up) {
    const float radius = kGlassMetres * std::tan(kGlassAcrossDeg / 2 * std::numbers::pi_v<float> / 180);
    Glass g{true};
    for (std::size_t i = 0; i < 3; ++i) {
        g.middle[i] = ahead[i] * kGlassMetres - eye[i];
        g.right[i] = right[i] * radius;
        g.up[i] = up[i] * radius;
    }
    return g;
}

// How far away what the glass is over is taken to be. For a player who leans it is off the shot's line by that, so a glass
// this large would jump at every edge the aim crosses.
class GlassDepth {
public:
    float Update(float metres, double nowMs) {
        constexpr double kEaseMs = 150, kAnewMs = 250;
        const double elapsed = nowMs - lastMs_;
        lastMs_ = nowMs;
        const float target = 1 / std::clamp(metres, 0.2f, kFarAimMetres);
        inverse_ = elapsed > kAnewMs ? target : std::lerp(target, inverse_, static_cast<float>(std::exp(-elapsed / kEaseMs)));
        return 1 / inverse_;
    }

private:
    double lastMs_ = -1e9;
    float inverse_ = 0;
};

// How many times the game magnifies what the player looks at through glass.
class Zoom {
public:
    // A game eases into its zoom and out of it. The glass comes at the first and goes at the second, or at its profile's own.
    // The gap keeps a zoom that rests near either from flickering.
    static constexpr double kComes = 1.2, kGoes = 1.1;

    // Once a frame of play. `fovDeg` is the game's own field of view, and `through` whether its profile says that the player
    // looks through glass, which has to be false at the hip. `aiming` is any sights, whose view is not the one zoomed
    // from. `setting` is the game's own field of view setting, or 0 where that is not read: then it is what the hip has been
    // seen at for longest, which a sprint in the first seconds or a setting changed in play puts wrong for a while.
    // `goes` is the least it magnifies before the glass goes, and `comes` what it has to for the glass to come. Answers 1
    // where there is no glass to show.
    double Update(double fovDeg, bool through, bool aiming, double nowMs, double setting = 0, double goes = kGoes, double comes = kComes) {
        const double seconds = last_ ? std::clamp((nowMs - *last_) / 1000, 0.0, kMostSeconds) : 0;
        last_ = nowMs;
        if (!(fovDeg > 0 && fovDeg < 180)) return Shown(1, goes, comes);
        if (!through && !aiming) reference_.Add(fovDeg, seconds);
        base_ = setting > 0 ? setting : reference_.Base();
        if (!through || !(base_ > 0)) return Shown(1, goes, comes);
        return Shown(Tan(base_) / Tan(fovDeg), goes, comes);
    }

    // The field of view that the last Update took for the one without the zoom, or 0 where none had been seen.
    double Unzoomed() const { return base_; }

private:
    static constexpr double kMostSeconds = 0.1;
    static double Tan(double deg) { return std::tan(deg * std::numbers::pi / 360); }
    double Shown(double times, double goes, double comes) {
        shown_ = times >= (shown_ ? goes : comes);
        return shown_ ? times : 1;
    }

    ::cameraunlock::camera::ZoomReference reference_;
    std::optional<double> last_;
    double base_ = 0;
    bool shown_ = false;
};

}  // namespace uht::vr
