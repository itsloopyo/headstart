// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <d3d9.h>

// A place in a Unity 4 game's drawing where a function of ours runs, on the thread that draws. That Unity has
// GL.IssuePluginEvent(int) alone, which calls the plugins it loaded itself, and every one of them (the game's own draw
// its films at any number). GL.Clear reaches Direct3D 9 in the same order, with the depth it was given, so a clear to a
// depth that no game asks for is ours: it calls the function and clears nothing.
namespace uht::unity::marks9 {

using EventFn = void(__stdcall*)(int id);

// Hooks IDirect3DDevice9::Clear for the device `texture` is on. Throws std::runtime_error when it is not Direct3D 9's.
void Watch(IUnknown* texture);

// The depth to clear to, once and alone, for `event` to be called with `id`.
float Mark(EventFn event, int id);

}  // namespace uht::unity::marks9
