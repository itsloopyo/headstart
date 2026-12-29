// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <algorithm>
#include <cmath>

// The two eyes' views. The left eye is the frame the game draws by itself. The right eye is
// drawn from `Separation` to the right along the view, looking the same way, and the two
// pictures are then moved apart on the screen by `depth`. That is the same picture an
// off-centre projection gives, less a strip `depth` wide at one side of each eye, and the
// game's own projection stays as it is, so effects that rebuild a pixel's position from the
// field of view (fog, ambient occlusion, deferred light) still land.
namespace uht::stereo {

// How the player and the game set the depth.
struct Depth {
    // How far apart the two pictures of the far distance are, as a share of the picture's width.
    double horizon = 0.02;
    // The distance, in the game's units, of what sits on the screen itself. Nearer comes out of it.
    double screen = 1.0;
};

// How far right of the left eye the right one is, in the game's units. `scaleX` is the
// projection's x scale (1 / tan of half the horizontal field of view). A narrower field of view
// brings the eyes together, so a scope has the same depth on the screen as the hip.
inline double Separation(const Depth& d, double scaleX) { return 2 * d.horizon * d.screen / scaleX; }

// How far apart the two eyes' pictures of something at `distance` are, as a share of the
// picture's width: `horizon` far away, 0 on the screen, below 0 in front of it.
inline double Disparity(const Depth& d, double distance) { return d.horizon * (1 - d.screen / distance); }

// `d` with the screen brought in for a player whose nose is against a wall `distance` away: what they
// look at stands out of the screen by no more than half of what the horizon lies behind it, which is
// about as much as eyes take for more than a moment.
inline Depth Eased(Depth d, double distance) {
    constexpr double kMostOut = 0.5;
    d.screen = std::min(d.screen, distance * (1 + kMostOut));
    return d;
}

// Where each eye's picture is drawn, as a share of the picture's width to the right of where
// the game drew it.
struct Shift {
    double left = 0;
    double right = 0;
};

inline Shift SceneShift(const Depth& d) { return {-d.horizon / 2, d.horizon / 2}; }

// Where something the game drew over the left eye's picture (a crosshair) goes in each eye so
// that it is at `distance`.
inline Shift ShiftAt(const Depth& d, double distance) {
    const Shift scene = SceneShift(d);
    return {scene.left, scene.left + Disparity(d, distance)};
}

// The same for something drawn over the picture of an eye half way between the two.
inline Shift ShiftBetween(const Depth& d, double distance) {
    const double apart = Disparity(d, distance);
    return {-apart / 2, apart / 2};
}

// Something flat on the screen at `disparity`, centred on where the game drew it.
inline Shift FlatShift(double disparity) { return {-disparity / 2, disparity / 2}; }

// `shift` to the nearest whole pixel of a picture `width` pixels wide, so it is moved and not blurred.
inline double WholePixels(double shift, int width) { return std::round(shift * width) / width; }

// The crosshair's distance eased from frame to frame: looking from a hand's breadth to a hillside
// takes the eyes a moment, and a crosshair that jumps ahead of them reads as a flicker. Eased in
// 1/distance, which is what the eyes turn by.
class AimDistance {
public:
    double Step(double distance, double dtSeconds) {
        const double target = 1 / std::max(distance, kNearest);
        if (!set_) {
            set_ = true;
            inverse_ = target;
        }
        inverse_ += (target - inverse_) * (1 - std::exp(-kRate * std::max(dtSeconds, 0.0)));
        return 1 / std::max(inverse_, 1 / kFurthest);
    }
    void Reset() { set_ = false; }

private:
    static constexpr double kNearest = 1e-3, kFurthest = 1e6;
    static constexpr double kRate = 18;
    bool set_ = false;
    double inverse_ = 0;
};

}  // namespace uht::stereo
