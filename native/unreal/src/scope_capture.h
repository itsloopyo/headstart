// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include <cameraunlock/unreal/ue_call.h>
#include <cameraunlock/unreal/ue_math.h>
#include <cameraunlock/unreal/ue_reflection.h>

#include "body_copy_flag.h"
#include "discovery.h"
#include "view_settings.h"

namespace uht::eyes {

// `pawn` and the actors whose components hang under its root, or under one another. What it only owns, as a shot on its way or a
// turret it put down, stays in sight. A component made by script can have another component or the world for its outer, so the
// actor is the first of its outers that is one: the engine takes an object that is none for one, and reads past its end.
std::vector<std::uintptr_t> HeldBy(std::uintptr_t pawn, std::uintptr_t root, const std::function<std::vector<std::uintptr_t>(std::uintptr_t)>& attachedTo,
                                   const std::function<std::uintptr_t(std::uintptr_t)>& outerOf, const std::function<bool(std::uintptr_t)>& isActor);

// The player's own view is drawn at the engine's DisplayGamma, which a game's gamma slider sets, and a render target at its own.
void FollowGamma(std::uintptr_t engine, std::int32_t displayGamma, std::uintptr_t target, std::int32_t targetGamma);

// Has Unreal 4 and 5 draw what a player who stands inside the game sees in a scope (vr_glass.h), by a SceneCapture2D of our own:
// one more view, drawn into a render target as the engine draws a monitor in the world. It is drawn when Draw is called and at no
// other time. Game thread only.
class ScopeCapture {
public:
    // Throws when the build has none of what it needs.
    ScopeCapture(const ue::Discovery& discovery, const cameraunlock::unreal::Reflection& refl);

    // Whether the capture is in the world and draws into the render target Into was given last. Both go with their level.
    bool Stands() const;
    // Puts one into `pawn`'s world, which draws into `target`, a TextureRenderTarget2D, and keeps that from the engine's
    // garbage collection. False when the engine makes none, as while a level goes. `engine` is the game's UEngine.
    bool Make(std::uintptr_t pawn, std::uintptr_t target, std::uintptr_t engine);

    // Takes the capture out of the world.
    void LetGo();

    // Draws from `from` along `facing`, `fovDeg` wide and high, without `pawn` and what it owns. `first` is whether the last
    // call was not in the frame before, as when a scope is raised. It is exposed and coloured as `look` is.
    void Draw(std::uintptr_t pawn, const cameraunlock::unreal::FVector& from, const cameraunlock::unreal::FRotator& facing, float fovDeg, bool first,
              const PlayersLook& look);

private:
    struct Ref {
        std::uintptr_t object = 0;
        std::int32_t index = -1;
    };
    Ref RefTo(std::uintptr_t object) const;
    bool Live(const Ref& r) const;
    void Place(cameraunlock::unreal::ScriptFunction::Frame& frame, const char* name, double a, double b, double c) const;
    void Hide(std::uintptr_t actor);
    void HideHeld(std::uintptr_t pawn);
    std::vector<std::uintptr_t> AttachedTo(std::uintptr_t component) const;
    void Call(std::uintptr_t object, std::uintptr_t function);

    const ue::Discovery& d_;
    const cameraunlock::unreal::Reflection& refl_;
    cameraunlock::unreal::ScriptFunction beginSpawn_, finishSpawn_, move_, hide_;
    std::uintptr_t capture_ = 0, unhide_ = 0, destroy_ = 0;  // functions that take nothing
    std::size_t transform_;
    bool alsoChildActors_ = false;  // hide_ takes bIncludeFromChildActors
    std::uintptr_t statics_ = 0, class_ = 0, actorClass_ = 0, engineClass_ = 0, engine_ = 0;
    std::int32_t component_ = 0, target_ = 0, fov_ = 0, source_ = 0, gamma_ = 0, engineGamma_ = 0, settings_ = 0, weight_ = 0;
    std::int32_t root_ = 0, attached_ = 0;
    std::uint8_t finalColour_ = 0;
    first_person::Flag everyFrame_, onMovement_, persists_;
    std::optional<first_person::Flag> cut_;

    std::optional<ViewSettings> look_;
    bool saidLook_ = false;

    Ref actor_, capturing_, into_;
    int fresh_ = 0;  // frames that still begin anew
};

}  // namespace uht::eyes
