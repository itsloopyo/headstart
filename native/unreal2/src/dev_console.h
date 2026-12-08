// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <string>

// Dev builds only (UHT_DEV_INPUT): each line of CameraUnlockConsole.txt in the
// backend's folder is run as a console command through the player
// controller's ConsoleCommand, and the file deleted, so a test rig can open a
// map from a menu it cannot drive. A line opening with # is a command of this
// backend's own instead:
//   #get <path> [<path>...]   each profile path's value now
//   #class <part>             the fields of every class whose name holds <part>
//   #objects <part>           the live objects whose class name holds <part>
//   #holders <part>           every object property holding an object of such a class
//   #swf <movie> <path> <value>   gameswf's set_variable on the movie's root sprite
//   #headturn <p> <y> <r>     this turn for [head] in place of the pose's; no numbers for the pose's again
//   #headspace <n>            the Space argument [head] calls SetBoneRotation with
namespace uht::ue2::dev_console {

// Where the file is looked for.
void From(const std::wstring& dir);

// A posed frame: the file is looked for once a second. Its lines run here,
// inside the scene node's constructor: `open <map>` is safe there, as it
// travels on the next tick, but a command that spawns or destroys actors at
// once may not be.
void Run(std::uintptr_t controller);

}  // namespace uht::ue2::dev_console
