// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

namespace uht::saber::combine::mirror {

// Some of the engine's calls keep values in registers the Windows x64
// convention lets a callee overwrite: the scene's object loop holds the object
// in R10 and its counter in R11 across the frustum test, because the engine was
// built knowing that function leaves them alone. A detour compiled to the
// convention does not, so it is entered through this thunk, which keeps RCX,
// RDX, R8 to R11 and XMM0 to XMM5 as the caller left them and returns RAX.
//
// With `pass_caller` the thunk hands `detour` the game's return address as its
// third argument, since _ReturnAddress() inside the detour sees the thunk. The
// hooked function must then take no more than two arguments.
//
// Returns nullptr when executable memory cannot be had.
void* MakePreservingThunk(void* detour, bool pass_caller);

}  // namespace uht::saber::combine::mirror
