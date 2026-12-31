// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <vector>

#include <cameraunlock/re_engine/scene.h>

#include "gate.h"
#include "player.h"
#include "profile.h"
#include "re_frame.h"
#include "rt/rt.h"
#include "shot_hold.h"
#include "view_types.h"

// [reticle.fire]: the line the equipped gun will fire along this frame, read
// off the gun, so the reticle is placed on what that line meets rather than on
// what the game's camera looks at. The two part wherever the game fires from
// somewhere other than its camera: Resident Evil 2 in first person, with the
// game's camera put at the eye, fires from beside the eye (re2.toml), and
// Resident Evil 4's shots land right of a reticle cast from the eye (re4.toml).
namespace uht::re {

// The hold on the player's shot that HookCameraShots puts on.
ShotHold& HeldShot();

class FireLine {
public:
    // Finds each getter to the gun and the gun's fire matrix getter or
    // transform method. `player` is used for `from`, and may be null for a
    // profile whose `weapon` chain starts at a singleton. Throws naming what
    // the type database does not have.
    FireLine(const profile::Fire& fire, Player* player, rt::Scene& scene);

    struct Line {
        // Where the shot leaves from, in the shared frame (cm).
        Vec3 origin;
        // The way it goes, as a view rotation in the shared frame.
        Rot direction;
    };
    // The equipped gun's fire line this frame, read before the head pose is
    // written into the camera, whose world matrix is `camera`; nothing while
    // no gun is equipped (a knife, an empty hand, no player), a call faulted,
    // or the line turns more than kMostOffCameraDeg from where the camera
    // looks: no shot aimed through the camera does, so the line is not the
    // aim (a lowered gun, or the profile's forward wrong). Game thread.
    std::optional<Line> Read(void* ctx, const Mat4& camera);

    // [reticle.fire] camera_shot: hooks the gun's fire matrix method so that,
    // while HoldToView says so, the player's shot along the camera starts on the
    // view's line. The game starts it 0.35 m beside its own camera once that camera is
    // at the eye, so from the eye the mark lay on an enemy and the shot went
    // past. Throws naming what the game does not have, with nothing hooked.
    void HookCameraShots(const profile::Fire& fire);
    // Told each frame, after Read: whether the view is drawn from the game's
    // camera at the eye, and that camera, before the head pose. Game thread.
    void HoldToView(bool held, const Mat4& camera);

#ifdef UHT_DEV_INPUT
    // Dev build: once a second while a gun is equipped, and on every frame its
    // rounds go down, logs the game's camera, the fire matrix, the gun's fire
    // type, whether it may fire from the muzzle, its fire target and its
    // muzzle, and `reticle`, the point the reticle is on (none: the horizon).
    void Probe(void* ctx, const Mat4& camera, const std::optional<Vec3>& reticle);
#endif

private:
    static constexpr double kMostOffCameraDeg = 45.0;
    using Getter = void* (*)(void* ctx, void* self);
    using MatrixGetter = void* (*)(void* out, void* ctx, void* self);
    using TransformGetter = void (*)(void* ctx, void* self, std::uintptr_t arg, float* position, EngineQuat* rotation);
    // The equipped weapon this frame, or null; false when a step on the way
    // did not read as the type it is asked of.
    bool Weapon(void* ctx, void*& weapon) const;
    // The line's matrix: rows 0 to 2 the basis, row 3 the start in metres.
    // False when the transform method left its start or turn unwritten.
    bool ReadMatrix(void* ctx, void* gun, Mat4& m) const;
    Player* player_;
    std::optional<Gate> weapon_;
    std::vector<Getter> chain_;
    // The type each getter in chain_ is asked of.
    std::vector<const rt::Type*> chainTypes_;
    const rt::Type* gun_ = nullptr;
    MatrixGetter matrix_ = nullptr;
    TransformGetter transform_ = nullptr;
    std::uintptr_t transformArg_ = 0;
    float sign_ = 1.f;
    bool saidFault_ = false;
    bool saidOff_ = false;
    bool saidUnwritten_ = false;
    bool saidHeld_ = false;
#ifdef UHT_DEV_INPUT
    void* lastGun_ = nullptr;
    Mat4 lastMatrix_{};
    int lastRounds_ = -1;
    unsigned long long lastProbe_ = 0;
#endif
};

}  // namespace uht::re
