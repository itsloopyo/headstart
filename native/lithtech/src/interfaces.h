// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "image.h"
#include "lt.h"

// The engine's client and renderer interfaces, found in a game that is already
// running. The engine hands its interface database to each game module it
// loads (the SetMasterDatabase export), and the game code keeps a holder per
// interface it uses; the engine has connected every holder of a name to the
// one implementation it registered. So the holders say both where the
// interface is and which version the game code was built against, with no
// address carried from any build.
namespace uht::lithtech {

// The modules the engine gave its database to (each exports
// SetMasterDatabase), then the executable. The game modules are loaded from
// a temporary copy of the archives, at a new base each run.
std::vector<Module> GameModules();

struct Interfaces {
    std::uintptr_t client = 0;
    std::uintptr_t renderer = 0;
    std::int32_t clientVersion = 0;  // F.E.A.R.'s only
    lt::Generation generation = lt::Generation::Fear;
    lt::FearLayout fear;  // F.E.A.R.'s only
    // F.E.A.R. 2's ILTModel, checked against the engine's names; 0 with why
    // not in modelRefused, which only a profile naming [head] needs.
    std::uintptr_t model = 0;
    std::string modelRefused;
    std::vector<std::string> notes;
};

// Finds ILTClient and ILTRenderer through the holders in `modules`, the
// executable last. `exe` is where the engine implements both. Returns
// nothing (client 0) while no holder is connected yet, and throws when the
// holders disagree, name a version this backend does not know, or point
// outside the executable.
Interfaces FindInterfaces(const std::vector<Module>& modules, const Module& exe);

// Whether `fn` (or the body a jmp thunk at it leads to) uses the engine's own
// literal `name` in its first 256 bytes, directly or through a pointer to it,
// as the engine's error reports do.
bool NamesItself(const Module& exe, std::uintptr_t fn, const char* name);

// Code shapes that tell F.E.A.R.'s builds apart, on a function's first bytes
// (FindInterfaces reads them through a jmp thunk).
namespace shape {
// A constant answer, `xor al,al; ret` or `mov al,1; ret`: IsMultiplayerExe.
std::optional<bool> ConstantBool(const std::uint8_t* code, std::size_t n);
// Refuses a null argument first, `mov eax,3Ch` (LT_INVALIDPARAMS) and
// `ret 10h` within its first 32 bytes: FindObjectsInBox, which takes four
// arguments and checks its callback before anything else.
bool RefusesFourArguments(const std::uint8_t* code, std::size_t n);
// Loads its second argument as a float, `fld dword ptr [esp+8]`, in its first
// 32 bytes: SetCameraFOV, where GetCameraFOV takes pointers.
bool LoadsFloatArgument(const std::uint8_t* code, std::size_t n);
// GetGameMode: hands the running game's mode out through its argument, or
// writes a constant (GAMEMODE_NONE) when no game runs; that constant.
std::optional<std::int32_t> GameModeNone(const std::uint8_t* code, std::size_t n);
// RunConsoleString: `mov eax,[esp+4]; push eax; push 0; push -1; call; add
// esp,0Ch; ret 4`, handing its string on with no flags and every client.
bool RunsConsoleString(const std::uint8_t* code, std::size_t n);
// F.E.A.R. 2's per-node AddNodeControlFn and RemoveNodeControlFn: refuse
// the invalid node, `cmp dword ptr [ebp+0Ch],0FFh`, in their first 32 bytes;
// the overloads beside them, which take no node, do not.
bool RefusesInvalidNode(const std::uint8_t* code, std::size_t n);
// GetConsoleVariableFloat: refuses a null variable with a constant float
// (`test eax,eax; jnz; fld dword ptr [g]; ret 4`), else loads its +1Ch.
bool ReadsConsoleFloat(const std::uint8_t* code, std::size_t n);
}  // namespace shape

// F.E.A.R.'s layout as the executable's code shows it: which slot is
// FindObjectsInBox, which member is GetCameraFOV, whether IsMultiplayerExe is
// there, and whether the slots from RunConsoleString on sit one later. Throws when the code fits neither way.
lt::FearLayout ReadFearLayout(const Module& exe, std::uintptr_t client, std::vector<std::string>& notes);

// Whether the first `slots` entries of the vtable of the object at `object`
// all lie in `exe`, and so does the object's vtable.
bool VtableIn(const Module& exe, std::uintptr_t object, std::size_t slots);

}  // namespace uht::lithtech
