// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <utility>

#include "cry_frame.h"
#include "vr/standing.h"
#include "vr/vr_view.h"

// Where each eye's camera is, apart from the engine. Matrices are CCamera's (cry_frame.h).
namespace uht::cry::eyes {

namespace cu = ::cameraunlock::unreal;

using Matrix = std::array<float, 12>;

inline Matrix MatrixOf(const uht::headset::Place& p) {
    const cu::FRotator r = cu::QuatToRotator(p.turn);
    Matrix m;
    frame::ToMatrix({p.at.X, p.at.Y, p.at.Z}, {r.Pitch, r.Yaw, r.Roll}, m.data());
    return m;
}

// A lens at the middle of the head that has in it what both eyes see of anything far away.
inline vr::Edges Around(const vr::View& v) {
    const vr::Edges a = uht::headset::EdgesOf(v.eyes[0].fov), b = uht::headset::EdgesOf(v.eyes[1].fov);
    const float across = std::max({a.right, b.right, -a.left, -b.left}), up = std::max({a.up, b.up, -a.down, -b.down});
    return {-across, across, up, -up};
}

// What a headset's picture is drawn at when the game draws its own smaller than the screen and has it upscaled.
inline std::array<int, 2> Drawn(int width, int height, bool smaller, float across, float down) {
    if (!smaller) return {width, height};
    return {std::max(1, static_cast<int>(std::ceil(static_cast<float>(width) * across))), std::max(1, static_cast<int>(std::ceil(static_cast<float>(height) * down)))};
}

// What is drawn takes the pass's number, that of the frame, and is not drawn again under the one it has. So the right eye has
// another than the left. Nor is it that of the frame before, which is still on what only the left eye saw then.
inline std::uint32_t RightNumber(std::uint32_t frame) { return frame - 2; }

// Whose last picture the left eye's world is culled by: the game's own pipeline's, or the one that the left eye has in VR. Only one
// of them draws the world in a frame. The engine never asks how old a picture is, so the other is gone over to once its new ones
// have come back from the graphics card.
class CulledBy {
public:
    static constexpr int kFrames = 8;  // taken to be more than are on their way back at once; not measured

    // Once for each frame of the world.
    void Drew(bool eye) {
        frames_ = std::exchange(last_, eye) == eye ? std::min(frames_ + 1, kFrames) : 1;
        if (frames_ == kFrames) eye_ = eye;
    }
    bool Eye() const { return eye_; }

private:
    int frames_ = 0;
    bool last_ = false, eye_ = false;
};

// While it lives, two numbers of the engine's say another size.
class SizeHeld {
public:
    SizeHeld(int& width, int& height, std::array<int, 2> size)
        : width_(width), height_(height), was_{std::exchange(width, size[0]), std::exchange(height, size[1])} {}
    ~SizeHeld() {
        width_ = was_[0];
        height_ = was_[1];
    }
    SizeHeld(const SizeHeld&) = delete;
    SizeHeld& operator=(const SizeHeld&) = delete;

private:
    int& width_;
    int& height_;
    const std::array<int, 2> was_;
};

// The panel that the HUD hangs on, as a head that has leaned sees through it: its camera, and the edges of the panel.
struct Panel {
    Matrix camera{};
    vr::Edges edges;
};

inline Panel PanelOf(const vr::View& v, const cu::FQuat4d& base, const uht::headset::Place& head, float aspect) {
    const cu::FQuat4d turn = uht::headset::Turn(v.panel);
    const cu::FVector at = cu::QuatRotateVec(cu::QuatInv(turn), uht::headset::Offset(v.head.at, 1));
    return {MatrixOf({head.at, cu::QuatMul(base, turn)}),
            vr::EdgesOfHud({static_cast<float>(at.Y), static_cast<float>(at.Z), static_cast<float>(at.X)}, aspect)};
}

// Where `point` is on the panel, 0 to 1 from its top left, or outside that. False behind it.
inline bool OnPanel(const Panel& p, const float point[3], float& x, float& y) {
    const Matrix& m = p.camera;
    float at[3];
    for (int axis = 0; axis < 3; ++axis) {
        at[axis] = 0;
        for (int row = 0; row < 3; ++row) at[axis] += m[static_cast<std::size_t>(row * 4 + axis)] * (point[row] - m[static_cast<std::size_t>(row * 4 + 3)]);
    }
    if (!(at[1] > 0.01f)) return false;
    x = (at[0] / at[1] - p.edges.left) / (p.edges.right - p.edges.left);
    y = (p.edges.up - at[2] / at[1]) / (p.edges.up - p.edges.down);
    return true;
}

// A point that a camera with an even lens has at that place of its picture, `ahead` metres off.
inline void PointAt(const float camera[12], float fov, float ratio, float x, float y, float ahead, float out[3]) {
    const float up = std::tan(fov / 2) * (1 - 2 * y) * ahead, across = std::tan(fov / 2) * ratio * (2 * x - 1) * ahead;
    for (int row = 0; row < 3; ++row)
        out[row] = camera[row * 4 + 3] + camera[row * 4] * across + camera[row * 4 + 1] * ahead + camera[row * 4 + 2] * up;
}

}  // namespace uht::cry::eyes
