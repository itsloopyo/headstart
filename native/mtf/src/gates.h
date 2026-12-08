// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "action.h"
#include "dti.h"
#include "image.h"
#include "profile.h"
#include "state.h"
#include "status_find.h"

// The profile's [[gate]]s and [ads] aiming paths, resolved against the
// game's registry and read each frame.
namespace uht::mtf::view {

class Gates {
public:
    // Resolves every gate and aiming path, and has the [reticle] watch its
    // sprites for an aiming path on the crosshair. Throws naming a path the
    // game does not hold or a gate the backend has no reader for.
    Gates(const image::Image& img, const dti::Registry& reg, const profile::Profile& profile, state::Singletons& singletons);

    // Why the pose is held this frame, or empty. `camera` is the camera the
    // viewport draws from (0 for none), which the root "camera" names, and
    // `player` the player it belongs to (0 for none), which the root "player"
    // names.
    std::string HeldBy(std::uintptr_t camera, std::uintptr_t player) const;

    // Whether a path reads the root "player".
    bool ReadsPlayer() const { return readsPlayer_; }

    // Whether the profile says when the sights are up.
    bool ReadsAim() const { return !aiming_.empty() || aimingOnCrosshair_; }

    // Whether the sights are up this frame: any [ads] aiming path truthy, an
    // unreadable one counting as not. `player` as HeldBy's.
    bool Aiming(std::uintptr_t player) const;

private:
    using Gate = uht::profile::BasicGate<profile::Path>;

    // A profile path resolved: a field of a system's object; or for a class
    // gate, a class named alone (its object, with no field) or the root
    // "camera", the camera the viewport draws from; or the action the
    // player plays now ("player.action(<class>)"), which reads 1 while it is
    // of that class or one under it, and is the object a class gate looks at;
    // or a bit of the player's status ("player.status(...)", status_find.h),
    // which reads 1 while it is set.
    struct LivePath {
        bool camera = false;
        state::Getter getter;
        std::shared_ptr<action::Playing> action;
        std::optional<status::Flag> status;
    };
    struct LiveGate {
        Gate gate;
        LivePath path;
        std::vector<LivePath> unless, unlessAny;
    };

    LivePath Resolve(const image::Image& img, const dti::Registry& reg, const profile::Path& p, bool classRoot);
    std::optional<double> Value(const LivePath& p, std::uintptr_t camera, std::uintptr_t player) const;
    bool Truthy(const LivePath& p, std::uintptr_t camera, std::uintptr_t player) const;
    // Whether `own`, or a class above it, is named in `names`.
    bool InChain(const dti::Class& own, const std::vector<std::string>& names) const;

    const dti::Registry* reg_;
    // The [first_person] follow class, the root "player"; empty for none.
    std::string playerClass_;
    state::Singletons* singletons_;
    std::vector<LiveGate> gates_;
    std::vector<LivePath> aiming_;
    // Whether the crosshair's own sprites are one of the aiming paths.
    bool aimingOnCrosshair_ = false;
    bool readsPlayer_ = false;
    // The player's action controllers, read once a path needs them, and one
    // reader for each class a path names.
    std::unique_ptr<action::Controllers> controllers_;
    std::map<std::uintptr_t, std::shared_ptr<action::Playing>> playing_;
};

}  // namespace uht::mtf::view
