// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <set>

#include "image.h"

// What handing the renderer the head's view needs found in the game, with no
// hook in it.
namespace uht::mtf::draw_view {

// uCamera's fields, by their offsets.
struct CameraFields {
    std::uint32_t eye = 0, target = 0, up = 0, fov = 0;
};

// A camera's two virtual getters, each a thiscall handed a 4x4 to fill, which
// it returns: the view, built from the camera's eye, target and up as they are
// at the call, and in the next slot the projection, from its FOV. In Resident
// Evil 5 (re5dx9.exe, read 2026-11-16) uCameraBase's view getter takes the
// addresses of up, target and eye off ecx, calls a look-at and returns with
// ret 4; its projection getter reads the aspect and FOV off ecx, calls a
// perspective and returns with ret 4.
struct Getters {
    // The view's slot in a camera's vtable; the projection's is the next.
    int slot = 0;
    // Every class of camera's own, the abstract class's placeholder left out.
    std::set<std::uintptr_t> view, projection;
    // How many camera vtables hold no such function at the slot.
    int without = 0;
};
// `cameraVtables` are those of uCamera and the classes under it, `everyVtable`
// every class's (a vtable ends where the next begins); the getters come after
// getDTI's slot `getDtiSlot`. Throws when no camera's
// vtable holds such a pair, or two hold them at different slots.
Getters FindGetters(const image::Image& img, const std::set<std::uint32_t>& cameraVtables, const std::set<std::uint32_t>& everyVtable,
                    const CameraFields& fields, int getDtiSlot);

}  // namespace uht::mtf::draw_view
