// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <string>

#include "discovery.h"
#include <cameraunlock/unreal/ue_reflection.h>
#include "view_scene.h"

// Dev builds only (UHT_DEV_INPUT): a console for finding what a profile should
// name in a running UE4/UE5 game, and a rig's way into a game it cannot reach
// through the menus. CameraUnlockConsole.txt beside the backend is read on
// the game thread every 100 ms and deleted, one command a line, answers in
// the log. A target is pawn, controller, 0x<address>, first:<Class> (the first
// live instance), all:<Class> (every one) or cdo:<Class> (the class default).
//
//   find <Class pattern>                 live objects of the class (40 at most), with their outer
//   show <path>                          every property of the object at the end of the path
//   showat <hex address>                 the same for an object find printed
//   bones <path to a mesh or 0x<address>>  a skinned mesh component's bones, their parents and where they are
//   exec <console command>               KismetSystemLibrary::ExecuteConsoleCommand
//   call <target> <Function> [Param=v]   any reflected function, its parameters logged after
//   props <target> [substring]           the object's fields and their values
//   set <target> <Field> <value>         a field that is a float, a bool or a byte, written
//   funcs <target> [substring]           the functions its class chain declares
//   tree <target>                        a widget and everything under it: visibility,
//                                        render translation, slot layout
//
// Values: numbers, 0/1 for a bool, comma-separated reals for a struct, a target
// for an object, the rest of the text for a string.
//
// CameraUnlockWatch.txt, one path a line: each path's value, logged as it changes.
namespace uht::dev_console {

namespace cu = ::cameraunlock::unreal;

// The files are read from `dir`. `discovery`, `refl` and `scene` must outlive the game.
void Start(const ue::Discovery& discovery, const cu::Reflection& refl, view::Scene& scene, const std::wstring& dir);

// Game thread, every render call of `controller`'s view: reads the two files when they are due.
void Tick(std::uintptr_t controller);

}  // namespace uht::dev_console
