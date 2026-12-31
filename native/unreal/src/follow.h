// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cmath>
#include <cstdint>
#include <unordered_map>
#include <vector>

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

// A SceneComponent's place beside its parent.
struct Relative {
    cameraunlock::unreal::FVector location{};
    cameraunlock::unreal::FRotator rotation{};
    cameraunlock::unreal::FVector scale{1, 1, 1};
};

inline bool Same(const cu::FVector& a, const cu::FVector& b) { return a.X == b.X && a.Y == b.Y && a.Z == b.Z; }
inline bool Same(const cu::FRotator& a, const cu::FRotator& b) {
    return a.Pitch == b.Pitch && a.Yaw == b.Yaw && a.Roll == b.Roll;
}

// The game's own place for a component that is put back on its parent every
// frame. The engine works the place out again from the world's coordinates each
// time, rounded to 0.03 cm far from a UE4 map's origin, so the place read back
// is never written again: it would wander off.
class Seat {
public:
    // The place to write, given what the component holds now.
    const Relative& Own(std::uintptr_t component, const Relative& now) {
        if (component != component_ || !Same(now.location, written_.location) || !Same(now.rotation, written_.rotation)) own_ = now;
        component_ = component;
        return own_;
    }
    // What the component held after the write.
    void Wrote(const Relative& now) { written_ = now; }

private:
    std::uintptr_t component_ = 0;
    Relative own_, written_;
};

// What the TArray of attached components at `array` holds.
inline std::vector<std::uintptr_t> Attached(const cameraunlock::memory::Memory& mem, std::uintptr_t array) {
    const std::uintptr_t data = mem.Ptr(array);
    const auto count = mem.Or0<std::int32_t>(array + sizeof(std::uintptr_t));
    std::vector<std::uintptr_t> children;
    for (std::int32_t i = 0; data && i < count; ++i) children.push_back(mem.Ptr(data + static_cast<std::uintptr_t>(i) * sizeof(std::uintptr_t)));
    return children;
}

// Reads and writes components' places through the engine's own functions.
class Places {
protected:
    // Throws when the build lacks a SceneComponent function or field it needs.
    Places(const ue::Discovery& discovery, const cu::Reflection& refl);

    Relative ReadRelative(std::uintptr_t component) const;
    // The fields for its location and rotation alone: it is not moved until the engine works its place out again.
    void WriteRelative(std::uintptr_t component, const Relative& at) const;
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
    std::size_t real_ = 4;
};

// Puts components attached to a bone back on it once the bone has been moved.
class Reseater : Places {
public:
    // Throws when the build lacks a SceneComponent function or field it needs.
    Reseater(const ue::Discovery& discovery, const cu::Reflection& refl) : Places(discovery, refl) {}

    // Game thread, once a frame. `which` numbers the component among all that
    // are put back, each player's apart.
    void Reseat(std::size_t which, std::uintptr_t component);

private:
    std::vector<Seat> seats_;
};

class Carrier : Places {
public:
    // Throws when the build lacks a SceneComponent function or field it needs.
    Carrier(const ue::Discovery& discovery, const cu::Reflection& refl) : Places(discovery, refl) {}

    // Game thread. `clean` is the view before the head pose, `drawn` after;
    // when they are the same and `stretch` is 1 the component is only given its
    // own transform back. `stretch` (FovStretch) scales the component across
    // the view.
    void Apply(std::uintptr_t component, double multiplier, const cameraunlock::unreal::FVector& cleanEye,
               const cameraunlock::unreal::FRotator& clean, const cameraunlock::unreal::FVector& drawnEye,
               const cameraunlock::unreal::FRotator& drawn, double stretch);

    // Game thread, once the frame is drawn: `component` gets the game's own
    // place back where it still holds what the carry wrote. Its stretch stays
    // until the next Apply. True when it was put back.
    bool PutBack(std::uintptr_t component);

    // Game thread. A component a [[follow]] path no longer reads is forgotten;
    // one that is `live` and still where the carry left it gets its own
    // transform back first.
    void LetGo(std::uintptr_t component, bool live);

private:
    struct Carried {
        Relative own;      // the game's, before the carry
        Relative written;  // what the carry left there
        bool back = false; // its own place was put back once the frame was drawn
    };

    std::unordered_map<std::uintptr_t, bool> misaligned_;  // a framed component not laid along the view, said once
    std::unordered_map<std::uintptr_t, Carried> carried_;
};

}  // namespace uht::follow
