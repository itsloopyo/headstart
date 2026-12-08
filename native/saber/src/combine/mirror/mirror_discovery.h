// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

#include "x64/image.h"

namespace uht::saber::combine::mirror {

using x64::ImageView;

// Where d3dx9_43.dll's exports the engine imports are loaded. Each is found in
// the image's import table by this value.
struct D3dxImports {
    std::uintptr_t plane_normalize;
    std::uintptr_t matrix_inverse;
    std::uintptr_t vec3_transform;
};

// The camera's frustum fields: the vertical angle, width over height and the
// clip distances. The frustum bounds function is the one that reads all four.
struct CameraFields {
    std::uint32_t fov;
    std::uint32_t aspect;
    std::uint32_t near_clip;
    std::uint32_t far_clip;
};

// Everything the mirror renderer hooks or calls, as RVAs.
struct MirrorAddresses {
    // The scene render: draws the world, tonemaps it, then the HUD.
    std::uint32_t scene_render;
    // The module-static slot holding the IDirect3DDevice9.
    std::uint32_t device_slot;
    // The return address of the scene render's SetRenderTarget(0, ...) after
    // which the HUD is drawn.
    std::uint32_t hud_target_return;
    // Builds six frustum planes from a view * projection.
    std::uint32_t frustum_planes;
    // Tests a box against those planes.
    std::uint32_t frustum_test;
    // The world box around a camera's view volume.
    std::uint32_t frustum_bounds;
    // The return address of the terrain walker's call into the frustum test.
    std::uint32_t terrain_test_return;
};

// Finds the mirror renderer's addresses in `image`. The scene render is the
// function that names "PrintGUIBlur"; the HUD's SetRenderTarget is its last
// before that name, and the device slot is what its SetRenderTarget calls load
// the device from. The plane builder is the scene render's callee that
// normalises planes through D3DX, and the test is the callee it next hands the
// same planes to. The bounds function reads all four frustum fields and inverts
// a matrix and transforms points through D3DX; its one caller reaches the
// terrain's call into the test within two calls. Every step must find exactly
// one answer. On false, `reason` says which did not, and `out` is untouched.
bool DiscoverMirrorAddresses(ImageView image, const D3dxImports& imports, const CameraFields& fields,
                             MirrorAddresses& out, std::string& reason);

}  // namespace uht::saber::combine::mirror
