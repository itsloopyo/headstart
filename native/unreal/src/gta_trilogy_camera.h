// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <map>
#include <optional>
#include <vector>

#include "game_math.h"

// The pure half of [[module]] unreal.gta_trilogy.steering
// (gta_trilogy_steering.h): where the original game's camera keeps what the
// steering reads and writes, read off the game's own code, and the arithmetic
// of holding a camera that trails its target on the view's heading.
namespace uht::gta_trilogy {

inline double Wrap(double radians) { return std::remainder(radians, 2 * kPi); }

namespace detail {

// An optional REX prefix at `i`; the offset past it.
inline std::size_t PastRex(const std::uint8_t* b, std::size_t size, std::size_t i) {
    return i < size && (b[i] & 0xf0) == 0x40 ? i + 1 : i;
}

inline std::int32_t Disp32(const std::uint8_t* b, std::size_t i) {
    std::int32_t v;
    std::memcpy(&v, b + i, sizeof v);
    return v;
}

// A ModRM byte addressing [base + index + disp32].
inline bool Indexed(std::uint8_t modrm) { return (modrm & 0xc7) == 0x84; }
// A ModRM byte addressing [register + disp32] with no index.
inline bool Plain(std::uint8_t modrm) { return (modrm & 0xc0) == 0x80 && (modrm & 7) != 4; }

// One three-float vector copied from [base + index + from] to [register + to]:
// movsd xmm, [base+index+from]; movsd [register+to], xmm;
// mov r32, [base+index+from+8]; mov [register+to+8], r32.
// The offset past it, or 0 when `i` does not start one.
inline std::size_t VectorCopy(const std::uint8_t* b, std::size_t size, std::size_t i, std::int32_t& from, std::int32_t& to) {
    if (i + 40 > size || b[i] != 0xf2) return 0;
    std::size_t k = PastRex(b, size, i + 1);
    if (b[k] != 0x0f || b[k + 1] != 0x10 || !Indexed(b[k + 2])) return 0;
    from = Disp32(b, k + 4);
    k += 8;
    if (b[k] != 0xf2) return 0;
    k = PastRex(b, size, k + 1);
    if (b[k] != 0x0f || b[k + 1] != 0x11 || !Plain(b[k + 2])) return 0;
    to = Disp32(b, k + 3);
    k += 7;
    k = PastRex(b, size, k);
    if (b[k] != 0x8b || !Indexed(b[k + 1]) || Disp32(b, k + 3) != from + 8) return 0;
    k += 7;
    k = PastRex(b, size, k);
    if (b[k] != 0x89 || !Plain(b[k + 1]) || Disp32(b, k + 2) != to + 8) return 0;
    return k + 6;
}

}  // namespace detail

// Where the camera starts a transition between two of its modes, it keeps the
// active camera's source, the point it looks at and its up vector in three
// vectors of its own that lie one after another, and then the two angles the
// active camera really looks along. One match of that code: the offsets from
// the camera to the first camera's source, target and heading angle (the
// pitch angle lies straight after it), the size of one camera, and the
// camera's field that says which of its cameras is active.
struct TransitionIdiom {
    std::size_t at = 0;
    std::int32_t source = 0, target = 0, camHeading = 0;
    std::int32_t camSize = 0;
    std::uint8_t activeCam = 0;
};

namespace detail {

// The active camera's index and the size it is multiplied by, in the bytes
// before `end`: movzx r32, byte [register + disp8], then either
// imul r64, r64, imm32 or lea r64, [r + r*scale] with shl r64, imm8.
inline bool ActiveCamIndex(const std::uint8_t* b, std::size_t begin, std::size_t end, std::uint8_t& activeCam, std::int32_t& camSize) {
    bool found = false;
    for (std::size_t j = begin; j + 4 <= end; ++j) {
        if (b[j] != 0x0f || b[j + 1] != 0xb6 || (b[j + 2] & 0xc0) != 0x40 || (b[j + 2] & 7) == 4) continue;
        std::size_t k = j + 4;
        if (k + 7 <= end && (b[k] & 0xf8) == 0x48 && b[k + 1] == 0x69 && (b[k + 2] & 0xc0) == 0xc0) {
            activeCam = b[j + 3];
            camSize = Disp32(b, k + 3);
            found = true;
        } else if (k + 8 <= end && (b[k] & 0xf8) == 0x48 && b[k + 1] == 0x8d && (b[k + 2] & 0xc7) == 0x04 &&
                   (b[k + 3] & 7) != 5 && (b[k + 3] & 7) == ((b[k + 3] >> 3) & 7) && (b[k + 4] & 0xf8) == 0x48 && b[k + 5] == 0xc1 && (b[k + 6] & 0xf8) == 0xe0 &&
                   b[k + 7] < 16) {
            activeCam = b[j + 3];
            camSize = static_cast<std::int32_t>((1 + (1 << (b[k + 3] >> 6))) << b[k + 7]);
            found = true;
        }
    }
    return found;
}

}  // namespace detail

// Every match in `b`. The three copies are told from other runs of vector
// copies by what they copy: the source, then the target, which lies before it
// in the camera, then the up vector, two vectors past the source.
inline std::vector<TransitionIdiom> TransitionIdioms(const std::uint8_t* b, std::size_t size) {
    constexpr std::int32_t kVector = 12;
    constexpr std::size_t kBefore = 24;
    std::vector<TransitionIdiom> out;
    for (std::size_t i = kBefore; i < size; ++i) {
        if (b[i] != 0xf2) continue;
        std::int32_t from[3], to[3];
        std::size_t k = i;
        bool ok = true;
        for (int n = 0; n < 3 && ok; ++n) ok = (k = detail::VectorCopy(b, size, k, from[n], to[n])) != 0;
        if (!ok || to[1] != to[0] + kVector || to[2] != to[1] + kVector) continue;
        if (from[2] != from[0] + 2 * kVector || !(from[1] > 0 && from[1] < from[0])) continue;
        std::uint8_t active = 0;
        std::int32_t camSize = 0;
        if (!detail::ActiveCamIndex(b, i - kBefore, i, active, camSize)) continue;
        // mov r32, [base+index+camPitch]; mov [register+..], r32; movss xmm, [base+index+camHeading],
        // the pitch angle lying straight after the heading angle.
        k = detail::PastRex(b, size, k);
        if (k + 24 > size || b[k] != 0x8b || !detail::Indexed(b[k + 1])) continue;
        const std::int32_t camPitch = detail::Disp32(b, k + 3);
        k = detail::PastRex(b, size, k + 7);
        if (b[k] != 0x89 || !detail::Plain(b[k + 1])) continue;
        k += 6;
        if (b[k] != 0xf3) continue;
        k = detail::PastRex(b, size, k + 1);
        if (b[k] != 0x0f || b[k + 1] != 0x10 || !detail::Indexed(b[k + 2])) continue;
        const std::int32_t camHeading = detail::Disp32(b, k + 4);
        if (camPitch != camHeading + 4) continue;
        out.push_back({i, from[0], from[1], camHeading, camSize, active});
    }
    return out;
}

// The offset the transition's code reads most as a 16-bit value through
// [base + index + disp32]: the active camera's mode, which it checks against
// one mode after another. Nothing unless one offset is read three times or
// more and more often than any other.
inline std::optional<std::int32_t> ModeOffset(const std::uint8_t* b, std::size_t size) {
    std::map<std::int32_t, int> reads;
    const auto count = [&](std::size_t disp) {
        if (disp + 4 > size) return;
        const std::int32_t v = detail::Disp32(b, disp);
        if (v > 0 && v < 0x1000) ++reads[v];
    };
    for (std::size_t i = 0; i + 8 <= size; ++i) {
        // movzx or movsx r, word [base+index+disp32]
        if (b[i] == 0x0f && (b[i + 1] == 0xb7 || b[i + 1] == 0xbf) && detail::Indexed(b[i + 2])) count(i + 4);
        if (b[i] != 0x66) continue;
        const std::size_t k = detail::PastRex(b, size, i + 1);
        if (k + 7 > size) continue;
        // cmp word [base+index+disp32], imm8
        if (b[k] == 0x83 && b[k + 1] == 0xbc) count(k + 3);
        // cmp or mov between a 16-bit register and [base+index+disp32]
        if ((b[k] == 0x39 || b[k] == 0x3b || b[k] == 0x89 || b[k] == 0x8b) && detail::Indexed(b[k + 1])) count(k + 3);
    }
    std::optional<std::int32_t> best;
    int most = 0, next = 0;
    for (const auto& [offset, n] : reads) {
        if (n > most) next = most, most = n, best = offset;
        else if (n > next) next = n;
    }
    if (most < 3 || most == next) return std::nullopt;
    return best;
}

// The follow camera's pitch is a variable of the game's own, apart from its
// cameras: an angle written into a camera's own fields is overwritten from it
// on the next frame (Vice City rig run b6). Where the transition's code finds
// the active camera following the character on foot, it copies that variable
// into the camera: cmp word [base+index+mode], imm8; jne;
// movss xmm, [rip+X]; movss [base+index+disp32], xmm. One match: X as an
// offset from `b`, and the mode the camera follows the character in.
struct FollowPitch {
    std::ptrdiff_t at = 0;
    std::int16_t mode = 0;
};

inline std::vector<FollowPitch> FollowPitchReads(const std::uint8_t* b, std::size_t size, std::int32_t modeOffset) {
    std::vector<FollowPitch> out;
    for (std::size_t i = 0; i + 34 <= size; ++i) {
        if (b[i] != 0x66) continue;
        std::size_t k = detail::PastRex(b, size, i + 1);
        if (b[k] != 0x83 || b[k + 1] != 0xbc || detail::Disp32(b, k + 3) != modeOffset) continue;
        const std::int16_t mode = static_cast<std::int8_t>(b[k + 7]);
        k += 8;
        if (b[k] == 0x0f && b[k + 1] == 0x85) k += 6;
        else if (b[k] == 0x75) k += 2;
        else continue;
        if (b[k] != 0xf3) continue;
        k = detail::PastRex(b, size, k + 1);
        if (b[k] != 0x0f || b[k + 1] != 0x10 || (b[k + 2] & 0xc7) != 0x05) continue;
        const std::uint8_t xmm = b[k + 2] & 0x38;
        const std::ptrdiff_t x = static_cast<std::ptrdiff_t>(k + 7) + detail::Disp32(b, k + 3);
        k += 7;
        if (b[k] != 0xf3) continue;
        k = detail::PastRex(b, size, k + 1);
        if (b[k] != 0x0f || b[k + 1] != 0x11 || !detail::Indexed(b[k + 2]) || (b[k + 2] & 0x38) != xmm) continue;
        out.push_back({x, mode});
    }
    return out;
}

// Code that reads the camera's active-camera field by its address and then
// takes the address of the first camera's mode: movzx r32, byte [rip+X] and,
// within 32 bytes, lea r64, [rip+Y] with Y - X == `modeFromActive`. Each
// match's X, as an offset from `b`.
inline std::vector<std::ptrdiff_t> ActiveCamReads(const std::uint8_t* b, std::size_t size, std::int32_t modeFromActive) {
    constexpr std::size_t kWithin = 32;
    std::vector<std::ptrdiff_t> out;
    for (std::size_t i = 0; i + 7 <= size; ++i) {
        if (b[i] != 0x0f || b[i + 1] != 0xb6 || (b[i + 2] & 0xc7) != 0x05) continue;
        const std::ptrdiff_t x = static_cast<std::ptrdiff_t>(i + 7) + detail::Disp32(b, i + 3);
        for (std::size_t j = i + 7; j + 7 <= size && j < i + 7 + kWithin; ++j) {
            if ((b[j] != 0x48 && b[j] != 0x4c) || b[j + 1] != 0x8d || (b[j + 2] & 0xc7) != 0x05) continue;
            const std::ptrdiff_t y = static_cast<std::ptrdiff_t>(j + 7) + detail::Disp32(b, j + 3);
            if (y - x == modeFromActive) {
                out.push_back(x);
                break;
            }
        }
    }
    return out;
}

// The original game's world from Unreal's: x is the same, y is mirrored, and a
// centimetre is a hundredth of a unit (the camera at 133.86, -822.33 where
// Unreal has it at 13386, 82233; Vice City rig run a3). A heading here is the
// angle of a ground direction in the game's world, radians, counterclockwise
// from +x, so Unreal's yaw in degrees, negated.
inline double HeadingOfYaw(double yawDegrees) { return Wrap(-yawDegrees * kPi / 180.0); }
inline double YawOfHeading(double heading) { return -Wrap(heading) * 180.0 / kPi; }

// The camera's pitch angle is positive looking down; Unreal's pitch is degrees up.
inline double PitchOfCamPitch(double camPitch) { return -camPitch * 180.0 / kPi; }

// A follow camera that trails its target on a string: each frame the game
// keeps the camera where it was, pulls it along the line to the target's new
// place, and turns it by what the player's look input asks. Walking sideways
// moves the target across that line, so the camera swings round behind the
// character by itself; and while the character walks the game eases the
// camera's pitch level. Held on the view, the camera is put back behind the
// target along the view's heading after every frame of the game's. While the
// player gives look input, what the game's camera turned by beyond what the
// string explains is that input, at the game's own sensitivity and inversion,
// and turns the view; so does what its pitch moved by, and the pitch is put
// back to where it was. The game's pitch is kept near level throughout, so its
// own limits are never reached and the view pitches further than its camera
// can. With no look input the view does not turn, whatever the game's camera
// did.
struct HeldView {
    bool held = false;
    // Let go of and not forgotten: taken hold of again with the game's camera
    // still on the heading it was left on, the view keeps the pitch it had.
    bool resumes = false;
    double heading = 0;      // the view's, radians in the game's world
    double pitch = 0;        // the view's, as the camera's pitch angle
    float wrote[2]{};        // where the source was last put
    float target[2]{};       // the target that frame
    float camPitchKept = 0;  // the pitch the game's camera is kept at
    bool input = false;      // look input seen since the game last ran a frame
    bool pitching = false;   // and of it, input up or down
    int open = 0;            // frames of the game's still read as look input
    int openPitch = 0;       // and as input up or down
};

// What the game's camera holds now.
struct SeenCamera {
    double heading = 0;  // the heading it looks along
    float camPitch = 0;  // the game's pitch for it
    float target[2]{};
    float source[2]{};
    bool input = false;  // the mouse moved or the look stick is off its centre
    // Of that input, some is up or down. Without it the game's pitch moves only
    // by its own easing, which the view does not follow.
    bool pitching = false;
    // Of that input, some is left or right.
    bool turning = false;
};

struct ViewStep {
    double heading = 0, pitch = 0;  // the view's this frame
    bool writeSource = false;
    float source[2]{};
    bool writeCamPitch = false;
    float camPitch = 0;
};

// A turn smaller than this is the arithmetic's noise, not the player's hand.
inline constexpr double kStringNoiseRadians = 2e-5;
// A target that moved further than this in a frame was put somewhere else
// (a teleport, a respawn): the frame says nothing of the look input.
inline constexpr double kStringJump = 5.0;
// The game's camera answers the mouse and the stick over a frame or two, so
// its turns are read as look input for this many frames after the last input.
inline constexpr int kLookFrames = 3;
// The source is put at least this far behind the target. Closer, a sideways
// step is a large turn of the line between them, and the keys walk off the
// view's heading by it (27 degrees with the camera pitched down, Vice City rig
// run b2).
inline constexpr double kHoldLength = 4.0;
// The view's pitch stops short of straight up and down.
inline constexpr double kPitchLimit = 1.45;
// The game's pitch is left to ease as it likes within this of level, and put
// back to it beyond: Vice City rests its camera at 0.05 and stops it at 1.0
// down and 0.404 up (rig runs a3 and b6).
inline constexpr float kLevelBand = 0.1f;
// The game's camera is still on the heading it was left on when it is within this of it.
inline constexpr double kResumeRadians = 0.02;

inline void LetGoOf(HeldView& h, bool forget) {
    h.resumes = !forget && (h.held || h.resumes);
    h.held = false;
}

inline ViewStep StepHeldView(HeldView& h, const SeenCamera& s) {
    ViewStep step;
    const float nearLevel = s.camPitch < -kLevelBand ? -kLevelBand : s.camPitch > kLevelBand ? kLevelBand : s.camPitch;
    if (!h.held) {
        const bool resume = h.resumes && std::fabs(Wrap(s.heading - h.heading)) < kResumeRadians;
        const double pitch = resume ? h.pitch : s.camPitch;
        h = HeldView{};
        h.held = true;
        h.heading = Wrap(s.heading);
        h.pitch = pitch;
        h.camPitchKept = nearLevel;
    } else {
        h.input = h.input || s.input;
        h.pitching = h.pitching || s.pitching;
        // The game has run a frame once the source or the pitch is no longer what was left.
        if (s.source[0] == h.wrote[0] && s.source[1] == h.wrote[1] && s.camPitch == h.camPitchKept) {
            step.heading = h.heading;
            step.pitch = h.pitch;
            return step;
        }
        if (h.input) h.open = kLookFrames;
        else if (h.open > 0) --h.open;
        if (h.pitching) h.openPitch = kLookFrames;
        else if (h.openPitch > 0) --h.openPitch;
        h.input = h.pitching = false;
        const bool steady = std::hypot(s.target[0] - h.target[0], s.target[1] - h.target[1]) <= kStringJump;
        if (h.open > 0 && steady) {
            // What the string alone leaves the camera looking along.
            const double pulled = std::atan2(s.target[1] - h.wrote[1], s.target[0] - h.wrote[0]);
            const double look = Wrap(s.heading - pulled);
            if (std::fabs(look) >= kStringNoiseRadians) h.heading = Wrap(h.heading + look);
        }
        if (h.openPitch > 0 && steady) {
            const double pitch = h.pitch + (static_cast<double>(s.camPitch) - h.camPitchKept);
            h.pitch = pitch < -kPitchLimit ? -kPitchLimit : pitch > kPitchLimit ? kPitchLimit : pitch;
        } else {
            // The game's own easing of its pitch, which the view does not follow.
            h.camPitchKept = nearLevel;
        }
    }
    step.writeCamPitch = s.camPitch != h.camPitchKept;
    step.camPitch = h.camPitchKept;
    h.target[0] = s.target[0], h.target[1] = s.target[1];
    const double drawn = std::hypot(s.target[0] - s.source[0], s.target[1] - s.source[1]);
    const double length = drawn > kHoldLength ? drawn : kHoldLength;
    step.heading = h.heading;
    step.pitch = h.pitch;
    step.writeSource = true;
    step.source[0] = h.wrote[0] = static_cast<float>(s.target[0] - length * std::cos(h.heading));
    step.source[1] = h.wrote[1] = static_cast<float>(s.target[1] - length * std::sin(h.heading));
    return step;
}

// A follow camera that keeps a heading and a pitch of its own, turns the
// heading behind the character as he walks and moves the pitch as he does:
// San Andreas, where that heading held still by hand left A, D, S and W
// walking along the view (rig run c4). This is one of the two angles, held on
// the view: it is put back after every frame of the game's; while the player
// turns the view with the stick or the mouse, what the game turned it by
// turns the view.
struct HeldAngle {
    bool held = false;
    double angle = 0;  // the view's, as the camera keeps it
    float wrote = 0;   // the angle the view follows, as it was last left or last seen
    int open = 0;      // frames left in which the game's turn is the player's
};

struct AngleStep {
    double angle = 0;  // the view's this frame
    bool write = false;
    float value = 0;
};

// Takes hold of the view at `drawn`, the angle the camera is drawn at.
// `followed` is the angle the view will follow the player's turns in: the one
// the camera keeps once it is known which field that is, the drawn one until
// then.
inline void HoldAngle(HeldAngle& h, float drawn, float followed) {
    h = HeldAngle{};
    h.held = true;
    h.angle = Wrap(drawn);
    h.wrote = followed;
}

namespace held_detail {

// The view's angle after a frame in which the angle it follows went from h.wrote to `value`.
inline void Turn(HeldAngle& h, float value, bool turning) {
    if (turning) h.open = kLookFrames;
    else if (h.open > 0) --h.open;
    if (h.open > 0) h.angle = Wrap(h.angle + Wrap(static_cast<double>(value) - h.wrote));
}

}  // namespace held_detail

// A frame of a held angle. `value` is the angle the camera keeps, as the game
// left it. `turning` while the stick or the mouse turns the view that way
// this frame; the game reads them a frame or two behind, so its turn stays
// the player's for kLookFrames frames from the last such frame. Any other
// turn is the game's own and is put back.
inline AngleStep StepHeldAngle(HeldAngle& h, float value, bool turning) {
    held_detail::Turn(h, value, turning);
    AngleStep step;
    step.angle = h.angle;
    step.value = static_cast<float>(h.angle);
    step.write = step.value != value;
    h.wrote = step.value;
    return step;
}

// The same frame while it is not yet known which field keeps the angle, so
// nothing can be put back: `value` is the angle the camera is drawn at. The
// view keeps its angle through the game's own turns all the same.
inline double FollowHeldAngle(HeldAngle& h, float value, bool turning) {
    held_detail::Turn(h, value, turning);
    h.wrote = value;
    return h.angle;
}

// The floats in `fields` that hold the angle `camHeading`, a turn away or not, as
// offsets into `fields`; of those in `among` when it is given.
inline std::vector<std::int32_t> SameAngle(const std::uint8_t* fields, std::size_t size, float camHeading,
                                           const std::vector<std::int32_t>* among) {
    constexpr double kSame = 0.02;
    std::vector<std::int32_t> out;
    const auto same = [&](std::int32_t at) {
        float v;
        std::memcpy(&v, fields + at, sizeof v);
        return std::isfinite(v) && std::fabs(v) < 8 && std::fabs(Wrap(static_cast<double>(v) - camHeading)) < kSame;
    };
    if (among) {
        for (const std::int32_t at : *among)
            if (same(at)) out.push_back(at);
    } else {
        for (std::size_t at = 0; at + sizeof(float) <= size; at += sizeof(float))
            if (same(static_cast<std::int32_t>(at))) out.push_back(static_cast<std::int32_t>(at));
    }
    return out;
}

// Which float in a turning camera's fields is the heading it turns, or the
// pitch it keeps: the game's code found here does not name them. It is the
// one that holds the angle the camera is drawn at, at kLooks angles each at
// least kApart from the one before, looked for among fewer fields each time.
class AngleField {
public:
    static constexpr double kApart = 0.05;
    static constexpr int kLooks = 3;
    // Looks that left no field, or more than one, before the field counts as missing.
    static constexpr int kPatience = 8;

    // One frame of the game's own camera: the fields and the angle it is
    // drawn at. The field's offset once it is found.
    std::optional<std::int32_t> Look(const std::uint8_t* fields, std::size_t size, float drawn) {
        if (found_) return found_;
        if (looks_ > 0 && std::fabs(Wrap(static_cast<double>(drawn) - last_)) < kApart) return std::nullopt;
        left_ = SameAngle(fields, size, drawn, looks_ > 0 ? &left_ : nullptr);
        last_ = drawn;
        if (left_.empty()) {
            looks_ = 0;
            ++spent_;
            return std::nullopt;
        }
        if (++looks_ >= kLooks) {
            if (left_.size() == 1) found_ = left_[0];
            else ++spent_;
        }
        return found_;
    }

    // The field is still not told from the others after kPatience looks that should have. The search goes
    // on: near a wall the game draws its camera at other angles than the ones it keeps, and no field holds
    // those.
    bool Missing() const { return !found_ && spent_ >= kPatience; }

    // The fields looked at are another camera's now: what is not yet found starts again.
    void Forget() {
        if (found_) return;
        left_.clear();
        looks_ = 0;
    }

private:
    std::vector<std::int32_t> left_;
    std::optional<std::int32_t> found_;
    float last_ = 0;
    int looks_ = 0;
    int spent_ = 0;
};

}  // namespace uht::gta_trilogy
