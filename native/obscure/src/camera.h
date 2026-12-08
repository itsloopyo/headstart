// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>

#include "zoe.h"

// A CZoeCamera in the game's memory, by the members discovery found
// (found::Camera), and the builds and display pushes that turn its fields
// into what is drawn. The core must have been found.
namespace uht::obscure::camera {

// The fields a drawing changes: the field of view, the near plane, the eye
// and the axes (eye, right, up, forward).
struct Fields {
    float fovX = 0, fovY = 0, nearPlane = 0;
    float axes[4][3]{};
};

float& Field(std::uintptr_t camera, std::uintptr_t offset);

CameraAxes Read(std::uintptr_t camera);
void Write(std::uintptr_t camera, const CameraAxes& c);
// The eye and axes as the game's floats, to put back exactly.
void TakeAxes(std::uintptr_t camera, float (&out)[4][3]);
void PutAxes(std::uintptr_t camera, const float (&in)[4][3]);
Fields Take(std::uintptr_t camera);
void Put(std::uintptr_t camera, const Fields& f);

// One of the camera's builds (found::Core's buildView, buildProjection, buildPlanes).
void Build(std::uintptr_t camera, std::uintptr_t build);
// The projection, view and frustum from the camera's fields, as the game's own Update builds them.
void Rebuild(std::uintptr_t camera);
// The display `render` draws on given `camera` through its vtable `slot`
// (found::Core's displaySetView or displaySetProjection).
void Push(std::uintptr_t render, std::uintptr_t camera, std::uintptr_t slot);

// The CGame's level world; the game must exist.
std::uintptr_t LevelWorld();

}  // namespace uht::obscure::camera
