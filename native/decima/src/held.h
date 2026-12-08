// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <string>

#include "discover.h"

// Why the pose is held off for the camera on top of the player's camera stack,
// or "" when it applies. With no game in it, so the tests can hold it to the rules.
namespace uht::decima::held {

struct Camera {
    // The camera's class record, 0 when its vtable's first slot names none,
    // and that class's name for the log.
    std::uint32_t cls = 0;
    std::string name;
    // Whether one of its components is a third-person player camera, and the
    // classes of its components for the log.
    bool thirdPerson = false;
    std::string components;
    // Whether the player's camera mode has photo mode open.
    bool photo = false;
};

inline std::string For(const found::Classes& c, const Camera& camera, bool playerDead) {
    if (playerDead) return "the player's character is dead";
    if (camera.cls == c.sequenceCamera) return "a cutscene's camera is drawn (SequenceCameraEntity)";
    if (camera.cls == c.deathCamera) return "the death camera is drawn (DeathCameraEntity)";
    if (camera.cls == c.flyoverCamera) return "a flyover camera is drawn (FlyoverCameraEntity)";
    if (camera.cls != c.cameraEntity)
        return "the camera drawn is a " + (camera.name.empty() ? std::string("class the backend does not name") : camera.name) +
               ", not the player's CameraEntity";
    if (!camera.thirdPerson)
        return "the camera drawn has no DSThirdPersonPlayerCameraComponent or ThirdPersonPlayerCameraComponent, so it is not taken for the "
               "player's third-person camera (its components: " +
               (camera.components.empty() ? std::string("none") : camera.components) + ")";
    if (camera.photo) return "photo mode is open";
    return {};
}

}  // namespace uht::decima::held
