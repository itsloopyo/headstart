// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "image_functions.h"

// The game's own reticle, moved to where the clean aim lands in the drawn view.
// RDR2's HUD reticle sits at reticle.positionOffset from the screen's centre,
// in UI pixels. Each frame one function works out where the reticle points (the
// screen's middle, or for some weapons a world point it projects through the
// game's camera), keeps that point at +0x318 of the reticle's data (x right and
// y down, 0 to 1), and writes (point - 0.5) times the UI's size as the offset;
// the reticle update then sets positionOffset from it. Read in RDR2 (RVA
// 0x223f2c, called from the reticle update 0x246d44, 2026-11-04). The detour
// adds how far the head pose carried that point across the drawn view.
namespace uht::rage::reticle {

struct Place {
    std::uintptr_t function = 0;   // (reticle data, float offset[2], ...)
    std::uint32_t point = 0;       // the reticle data's screen point
    std::uintptr_t uiOwner = 0;    // () -> the UI's owner
    std::uintptr_t ui = 0;         // (owner) -> the UI, whose vtable has the size
    std::uint32_t sizeSlot = 0;    // vtable byte offset: (ui, uint* width, uint* height)
};

// The one function that starts by putting 0.5, 0.5 into its point (mov ecx,
// 0x3f000000; lea rbx, [r13+point]; mov [rbx], ecx; mov [rbx+4], ecx), reads
// the UI's size through `call [rax+slot]` and ends storing the offset's two
// floats through r12 behind an infinity test (mov ecx, 0x7f800000), and is
// called directly from somewhere. Nothing, with `why` set, when there is not
// exactly one.
std::optional<Place> Find(std::uintptr_t imageBase, std::size_t imageSize, const std::vector<FunctionRange>& functions,
                          std::string& why);

// Detours `place.function`. `distanceM` is how far out the clean aim is taken
// to land (the profile's [reticle] distance_m). It matters only while the eye
// is moved aside, and RDR2 eases the lean out while its sights are up, the only
// time it shows the reticle, so the aim is not traced.
void Install(const Place& place, double distanceM);

}  // namespace uht::rage::reticle
