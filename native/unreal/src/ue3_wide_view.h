// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>
#include <optional>

// [view] fov_aspect: a UE3 game whose local player keeps the horizontal FOV
// (AspectRatio_MaintainXFOV) crops the top and bottom of the picture as the
// screen widens, so at 32:9 everything is drawn twice the size it has at 16:9.
// ULocalPlayer::CalcSceneView takes the FOV from the camera, so for the length
// of that call the camera holds the width that gives the picture the height it
// has at `fov_aspect`. The FOV stays horizontal: Colonial Marines sizes its HUD
// by the view's FOV taken so, and held vertically instead the HUD and the
// crosshair came out at a quarter of their size (rig run w32, 2026-12-15).
namespace uht::ue3wide {

constexpr double kHalfRad = 3.14159265358979323846 / 360.0;

// The horizontal FOV, in degrees, that gives a picture of shape `picture`
// (width over height) the height `deg` has at `aspect`.
inline double WidthDeg(double deg, double picture, double aspect) {
    return std::atan(std::tan(deg * kHalfRad) * picture / aspect) / kHalfRad;
}

// Whether a picture is one the game crops: wider than `aspect` by more than a
// pixel's rounding.
inline bool Crops(double picture, double aspect) { return picture > aspect * 1.002; }

// The game's FOV and the one asked for in its place, both horizontal.
struct Asked {
    double gameDeg = 0, widthDeg = 0;
};

// Degrees the game adds to the camera's FOV on its way to the projection
// (Colonial Marines' FOVOffset setting), learnt from what is drawn.
class Added {
public:
    double Deg() const { return deg_; }
    // The frame drawn for `asked` came out `tanH` wide. False once it keeps
    // coming out wrong with what was learnt allowed for: the game's FOV is not
    // the one written.
    bool Drew(const Asked& asked, double tanH) {
        const double off = std::atan(tanH) / kHalfRad - asked.widthDeg;
        if (std::fabs(off) <= 0.01 * asked.widthDeg) {
            wrong_ = 0;
            return true;
        }
        deg_ += off;
        return ++wrong_ < 3;
    }
    bool Right() const { return wrong_ == 0; }

private:
    double deg_ = 0;
    int wrong_ = 0;
};

// A field of the game's with a value of ours in it. One the game wrote meanwhile keeps what the game wrote.
template <class T>
struct Held {
    Held() = default;
    Held(T* at, T value) : at(at), saved(*at), written(value) { *at = value; }
    ~Held() {
        if (at && *at == written) *at = saved;
    }
    Held(const Held&) = delete;
    Held& operator=(const Held&) = delete;
    T* at = nullptr;
    T saved{}, written{};
};

// A flag held at off, in a word with others the game may set meanwhile.
struct HeldOff {
    HeldOff(std::uint32_t* at, std::uint32_t bit) : at(at), bit(bit), was((*at & bit) != 0) { *at &= ~bit; }
    ~HeldOff() {
        if (was) *at |= bit;
    }
    HeldOff(const HeldOff&) = delete;
    HeldOff& operator=(const HeldOff&) = delete;
    std::uint32_t* const at;
    const std::uint32_t bit;
    const bool was;
};

// Holds the camera's fields for one CalcSceneView. `added` is Added::Deg.
// CalcSceneView divides the FOV by the camera's DefaultFOV for the factor that
// picks levels of detail and draw distances, so `defaultFov` is held in step
// and things keep the detail they have at `aspect`.
class Scope {
public:
    Scope() = default;
    Scope(float* fov, float* defaultFov, double picture, double aspect, double added)
        : asked_(Asked{*fov + added, WidthDeg(*fov + added, picture, aspect)}),
          fov_(fov, static_cast<float>(asked_->widthDeg - added)),
          defaultFov_(defaultFov, static_cast<float>(*defaultFov * asked_->widthDeg / asked_->gameDeg)) {}
    Scope(const Scope&) = delete;
    Scope& operator=(const Scope&) = delete;

    // What was asked for; none where the fields are the game's own.
    const std::optional<Asked>& View() const { return asked_; }

private:
    std::optional<Asked> asked_;
    Held<float> fov_, defaultFov_;
};

}  // namespace uht::ue3wide
