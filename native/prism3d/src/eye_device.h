// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>

#include "device.h"
#include "vr/vr_math.h"
#include "vr/vr_view.h"

// The object Prism3D draws two eyes through, and what it is answered. x is to the right, y up and z back, in metres.
namespace uht::prism3d {

struct Size {
    std::uint32_t width = 0, height = 0;
    bool operator==(const Size&) const = default;
};

// The angles from straight ahead to the edges of an eye's picture, in degrees, each above zero to its own side.
struct Edge {
    float left = 0, right = 0, up = 0, down = 0;
};

struct Turned {
    float x, y, z, unused;
    float w, i, j, k;
};

// The engine numbers the eyes from one.
enum class Eye : int { Left = 1, Right = 2 };

// Its functions, in the engine's order. Each takes what it answers with, where that is more than a register.
class EyeDevice {
public:
    virtual void Destroy(unsigned) = 0;
    virtual const char* const* Name() = 0;
    virtual const char* const* Version() = 0;
    virtual void SetSize(const Size* size) = 0;
    virtual Size* UiSize(Size* out) = 0;
    virtual void SetEyeScale(float) = 0;
    virtual void SetUiMode(int mode) = 0;
    // 1 has the UI on a panel that goes with the head. The engine asks this once as it begins to lay the UI on it.
    virtual int UiMode() = 0;
    virtual std::int64_t* Wait(std::int64_t* out) = 0;
    // The game thread, before the frame's drawing is built.
    virtual void Begin() = 0;
    // The drawing thread, as it takes that frame up.
    virtual void Drawn() = 0;
    virtual void Prepared() = 0;
    virtual Turned* Placement(Turned* out) = 0;
    virtual bool TracksHands() = 0;
    virtual void* Hand(std::uint32_t) = 0;
    virtual void LetHandsGo() = 0;
    virtual bool HandAt(void*, std::uint32_t) = 0;
    virtual bool Adapter(void*, void*) = 0;
    virtual bool MakePictures() = 0;
    virtual std::uint16_t* Picture(std::uint16_t* out, int eye) = 0;
    virtual void Marked() = 0;
    virtual void LetPicturesGo() = 0;
    virtual Size* WindowSize(Size* out) = 0;
    virtual Size* EyeSize(Size* out) = 0;
    virtual float Across() = 0;
    virtual float Up() = 0;
    virtual float EdgeLeft(int eye) = 0;
    virtual float EdgeRight(int eye) = 0;
    virtual float EdgeUp(int eye) = 0;
    virtual float EdgeDown(int eye) = 0;
    virtual float* Aside(float* out, int eye) = 0;

protected:
    ~EyeDevice() = default;
};

inline constexpr std::size_t kDeviceFunctions = 31;

inline constexpr float kDegrees = 180 / std::numbers::pi_v<float>;

inline Edge EdgeOf(const vr::Fov& f) { return {-f.left * kDegrees, f.right * kDegrees, f.up * kDegrees, -f.down * kDegrees}; }

inline Edge EdgeOf(float across, float up) { return {across / 2, across / 2, up / 2, up / 2}; }

// The angles that a picture of this shape ends at, when a panel that spans `across` degrees is to fill it.
inline Edge EdgeOfPanel(float across, Size picture) {
    const float side = std::tan(across / 2 / kDegrees);
    const float top = side * static_cast<float>(picture.height) / static_cast<float>(picture.width);
    return EdgeOf(across, 2 * std::atan(top) * kDegrees);
}

// A field of view, across and up in degrees, that both eyes see all of theirs within. The world is looked through for what
// is in sight once, from between them, so it is wider by what an eye that is `aside` metres off sees of something `nearest`
// metres away.
inline std::array<float, 2> Around(const std::array<Edge, 2>& eyes, float aside = 0.035f, float nearest = 0.5f) {
    float side = 0, top = 0;
    for (const Edge& e : eyes) {
        side = std::fmax(side, std::fmax(e.left, e.right));
        top = std::fmax(top, std::fmax(e.up, e.down));
    }
    const float wider = std::atan(aside / nearest) * kDegrees;
    return {std::fmin(2 * (side + wider), 170.0f), std::fmin(2 * top, 170.0f)};
}

// The head as the game's own head tracking takes it (device.h), from where a headset has it. The game turns the view to the
// side, then up, then over.
inline Inputs ToGame(const vr::Pose& head) {
    const vr::Quat q{head.turn[0], head.turn[1], head.turn[2], head.turn[3]};
    const vr::Vec ahead = vr::Turned(q, {0, 0, -1}), right = vr::Turned(q, {1, 0, 0}), top = vr::Turned(q, {0, 1, 0});
    constexpr float kHalfTurn = std::numbers::pi_v<float>;
    const float yaw = std::atan2(-ahead[0], -ahead[2]), pitch = std::asin(std::fmax(-1.0f, std::fmin(1.0f, ahead[1])));
    return {true, {yaw / kHalfTurn, pitch / kHalfTurn, std::atan2(right[1], top[1]) / kHalfTurn, head.at[0], head.at[1], head.at[2]}};
}

}  // namespace uht::prism3d
