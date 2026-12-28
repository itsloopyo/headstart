// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <utility>

#include "basis.h"
#include "discovery.h"
#include "eyes_discovery.h"

// 3D in SnowRunner: the function that draws the world is called twice in a frame, with the camera where each eye is. The
// game has moved the world on by then, and the next frame's update waits for the second call. The HUD is drawn once, over
// nothing. Nothing of the game is hooked until the player has 3D on.
namespace uht::saber::combine::eyes {

// Where a player inside the game has their head by the headset's last pose, for a camera that the game set to `clean`.
// Nothing while the game is not drawn for a headset. Any thread.
std::optional<basis::Basis> HeadFrom(const basis::Basis& clean);

// The lens such a camera is to have: how much it sees upwards, in radians, and its shape. Nothing in the same cases. Any
// thread.
struct Wide {
    float vertical = 0, aspect = 0;
};
std::optional<Wide> LensOfBoth();

// The lens the game's camera has of its own, while it is given a headset's.
class OwnLens {
public:
    // The shape the game means, when it `given` one, or none for the one its camera has, which is `has` now.
    float Shape(float given, float has) const { return given > 0 ? given : own_ ? own_->aspect : has; }
    void Keep(const Wide& own) { own_ = own; }
    // The lens that the camera has now is the game's, unless one is kept.
    void KeepFirst(const Wide& now) {
        if (!own_ && now.vertical > 0 && now.aspect > 0) own_ = now;
    }
    // The game gave its camera another shape and nothing else.
    void Reshape(float aspect) {
        if (own_) own_->aspect = aspect;
    }
    // What the camera is to have again, once.
    std::optional<Wide> Take() { return std::exchange(own_, std::nullopt); }

private:
    std::optional<Wide> own_;
};

// What was found of the game. Without the parts that may be missing, 3D and VR go on.
struct Code {
    EyesCode scene;
    std::optional<EffectsCode> effects;
    std::optional<SizeCode> size;
    unsigned hudCamera = 0;
};

// Once per process.
void Install(const Discovery& camera, const Code& code, std::uintptr_t moduleBase, const std::wstring& settingsFile);

}  // namespace uht::saber::combine::eyes
