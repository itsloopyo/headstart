// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

#include <cameraunlock/re_engine/scene.h>

#include "held_values.h"
#include "rt/rt.h"

namespace uht::re {

// What a game draws over its picture for a screen, and is wrong or sickening in a headset: motion blur, depth of field,
// lens flares, colour fringes, film grain and lens distortion. They are switches of the renderer's via.render.RenderConfig,
// off while the player is inside the game. The game thread only.
class HeadsetEffects {
public:
    void Off(void* ctx);
    void Back(void* ctx);

private:
    using Static = void* (*)(void* ctx);
    using Asker = bool (*)(void* ctx, void* self);
    using Switch = void (*)(void* ctx, void* self, bool on);
    using IntAsker = std::int32_t (*)(void* ctx, void* self);
    using IntSwitch = void (*)(void* ctx, void* self, std::int32_t value);
    static constexpr int kSwitches = 5, kLens = kSwitches;

    // Those the game's version of the engine has, and it says which it lacks.
    void Find();

    const rt::Type* type_ = nullptr;
    Static config_ = nullptr;
    Asker is_[kSwitches]{};
    Switch set_[kSwitches]{};
    IntAsker lens_ = nullptr;
    IntSwitch setLens_ = nullptr;
    std::int32_t lensOff_ = 0;
    bool looked_ = false, said_ = false;
    HeldValues held_;
};

}  // namespace uht::re
