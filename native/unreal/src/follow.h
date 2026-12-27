// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>
#include <cstdint>
#include <unordered_map>

#include <cameraunlock/unreal/ue_math.h>

#include "discovery.h"
#include <cameraunlock/unreal/ue_call.h>
#include <cameraunlock/unreal/ue_reflection.h>

// Scene components that turn and move with the head: a headlamp, a torch, a
// worn helmet. Each tracked frame the component is carried rigidly by the
// head's turn about the eye, plus the lean, with the turn scaled by a
// multiplier. Once the frame is drawn the game's own relative place is put back
// wherever the component still holds what was written, so game code that reads
// it before the next view (FNAF Security Breach's flashlight) finds it where
// the game put it, the carry never compounds, and a game that moves the
// component itself is left to.
// After deep-rock-galactic-headtracking src/headlamp.cpp:57-167,
// voices-of-the-void-headtracking src/flashlight.cpp:168-243 and
// routine-headtracking src/helmet.cpp:166-230.
//
// A component the game lays out for its own FOV (Subnautica 2's dive mask:
// UWEScubaMaskComponent places its five rim meshes from the camera manager's
// FOV and the viewport's aspect) is stretched across the view by
// tan(drawn / 2) / tan(game / 2) when the view is drawn at another FOV
// (GameFov), so it frames the drawn view as it framed the game's. The stretch is
// the component's own scale on its Y and Z, so it needs the component laid along
// the view (X forward) from the eye, as a rig on the camera is; it then holds for
// its children's origins and for children turned only about the view's axis.
namespace uht::follow {

namespace cu = ::cameraunlock::unreal;

// tan(drawn / 2) / tan(game / 2): how much wider the drawn view is than the one
// the game laid things out for, on the same axis. 1 for an FOV out of range.
inline double FovStretch(double gameDeg, double drawnDeg) {
    constexpr double kHalfRad = 3.14159265358979323846 / 360.0;
    if (!(gameDeg > 1 && gameDeg < 179 && drawnDeg > 1 && drawnDeg < 179)) return 1;
    return std::tan(drawnDeg * kHalfRad) / std::tan(gameDeg * kHalfRad);
}

// Where a thing at `at` goes when it is made `by` times as large and as far off from `eye`: it covers the same of the
// view from there, and is only nearer to its real size for two eyes.
inline cu::FVector Grown(const cu::FVector& eye, const cu::FVector& at, double by) {
    return {eye.X + (at.X - eye.X) * by, eye.Y + (at.Y - eye.Y) * by, eye.Z + (at.Z - eye.Z) * by};
}

class Carrier {
public:
    // Throws when the build lacks a SceneComponent function or field it needs.
    Carrier(const ue::Discovery& discovery, const cu::Reflection& refl);

    // Game thread. `clean` is the view before the head pose, `drawn` after;
    // when they are the same and `stretch` is 1 the component is only given its
    // own transform back. `stretch` (FovStretch) scales the component across
    // the view.
    void Apply(std::uintptr_t component, double multiplier, const cameraunlock::unreal::FVector& cleanEye,
               const cameraunlock::unreal::FRotator& clean, const cameraunlock::unreal::FVector& drawnEye,
               const cameraunlock::unreal::FRotator& drawn, double stretch);

    // Game thread: `component` is drawn `by` times its size and as many times as far from the eye (Grown).
    void Grow(std::uintptr_t component, const cameraunlock::unreal::FVector& eye, double by);

    // Game thread, once the frame is drawn: `component` gets the game's own
    // place back where it still holds what the carry wrote. Its stretch stays
    // until the next Apply, and what Grow made of its size goes at once. True when it was put back.
    bool PutBack(std::uintptr_t component);

    // Game thread. A component a [[follow]] path no longer reads is forgotten;
    // one that is `live` and still where the carry left it gets its own
    // transform back first.
    void LetGo(std::uintptr_t component, bool live);

private:
    struct Relative {
        cameraunlock::unreal::FVector location{};
        cameraunlock::unreal::FRotator rotation{};
        cameraunlock::unreal::FVector scale{1, 1, 1};
    };
    struct Carried {
        Relative own;      // the game's, before the carry
        Relative written;  // what the carry left there
        bool back = false; // its own place was put back once the frame was drawn
        bool grown = false;
    };

    Relative ReadRelative(std::uintptr_t component) const;
    void SetScale(std::uintptr_t component, const cameraunlock::unreal::FVector& scale) const;
    void PlaceOwn(std::uintptr_t component, const Relative& own) const;

    const ue::Discovery& d_;
    cu::ScriptFunction getLocation_;
    cu::ScriptFunction getRotation_;
    cu::ScriptFunction setWorld_;
    cu::ScriptFunction setRelative_;
    cu::ScriptFunction setScale_;
    std::int32_t relativeLocation_ = 0;
    std::int32_t relativeRotation_ = 0;
    std::int32_t relativeScale_ = 0;
    std::unordered_map<std::uintptr_t, bool> misaligned_;  // a framed component not laid along the view, said once
    std::size_t real_ = 4;
    std::unordered_map<std::uintptr_t, Carried> carried_;
};

}  // namespace uht::follow
