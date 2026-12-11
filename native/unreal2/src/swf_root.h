// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>

namespace uht::ue2 {

// A gameswf movie's root sprite: the object its movie_interface, `movieRoot`,
// hands set_variable on to, where `setVariable` is gameswf's
// character::set_variable (discovery.h, FindSwfSetVariable). The movie_root's
// own set_variable is a thunk that loads a member and jumps through that
// object's vtable to the same set_variable (gameswf's movie_root forwards to
// its m_movie); the member and the slot are read from it. Where no such thunk
// is found, the object answering set_variable through its own vtable is taken:
// the movie_interface itself or one of its first members. A vtable is read up
// to its first entry that does not read. 0 when no object answers.
std::uintptr_t SwfRoot(std::uintptr_t movieRoot, std::uintptr_t setVariable);

// Calls `setVariable`, thiscall on the root sprite: set_variable(path, value).
inline void SetSwfVariable(std::uintptr_t setVariable, std::uintptr_t root, const char* path, const char* value) {
    using SetVariable = void(__fastcall*)(std::uintptr_t, void*, const char*, const char*);
    reinterpret_cast<SetVariable>(setVariable)(root, nullptr, path, value);
}

// gameswf's movie_root reports how it displays its movie through a virtual
// of eight out-pointers (BioShock's builds: slot 10 of movie_root's vtable,
// whose body copies the viewport x, y, width and height and works out the
// movie's displayed rectangle x0, x1, y0, y1, then `ret 0x20`; Bioshock2HD.exe
// 0x1153dcb0, BioshockHD.exe 0x110e7180). The one slot of `movieRoot`'s vtable
// whose code first returns popping 0x20 bytes; 0 when not exactly one does.
std::uintptr_t SwfDisplayRect(std::uintptr_t movieRoot);

// BioShock 2's 2010 build has no such virtual. Its movie_root's
// set_display_viewport (slot 15, Bioshock2.exe 0x10d71a00 in memory) stores the
// viewport and divides it by the movie definition's frame, and its display()
// (slot 7, 0x10d75d90) draws that frame, moved and its far edges scaled by the four floats
// after it, across that viewport. The offsets are read out of
// set_display_viewport's code.
struct SwfViewportFields {
    std::int8_t viewport = 0;    // in movie_root: x, y, width and height, 4-byte integers
    std::int8_t definition = 0;  // in movie_root: the movie definition
    std::int8_t frame = 0;       // in the definition: x0, x1, y0, y1, x scale, y scale, x move and y move, floats
};
// Read from the one slot of `movieRoot`'s vtable whose code is that function's.
std::optional<SwfViewportFields> FindSwfViewportFields(std::uintptr_t movieRoot);

// The viewport in back-buffer pixels and the rectangle of the movie's units
// displayed across it.
struct SwfDisplay {
    std::int32_t x = 0, y = 0, width = 0, height = 0, x0 = 0, x1 = 0, y0 = 0, y1 = 0;
};
// Calls `displayRect`, thiscall on the movie_root.
inline SwfDisplay ReadSwfDisplay(std::uintptr_t displayRect, std::uintptr_t movieRoot) {
    using DisplayRect = void(__fastcall*)(std::uintptr_t, void*, std::int32_t*, std::int32_t*, std::int32_t*, std::int32_t*, std::int32_t*,
                                          std::int32_t*, std::int32_t*, std::int32_t*);
    SwfDisplay d;
    reinterpret_cast<DisplayRect>(displayRect)(movieRoot, nullptr, &d.x, &d.y, &d.width, &d.height, &d.x0, &d.x1, &d.y0, &d.y1);
    return d;
}
// Reads the fields of the movie_root.
SwfDisplay ReadSwfDisplay(const SwfViewportFields& fields, std::uintptr_t movieRoot);

}  // namespace uht::ue2
