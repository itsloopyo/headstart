// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <numbers>
#include <optional>
#include <utility>

#include <cameraunlock/unreal/ue_math.h>

#include "red_frame.h"
#include "vr/vr_math.h"
#include "vr/vr_view.h"

// A headset's lenses as REDengine's cameras have theirs: a field of view up and down in degrees, a shape, and for an eye
// a point `ahead` that the lens is turned towards from half of `apart` to its side.
namespace uht::red::lens {

struct Camera {
    float fov = 0, aspect = 0;
};
struct Eye {
    Camera camera;
    float apart = 0, ahead = 0;
};

// Where the engine's camera keeps them, and how much it is zoomed in.
constexpr std::size_t kFov = 0x20, kAspect = 0x28, kZoom = 0x2C, kApart = 0x3C0, kLensAhead = 0x3C4;

// The whole of a lens, for an eye that is never magnified. Leave out the last two and the eye sees straight ahead.
inline void Give(std::uint8_t* eye, const Eye& e) {
    const auto put = [&](std::size_t o, float v) { std::memcpy(eye + o, &v, sizeof v); };
    put(kFov, e.camera.fov);
    put(kAspect, e.camera.aspect);
    put(kZoom, 1);
    put(kApart, e.apart);
    put(kLensAhead, e.ahead);
}

// And where it keeps how far an eye's lens reaches to each side, at the nearest it draws.
constexpr std::size_t kLeft = 0x3C8, kRight = 0x3CC;

// For `m`, by which the engine works out how far still things moved in an eye's picture since the last (rows that make x, y, z
// and w). It is made of the eye's own lens, but what the graphics card then writes is what a lens would have that sees as far to
// the left as to the right: measured for a turn, the least movement is in the middle of the picture and not where the lens looks
// straight ahead. Moving `m` across by as much again puts it there. Without it the ground and all else that is still smears as
// the head turns.
inline void Still(float* m, float left, float right) {
    const float middle = (left + right) / (left - right);
    for (int k = 0; k < 4; ++k) m[k] += middle * m[12 + k];
    for (int row = 0; row < 4; ++row) m[4 * row + 3] -= middle * m[4 * row];
}

// For the step that darkens corners and creases. It goes from a point of the picture to a place by `both`, half of how far the
// frame's one camera sees across and up, and from a place to a point by the same of the eye it is in, from `eyes`: two rows of
// four, the left's first. The engine's own eyes have the frame's lens. A headset's are narrower, as the frame's sees all that both
// do, and then flat walls darken towards the middle of each eye's picture.
inline void Shade(float* both, const float* eyes) {
    for (int k = 0; k < 2; ++k) both[k] = (eyes[k] + eyes[4 + k]) / 2;
}

inline float Degrees(float tangent) { return 2 * std::atan(tangent) * 180 / std::numbers::pi_v<float>; }

// What the engine draws for the eye `e`: as much up as down, whichever is more.
inline vr::Fov Drawn(const vr::Fov& f) {
    const float up = std::max(f.up, -f.down);
    return {f.left, f.right, up, -up};
}

// `right` is which of the two. The sides are at -t - x / ahead and t - x / ahead, t being half the width one unit ahead
// and x half of `apart`, below zero for the left eye.
inline Eye Of(const vr::Fov& drawn, bool right) {
    constexpr float kEyes = 0.064f, kFar = 10000;
    const vr::Edges e = vr::EdgesOf(drawn.left, drawn.right, drawn.up, drawn.down);
    const float t = (e.right - e.left) / 2, middle = (e.right + e.left) / 2;
    Eye out;
    out.camera = {Degrees(e.up), t / e.up};
    out.ahead = std::min(kEyes / 2 / std::max(std::fabs(middle), 1e-9f), kFar);
    out.apart = -2 * middle * out.ahead * (right ? 1.0f : -1.0f);
    return out;
}

// One camera that sees all that both eyes do, which the engine chooses by what there is to draw.
inline Camera Around(const std::array<vr::Fov, 2>& eyes) {
    float across = 0, up = 0;
    for (const vr::Fov& f : eyes) {
        const vr::Edges e = vr::EdgesOf(f.left, f.right, f.up, f.down);
        across = std::max({across, e.right, -e.left});
        up = std::max({up, e.up, -e.down});
    }
    return {Degrees(up), across / up};
}

// `camera` gets the lens that sees all that both eyes do, before its eyes are made from it. The engine counts distances for more
// the wider a camera's lens is, about 3.5 times at 110 degrees, and then leaves out walls and far buildings, or draws plainer
// ones. `farness` is by how much it does so for the game's own lens, and stays with the camera and its eyes: the engine makes the
// camera again from the wide lens on the way to drawing, and has worked it out anew by then.
constexpr std::size_t kFarness = 0x24;
template <class Update>
void Widen(std::uint8_t* camera, const Camera& around, float& farness, Update&& update) {
    const auto put = [&](std::size_t o, float v) { std::memcpy(camera + o, &v, sizeof v); };
    float fov;
    std::memcpy(&fov, camera + kFov, sizeof fov);
    if (fov != around.fov) std::memcpy(&farness, camera + kFarness, sizeof farness);
    put(kFov, around.fov);
    put(kAspect, around.aspect);
    put(kZoom, 1);  // a headset's whole view is never magnified
    update(camera);
    put(kFarness, farness);
}

// An eye of a headset from between both: where, in metres ahead, to the right and up, and which way it faces.
struct Seat {
    vr::Fov fov;
    cameraunlock::unreal::FVector at;
    cameraunlock::unreal::FQuat4d turn;
};

// One camera between the eyes that sees all of what they do from `kNearest` on, whichever way each is turned. Where the
// engine's own code makes one camera of both eyes after this, it moves it a little ahead: `kAhead` allows for that.
inline Camera Seeing(const std::array<Seat, 2>& eyes) {
    constexpr double kNearest = 0.5, kAhead = 0.03, kWidest = 8;
    double across = 0, up = 0;
    const auto reach = [&](double ahead, double right, double high) {
        const double by = std::max(ahead, 1e-6);
        across = std::max(across, std::min(std::fabs(right) / by, kWidest));
        up = std::max(up, std::min(std::fabs(high) / by, kWidest));
    };
    for (const Seat& eye : eyes) {
        const vr::Edges e = vr::EdgesOf(eye.fov.left, eye.fov.right, eye.fov.up, eye.fov.down);
        for (const float y : {e.left, e.right})
            for (const float z : {e.up, e.down}) {
                const cameraunlock::unreal::FVector to = cameraunlock::unreal::QuatRotateVec(eye.turn, {1, y, z});
                reach(to.X, to.Y, to.Z);
                if (to.X <= 0) continue;
                const double along = (kNearest - eye.at.X) / to.X;
                reach(kNearest - kAhead, eye.at.Y + to.Y * along, eye.at.Z + to.Z * along);
            }
    }
    return {Degrees(static_cast<float>(up)), static_cast<float>(across / up)};
}

// `original` makes a copy of a camera with eyes into one of what both see, which the engine chooses what to draw by. It counts
// distances for more the wider the lens, so that in a headset things would go out of sight at about half of how far they are
// seen on a screen, and it takes both eyes to face one way. A camera given `sees` gets that in its place, and stays where the
// head is.
template <class Original, class Update>
void Cull(std::uint8_t* camera, const std::optional<Camera>& sees, Original&& original, Update&& update) {
    if (!sees) return original(camera);
    const auto put = [&](std::size_t o, float v) { std::memcpy(camera + o, &v, sizeof v); };
    put(kFov, sees->fov);
    put(kAspect, sees->aspect);
    put(kZoom, 1);
    update(camera);
}

// A place so far ahead, to the right and up from the head, seen through a panel whose edges are there: -1 to 1 across and
// up it. One behind is at the corner on its side, which is the engine's way.
inline std::array<float, 2> Through(const vr::Edges& panel, const std::array<float, 3>& to) {
    constexpr float kNear = 0.02f;
    const auto [ahead, right, up] = to;
    if (ahead < kNear) return {right < 0 ? -1.0f : 1.0f, up < 0 ? -1.0f : 1.0f};
    return {(2 * right / ahead - panel.right - panel.left) / (panel.right - panel.left), (2 * up / ahead - panel.up - panel.down) / (panel.up - panel.down)};
}

// By more than a tenth of a degree. The engine makes both eyes' turns from one, so they never differ in sign alone.
inline bool TurnedApart(const std::array<float, 4>& a, const std::array<float, 4>& b) {
    for (std::size_t i = 0; i < 4; ++i)
        if (std::fabs(a[i] - b[i]) > 1e-3f) return true;
    return false;
}

// How far a camera is from where one was placed, or nothing where it is another camera. A head moves less than this from
// one frame to the next, so the placed one that is meant is the nearest.
inline std::optional<double> Apart(const std::array<std::int32_t, 3>& at, const std::array<float, 4>& q, const std::array<std::int32_t, 3>& placed,
                                   const std::array<float, 4>& turned) {
    constexpr double kNear = frame::kFixedPerMetre / 100, kTurned = 1e-3;
    double off = 0;
    for (std::size_t i = 0; i < 3; ++i) {
        const double d = std::abs(static_cast<double>(at[i]) - placed[i]);
        if (d > kNear) return std::nullopt;
        off += d / kNear;
    }
    for (std::size_t i = 0; i < 4; ++i) {
        const double d = std::abs(static_cast<double>(q[i]) - turned[i]);
        if (d > kTurned) return std::nullopt;
        off += d / kTurned;
    }
    return off;
}

// When to turn the engine's own mode on and off: a camera has to have its eyes before a frame is drawn from them, and
// frames on their way are drawn from them still. Once a frame.
class Asking {
public:
    enum class Step { None, Take, Draw, Stop, GiveBack };
    Step Tick(bool on) {
        if (on != on_) {
            on_ = on;
            since_ = 0;
            if (!on) return Step::Stop;
            // Asked again before it was given back: what the engine has is still ours, and not the player's.
            return std::exchange(taken_, true) ? Step::None : Step::Take;
        }
        if (since_ > kFramesBetween || ++since_ <= kFramesBetween) return Step::None;
        if (on) return Step::Draw;
        return std::exchange(taken_, false) ? Step::GiveBack : Step::None;
    }

private:
    static constexpr int kFramesBetween = 8;
    bool on_ = false, taken_ = false;
    int since_ = 0;
};

// Tells frames of a head that is still from each other: the frame's slot in the last bits of a place, under 0.1 mm.
inline std::int32_t Marked(std::int32_t fixed, int slot) { return (fixed & ~7) | slot; }

// Which frame generation the engine is to have on its output, 2 and 3 being AMD's: none in place of those. That is what
// its own menu does, and it makes the output's swap chain again for it.
inline std::uint8_t WithoutAmds(std::uint8_t kind) { return kind == 2 || kind == 3 ? 0 : kind; }

// What a view is drawn with, the engine's first word of it, without what does not suit the eyes: in a headset the
// effects made for a flat picture, and the haze in the air for eyes turned apart.
inline std::uint64_t Effects(std::uint64_t word, bool headset, bool apart) {
    constexpr std::uint64_t kLensFlares = 1ull << 2, kDepthOfField = 1ull << 5, kVignette = 1ull << 7, kMotionBlur = 1ull << 17,
                            kColourFringes = 1ull << 19, kHaze = 1ull << 24, kFilmGrain = 1ull << 30;
    if (headset) word &= ~(kLensFlares | kDepthOfField | kVignette | kMotionBlur | kColourFringes | kFilmGrain);
    if (apart) word &= ~kHaze;
    return word;
}

}  // namespace uht::red::lens
