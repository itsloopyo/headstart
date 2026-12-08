// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <set>
#include <vector>

// The first-person walk of [[module]] unreal.gta_trilogy.steering in San
// Andreas, and the game code it is found by. San Andreas turns the player to
// the way the keys push and walks him forward: he has no sideways or
// backwards walk. Between the function that reads the keys and the one that
// turns him and lays the animation's movement along the way his body faces,
// the heading is held on the view and the movement is turned onto the keys'
// direction, so the body stays under the view and A, D and S step him left,
// right and back. The same step as the original game's in
// native/renderware/src/rw_walk.h.
namespace uht::gta_trilogy {

struct WalkStep {
    float x, y;
};

// The ped's movement for this frame (`x` to its right, `y` ahead, as the
// animation gave it for a body facing `body`), turned so a body that stays
// facing `body` moves as one facing `keys` would. Headings in radians as the
// game keeps a ped's: 0 faces +y, growing toward -x.
inline WalkStep TurnedStep(float body, float keys, float x, float y) {
    const float turn = keys - body;
    const float c = std::cos(turn), s = std::sin(turn);
    return {x * c - y * s, x * s + y * c};
}

struct WalkPed {
    float heading, goal;  // the way it faces and the heading it turns to
    float x, y;           // its movement this frame
};

// The goal the control function is handed while the view is at the eye: the
// goal as it was, a float's step away and still inside the turn it was in.
// The function writes a goal only while the keys are pushed, so one that
// comes back as this was not written.
inline float MarkedGoal(float goal) { return std::nextafter(goal, goal < 0 ? 4.0f : -4.0f); }

class WalkSteering {
public:
    // The control function has run and left `goal` as the heading to turn to.
    // With `keys` it wrote it this frame: the keys' angle from straight ahead
    // less `orientation`, the way the game's camera looked. That camera is
    // the game's own, which turns on from the view by as much as the game
    // turns it in a frame. Without keys the goal is the one the last steered
    // frame left, unless something else has turned the ped since (a script, a
    // walk to a car door).
    void Controlled(float goal, float orientation, bool keys) {
        controlGoal_ = goal;
        orientation_ = orientation;
        keys_ = keys;
        others_ = !keys && steered_ && goal != left_;
    }

    // Before the velocity function: the ped faces `view` and its movement goes
    // the keys' angle from the view, as they are pushed or as it last was
    // while he slows down after. The movement is laid along the way his body
    // faced coming in, which is the heading he had. False, with the ped left
    // alone, when the goal is not the keys' or the last steered frame's:
    // written after the control function (a fight's target, a gun's aim) or
    // before it with no keys pushed.
    bool Steer(WalkPed& ped, float view) {
        if (others_ || ped.goal != controlGoal_) {
            fromView_ = 0;
            return false;
        }
        if (keys_) fromView_ = ped.goal + orientation_;
        else if (ped.x == 0 && ped.y == 0) fromView_ = 0;
        const WalkStep step = TurnedStep(ped.heading, view + fromView_, ped.x, ped.y);
        ped = {view, view, step.x, step.y};
        left_ = view;
        steered_ = true;
        return true;
    }

private:
    float controlGoal_ = 0;
    float orientation_ = 0;
    float fromView_ = 0;
    float left_ = 0;
    bool keys_ = false;
    bool steered_ = false;
    bool others_ = false;
};

namespace walk_detail {

inline std::int32_t Disp32(const std::uint8_t* b, std::size_t at) {
    std::int32_t v;
    std::memcpy(&v, b + at, sizeof v);
    return v;
}

// movss xmm, [base + disp32] at `i`: its length, base register and disp32.
struct Load {
    std::size_t length = 0;
    int base = 0;
    std::int32_t disp = 0;
};

inline std::optional<Load> LoadAt(const std::uint8_t* b, std::size_t size, std::size_t i) {
    if (i + 9 > size || b[i] != 0xf3) return std::nullopt;
    std::size_t k = i + 1;
    std::uint8_t rex = 0;
    if ((b[k] & 0xf0) == 0x40) rex = b[k++];
    if (k + 7 > size || b[k] != 0x0f || b[k + 1] != 0x10) return std::nullopt;
    const std::uint8_t modrm = b[k + 2];
    if ((modrm >> 6) != 2 || (modrm & 7) == 4) return std::nullopt;
    return Load{k + 7 - i, (modrm & 7) | ((rex & 1) << 3), Disp32(b, k + 3)};
}

// An SSE scalar op `opcode` after F3 and an optional REX at `i`: where its ModRM byte is.
inline std::optional<std::size_t> ScalarOp(const std::uint8_t* b, std::size_t size, std::size_t i, std::uint8_t opcode) {
    if (i + 4 > size || b[i] != 0xf3) return std::nullopt;
    std::size_t k = i + 1;
    if ((b[k] & 0xf0) == 0x40) ++k;
    if (k + 3 > size || b[k] != 0x0f || b[k + 1] != opcode) return std::nullopt;
    return k + 2;
}

}  // namespace walk_detail

// Where the velocity function turns the ped: it loads the heading, then the
// turn rate two floats on and multiplies it by a constant, then the heading
// to turn to between them, all off one register.
struct HeadingRead {
    std::size_t at = 0;
    std::int32_t heading = 0;  // the goal is the next float
    int base = 0;
};

inline std::vector<HeadingRead> HeadingReads(const std::uint8_t* b, std::size_t size) {
    using namespace walk_detail;
    std::vector<HeadingRead> out;
    for (std::size_t i = 0; i + 9 <= size; ++i) {
        const auto heading = LoadAt(b, size, i);
        if (!heading || heading->disp < 0x100 || heading->disp > 0x4000) continue;
        for (std::size_t j = i + heading->length; j < i + 64 && j < size; ++j) {
            const auto rate = LoadAt(b, size, j);
            if (!rate || rate->base != heading->base || rate->disp != heading->disp + 8) continue;
            // mulss xmm, [rip + constant]
            const auto mul = ScalarOp(b, size, j + rate->length, 0x59);
            if (!mul || *mul + 5 > size || (b[*mul] & 0xc7) != 0x05) break;
            for (std::size_t q = *mul + 5; q < *mul + 45 && q < size; ++q) {
                const auto goal = LoadAt(b, size, q);
                if (goal && goal->base == heading->base && goal->disp == heading->disp + 4) {
                    out.push_back({i, heading->disp, heading->base});
                    break;
                }
            }
            break;
        }
    }
    return out;
}

// In the velocity function's bytes: the offsets off `base` of the floats
// multiplied in the 24 bytes after a square root is taken. The function makes
// the ped's speed from the animation's movement there, the part ahead and
// the part to the right each scaled by the root of what the slope leaves it.
inline std::set<std::int32_t> ShiftReads(const std::uint8_t* b, std::size_t size, int base) {
    using namespace walk_detail;
    std::set<std::int32_t> out;
    for (std::size_t i = 0; i + 4 <= size; ++i) {
        // sqrtss xmm, xmm
        const auto root = ScalarOp(b, size, i, 0x51);
        if (!root || (b[*root] >> 6) != 3) continue;
        for (std::size_t j = *root + 1; j < *root + 25 && j < size; ++j) {
            // mulss xmm, [base + disp32]
            const auto mul = ScalarOp(b, size, j, 0x59);
            if (!mul || *mul + 5 > size || (b[*mul] >> 6) != 2 || (b[*mul] & 7) == 4) continue;
            const std::uint8_t rex = (b[j + 1] & 0xf0) == 0x40 ? b[j + 1] : 0;
            if (((b[*mul] & 7) | ((rex & 1) << 3)) == base) out.insert(Disp32(b, *mul + 1));
        }
    }
    return out;
}

// Where the on-foot control function asks whether the active camera's mode is
// one of the on-foot, first-person, string and boat cameras, before it sets
// the heading to turn to from the keys and the camera: a 16-bit compare of
// the mode with 0x16, then a bit test of it against the mask 0x450010, each
// followed by a conditional jump.
inline std::vector<std::size_t> ControlIdioms(const std::uint8_t* b, std::size_t size) {
    static constexpr std::uint8_t kHead[] = {0x66, 0x83, 0xf8, 0x16, 0x0f, 0x87};
    static constexpr std::uint8_t kTail[] = {0xba, 0x10, 0x00, 0x45, 0x00, 0x0f, 0xa3, 0xc2, 0x0f, 0x83};
    std::vector<std::size_t> out;
    for (std::size_t i = 0; i + 24 <= size; ++i)
        if (std::memcmp(b + i, kHead, sizeof kHead) == 0 && std::memcmp(b + i + 10, kTail, sizeof kTail) == 0) out.push_back(i);
    return out;
}

// Where the control function makes the heading to turn to from the keys:
// their angle less a float the game keeps, its camera's orientation, brought
// into one turn by a call and stored `goal` bytes into the ped:
// subss xmm0, [rip + d]; call; movss [r + goal], xmm0. For each such place,
// where that float is, in bytes from the start of `b`.
inline std::vector<std::int64_t> OrientationReads(const std::uint8_t* b, std::size_t size, std::int32_t goal) {
    static constexpr std::uint8_t kSub[] = {0xf3, 0x0f, 0x5c, 0x05};
    static constexpr std::uint8_t kStore[] = {0xf3, 0x0f, 0x11};
    std::vector<std::int64_t> out;
    for (std::size_t i = 0; i + 21 <= size; ++i) {
        if (std::memcmp(b + i, kSub, sizeof kSub) != 0 || b[i + 8] != 0xe8 || std::memcmp(b + i + 13, kStore, sizeof kStore) != 0) continue;
        const std::uint8_t modrm = b[i + 16];
        if ((modrm >> 6) != 2 || ((modrm >> 3) & 7) != 0 || (modrm & 7) == 4 || walk_detail::Disp32(b, i + 17) != goal) continue;
        out.push_back(static_cast<std::int64_t>(i) + 8 + walk_detail::Disp32(b, i + 4));
    }
    return out;
}

}  // namespace uht::gta_trilogy
