// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <cstring>

#include "breakpoint.h"
#include "discovery.h"
#include "frame.h"

// The renderer culls with the camera's own rows, which keep the clean view so
// that aim and every other gameplay reader do (view_hook.h), so on its own it
// culls what the head turns to past the clean view. The engine's FreezeCulling
// debug option shows the split: with it on, the commit stops writing the
// camera's own rows, and the play state goes on handing the renderer that
// frozen camera to cull with while it draws from the live one.
//
// So the play state's copy of the cull camera is handed the drawn view just
// before the state gives both to the graphics manager (CullView). Nothing the
// game reads for aim is touched.
namespace uht::nms::cull {

// The trap on the play state's hand-over; the backend arms it with the others.
breakpoint::Trap Install(const CullView& view, std::uintptr_t moduleBase);

// `cullInState` becomes `drawnInState` when it holds `clean`, the clean rows
// of the posed frame `drawnInState` was drawn from. Rows are five of four
// floats, compared bit for bit: the state copies them from the camera
// unchanged. A cull camera holding anything else (the game's FreezeCulling
// keeps an old one) is left alone; false then.
inline bool HandOver(const float* drawnInState, float* cullInState, const float* clean) {
    if (std::memcmp(cullInState, clean, kRowFloats * sizeof(float)) != 0) return false;
    std::memcpy(cullInState, drawnInState, kRowFloats * sizeof(float));
    return true;
}

}  // namespace uht::nms::cull
