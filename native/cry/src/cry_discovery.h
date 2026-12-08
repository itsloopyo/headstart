// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <cameraunlock/memory/memory_view.h>

// Finds, in one module, what the CryEngine backend hooks: ISystem::Render, the
// system's view camera inside CSystem, CCamera::UpdateFrustum and the camera's
// FOV and ratio fields. Nothing is pinned per build. The rules are the ones
// checked against Kingdom Come: Deliverance (WHGame.dll, which has RTTI) and
// Prey (PreyDll.dll, which has none for engine classes), so none of them
// leans on RTTI.
namespace uht::cry {

// The camera-space branch of the entity render, (node, entity, ...), which
// places a node hung off the eye rather than the world: Prey's first-person
// body, the space suit in its exterior sections. The node has bit `flagMask` of
// the byte at `flags` set and holds at `offset` a pointer to its Vec3 offset
// from the eye, in the camera's own axes (right, forward, up); the render keeps
// the rotation of the entity's world matrix, which the getter at vtable byte
// offset `worldTmSlot` returns (prey-headtracking
// src/PreyHeadTracking/mods/steam_offsets.cpp: 0x973400, 0xAC bit 1, 0x68, 0xE8).
// The node is placed on the view through the GetViewCamera call that returns
// to `viewCameraReturn`.
struct CameraSpaceBody {
    std::uintptr_t render = 0;
    std::uint32_t flags = 0;
    std::uint8_t flagMask = 0;
    std::uint32_t offset = 0;
    std::uint32_t worldTmSlot = 0;
    std::uintptr_t viewCameraReturn = 0;
};

// IPhysicalWorld's ray query, for the lean's wall check: the module global
// holding gEnv->pPhysicalWorld, the byte offset in its vtable of
// RayWorldIntersection(const SRWIParams&, const char* nameTag, int caller),
// and the caller the engine's own calls hand it (MAX_PHYS_THREADS, "not a
// physics thread"). KCD1 0x29D16F0, KCD2 0x492D830, Prey 0x224D9C8, each 0x78
// ahead of the console global; slot 0x118 and caller 4 in all three.
// In a build that keeps the engine in its own DLLs (Crysis), `global` holds
// the module's gEnv pointer and the world is at `envOffset` in what it points
// to, and the query takes its thirteen arguments one by one: the origin, the
// direction, the object types, the flags, the hits and how many fit, the
// entities to skip and their count, two of the caller's own values, the name
// tag, the last hit and the caller (`flatArgs`).
struct PhysicalWorld {
    std::uintptr_t global = 0;
    std::uint32_t slot = 0;
    std::int32_t caller = 0;
    std::optional<std::uint32_t> envOffset;
    bool flatArgs = false;
};

// gEnv->pConsole and the calls a [[cvar]] hold makes: the module global
// holding the IConsole, and the byte offsets in the vtables of
// IConsole::GetCVar(name), ICVar::GetFVal() and ICVar::Set(float).
struct Console {
    std::uintptr_t global = 0;
    std::uint32_t getCVar = 0;
    std::uint32_t getFVal = 0;
    std::uint32_t setFloat = 0;
};

// A field of the system's environment as a module of a build that keeps the
// engine in its own DLLs reaches it: the module global holding its gEnv
// pointer, and the field's byte offset in what that points to.
struct EnvField {
    std::uintptr_t global = 0;
    std::uint32_t offset = 0;
};

struct Discovery {
    std::uintptr_t systemVtable = 0;
    std::uint32_t setViewCameraSlot = 0;  // byte offset into the vtable
    std::uint32_t getViewCameraSlot = 0;
    std::uint32_t viewCamera = 0;         // CSystem's CCamera, the one Get/SetViewCamera name
    std::uintptr_t setViewCamera = 0;     // ISystem::SetViewCamera
    std::uint32_t renderSlot = 0;
    std::uintptr_t render = 0;            // ISystem::Render
    std::uintptr_t updateFrustum = 0;     // CCamera::UpdateFrustum(this)
    std::uintptr_t setFrustum = 0;        // CCamera::SetFrustum(this, width, height, fov, ...)
    // CCamera's vertical FOV in radians, the one the frame is drawn with
    // (SetFrustum stores the FOV as asked elsewhere when the engine may
    // replace it), and its width-to-height ratio, as byte offsets.
    std::uint32_t fovField = 0;
    std::uint32_t ratioField = 0;
    // gEnv->bMultiplayer, the byte behind the engine value `multiplayer`; 0
    // when the module has no IsMultiplayer script bind to find it by, and
    // multiplayerWhy says why.
    std::uintptr_t multiplayer = 0;
    std::string multiplayerWhy;
    // The same flag read through another module's gEnv, in a build that keeps
    // the engine in its own DLLs (MultiplayerThroughEnv); set only where
    // `multiplayer` is not.
    std::optional<EnvField> multiplayerEnv;
    // The console, for [[cvar]] holds; empty when not found.
    std::optional<Console> console;
    std::string consoleWhy;
    // The physical world's ray query; empty when not found, and
    // physicalWorldWhy says why.
    std::optional<PhysicalWorld> physicalWorld;
    std::string physicalWorldWhy;
    // The camera-space body render; empty when the module has none of that
    // shape, and bodyWhy says why.
    std::optional<CameraSpaceBody> body;
    std::string bodyWhy;
};

struct Result {
    std::optional<Discovery> found;
    std::string why;  // what stopped discovery, when nothing was found
};

Result Discover(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, const cameraunlock::memory::CodeMap& code);

// Whether the module names an "IsMultiplayer" script bind, and whether it tags
// any ray query with "RayWorldIntersection(<module>)": the modules
// MultiplayerThroughEnv and PhysicalWorldThroughEnv have something to read in.
bool NamesMultiplayerBind(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module);
bool TagsRayQueries(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module);

// Whether the module names one of the context establishment tasks the game
// framework is found from (cry_framework.cpp FindFramework): the module the
// framework is in, CryAction.dll in Crysis and Crysis64.exe in Crysis
// Warhead, which links CryAction into the exe.
bool NamesContextTasks(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module);

// gEnv->bMultiplayer as the "IsMultiplayer" script bind of a module that
// reaches the environment through a gEnv pointer reads it (Crysis keeps it in
// CryScriptSystem.dll); nothing, with `why` set, unless exactly one is found.
std::optional<EnvField> MultiplayerThroughEnv(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, std::string& why);

// gEnv->pPhysicalWorld and its RayWorldIntersection slot from the tagged ray
// queries of a module that reaches the environment through a gEnv pointer and
// calls the query with its arguments one by one (CryEngine 2, Crysis
// CryGame.dll); nothing, with `why` set, unless the calls agree.
std::optional<PhysicalWorld> PhysicalWorldThroughEnv(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, std::string& why);

// One line per address, as RVAs from the module base.
std::vector<std::string> Describe(const Discovery& d, std::uintptr_t base);

}  // namespace uht::cry
