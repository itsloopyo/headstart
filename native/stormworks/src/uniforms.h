// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>

// The shader uniforms that carry the camera, by role. Everything Stormworks
// draws goes through GLSL programs whose sources are plain text in the game's
// rom/graphics/shaders and system folders; the names are theirs
// (stormworks-headtracking src/StormworksHeadTracking/camera_uniforms.cpp, and
// the shaders of the Steam build of 2026-11-05, which declare each name here).
namespace uht::stormworks {

enum class Uniform : unsigned char {
    None,
    ViewProj,         // mat_view_proj, mat_view_proj_frag
    ViewProjPrev,     // mat_view_proj_prev
    ViewProjNext,     // mat_view_proj_next
    ViewProjInverse,  // mat_view_proj_inverse
    View,             // mat_view
    Proj,             // mat_proj (light flares, SSAO, light volumes, depth downsample)
    ProjInverse,      // mat_proj_inverse (SSAO's view rays)
    ProjToPixel,      // mat_proj_to_pixel (the ocean's screen-space reflections)
    CameraPosition,   // camera_position, camera_position_world, camera_pos
    CameraDirection,  // camera_direction
    World,            // mat_world (the HUD's quads, the crosshair among them)
};
constexpr std::size_t kUniformKinds = static_cast<std::size_t>(Uniform::World) + 1;

struct UniformName {
    const char* name;
    Uniform kind;
};

inline constexpr UniformName kUniformNames[] = {
    {"mat_view_proj", Uniform::ViewProj},
    {"mat_view_proj_frag", Uniform::ViewProj},
    {"mat_view_proj_prev", Uniform::ViewProjPrev},
    {"mat_view_proj_next", Uniform::ViewProjNext},
    {"mat_view_proj_inverse", Uniform::ViewProjInverse},
    {"mat_view", Uniform::View},
    {"mat_proj", Uniform::Proj},
    {"mat_proj_inverse", Uniform::ProjInverse},
    {"mat_proj_to_pixel", Uniform::ProjToPixel},
    {"camera_position", Uniform::CameraPosition},
    {"camera_position_world", Uniform::CameraPosition},
    {"camera_pos", Uniform::CameraPosition},
    {"camera_direction", Uniform::CameraDirection},
    {"mat_world", Uniform::World},
};

inline const char* UniformKindName(Uniform kind) {
    for (const UniformName& n : kUniformNames)
        if (n.kind == kind) return n.name;
    return "none";
}

}  // namespace uht::stormworks
