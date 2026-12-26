// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>

#include <cameraunlock/unreal/ue_call.h>
#include <cameraunlock/unreal/ue_reflection.h>

#include "discovery.h"

namespace uht::eyes {

// Has Unreal 4.13 and later draw one render target into the right half of another twice as wide, by the canvas it has for script.
class EyeCopy {
public:
    // Throws where the build has none of what it needs. `rendering` is KismetRenderingLibrary's default object.
    EyeCopy(const ue::Discovery& discovery, const cameraunlock::unreal::Reflection& refl, std::uintptr_t rendering);

    // Game thread: a new `into`, whose colours are to come through as they are.
    void Made(std::uintptr_t into) const;
    // Game thread: `right`, `width` x `height`, goes into `into` after all that the renderer was handed before. `world`
    // is an object with a world. False where the engine gives no canvas to draw on.
    bool Copy(std::uintptr_t world, std::uintptr_t right, std::uintptr_t into, int width, int height) const;

private:
    using Vector2 = std::array<double, 2>;
    void Put(cameraunlock::unreal::ScriptFunction::Frame& frame, const char* name, const Vector2& v) const;

    cameraunlock::unreal::ScriptFunction begin_, draw_, end_;
    std::uintptr_t rendering_;
    std::size_t context_;
    std::int32_t gammaAt_;
    std::size_t realSize_;  // of a number in a vector: a float in Unreal 4 and a double in 5
};

}  // namespace uht::eyes
