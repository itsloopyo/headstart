// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

// Finds the camera method in Kunos's engine (Assetto Corsa EVO) from the
// image alone: each named camera class's primary vtable by its RTTI name, then
// the one virtual slot at which every class's method copies a 16-float
// transform into its output at the same offset. All the classes must agree, so
// a patch that moves the slot or the field is followed and one that breaks the
// shape is refused. After assetto-corsa-evo-headtracking
// src/builds/runtime_discovery.cpp, whose notes record slot 2 and +0x2C holding
// across three patches while every method body moved.
namespace uht::kunos {

struct Camera {
    std::string name;
    std::uint32_t vtable = 0;    // RVA of the primary vtable
    std::uint32_t function = 0;  // RVA the slot holds (an incremental-link thunk)
};

struct Found {
    unsigned slot = 0;
    unsigned transformOffset = 0;  // bytes into the method's output
    std::vector<Camera> cameras;
};

struct Resolution {
    std::optional<Found> found;
    std::string why;  // when nothing was found
};

// `classes` are plain C++ class names ("CockpitCamera"). `base` is the address
// the image is mapped at, which its absolute pointers are relative to.
Resolution Resolve(const std::uint8_t* image, std::size_t size, std::uintptr_t base, const std::vector<std::string>& classes);

}  // namespace uht::kunos
