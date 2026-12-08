// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <optional>

#include <cameraunlock/re_engine/scene.h>

#include "gate.h"
#include "profile.h"
#include "rt/rt.h"

// The player: the profile's component on the player root, found in the scene by
// type. Loading a save tears the player down and builds a new one, so it is
// looked for again every so often even while one is held.
namespace uht::re {

class Player {
public:
    // Throws when the type database has no such type.
    Player(const profile::Player& player, rt::Scene& scene);

    // The component, or null while there is no player. Game thread.
    void* Component(void* ctx);
    // The player root's transform, or null. Game thread.
    void* Root(void* ctx);
    // The player root's GameObject, or null. Game thread.
    void* Object(void* ctx);

    const rt::Type& Type() const { return *type_; }
    rt::Scene& Scene() const { return *scene_; }

private:
    rt::Scene* scene_;
    const rt::Type* type_ = nullptr;
    void* component_ = nullptr;
    int framesToSearch_ = 0;
    // The profile's chain to the player's GameObject, where it names one.
    std::optional<Gate> object_;
    bool saidObject_ = false;
};

}  // namespace uht::re
