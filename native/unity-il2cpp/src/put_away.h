// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <vector>

#include "gates.h"
#include "once_log.h"
#include "profile.h"
#include "runtime.h"
#include "stereo_engine.h"
#include "switched_off.h"
#include "unity_engine.h"

// [[put_away]]: what the player does not hold now, which a game keeps just outside its own
// picture and a turned head or a headset's wider one would show. The renderers under it are not
// drawn while its gate holds.
namespace uht::unity {

class PutAway {
public:
    // Throws when this build has no way to keep a renderer from being drawn.
    PutAway(Runtime& rt, Engine& engine, Gates& gates, const std::vector<profile::PutAway>& sections, const Runtime::Roots& roots);

    // Every frame. `applying`: the head moves the view, so what is outside the game's own picture can be seen.
    void Frame(bool applying, const GateView& view);

private:
    struct Item {
        const profile::PutAway* section;
        SwitchedOff<il::Object*, GcHold> hidden;
        unsigned long long nextLook = 0;
    };

    void Hide(Item& item);

    Runtime& rt_;
    Engine& engine_;
    Gates& gates_;
    const Runtime::Roots& roots_;
    OnceLog once_;
    il::Class* renderer_;
    EngineMember off_, offSet_;
    std::vector<Item> items_;
};

}  // namespace uht::unity
