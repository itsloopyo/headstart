// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <cstdint>
#include <cstring>

#include "discovery.h"
#include <cameraunlock/unreal/ue_reflection.h>

// The canvas of a HUD whose Blueprint draws on it, while the player stands inside the game. The engine makes it as large as
// the player's view, which is then the headset's size, but what is drawn on it goes to the window's own picture, the HUD's
// panel: the middle of the canvas was off the panel with a large eye, and beside its middle with a small one.
namespace uht::hud_canvas {

namespace cu = ::cameraunlock::unreal;

using Size = std::array<std::int32_t, 2>;

// Where UCanvas keeps its size, and the HUD's draw event its two arguments, which are the same.
struct Fields {
    std::int32_t sizeX = 0, sizeY = 0;  // int32
    std::int32_t clipX = 0, clipY = 0;  // float
    std::int32_t askedX = 0, askedY = 0;  // int32, in the event's parameters
};

// Makes a canvas that has an eye's size as large as the window. One of any other size is the game's own business.
inline bool Fit(std::uint8_t* canvas, std::uint8_t* params, const Fields& f, const Size& eye, const Size& window) {
    Size now{};
    std::memcpy(&now[0], canvas + f.sizeX, 4);
    std::memcpy(&now[1], canvas + f.sizeY, 4);
    if (now != eye || eye == window || window[0] <= 0 || window[1] <= 0) return false;
    const std::array<float, 2> clip{static_cast<float>(window[0]), static_cast<float>(window[1])};
    std::memcpy(canvas + f.sizeX, &window[0], 4);
    std::memcpy(canvas + f.sizeY, &window[1], 4);
    std::memcpy(canvas + f.clipX, &clip[0], 4);
    std::memcpy(canvas + f.clipY, &clip[1], 4);
    std::memcpy(params + f.askedX, &window[0], 4);
    std::memcpy(params + f.askedY, &window[1], 4);
    return true;
}

class HudCanvas {
public:
    // `discovery` and `refl` must outlive the game. Throws when the build has not what it needs. One for the process.
    HudCanvas(const ue::Discovery& discovery, const cu::Reflection& refl);
    HudCanvas(const HudCanvas&) = delete;
    HudCanvas& operator=(const HudCanvas&) = delete;

    // Game thread, inside a frame that the player stands inside, before the HUD draws: `controller`'s HUD is given a canvas
    // of the window's size until Done.
    void Follow(std::uintptr_t controller, const Size& eye, const Size& window);
    // Game thread, once that frame's Draw is over.
    void Done();

private:
    std::uintptr_t DrawEventOf(std::uintptr_t cls);

    const ue::Discovery& d_;
    const cu::Reflection& refl_;
    std::int32_t myHud_ = 0;
    std::uintptr_t engines_ = 0;  // the event as AHUD declares it, which draws nothing
    // The HUD that was last looked at, by its class too: one of the next map's may have the address and the index of this.
    struct Hud {
        std::uintptr_t object = 0, cls = 0;
        std::int32_t index = -1, classIndex = -1;
        bool operator==(const Hud&) const = default;
    };
    Hud hud_;
    std::uintptr_t event_ = 0;
};

}  // namespace uht::hud_canvas
