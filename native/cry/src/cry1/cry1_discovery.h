// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <cameraunlock/memory/memory_view.h>

// CryEngine 1 (Far Cry, 2004): a 32-bit engine split into DLLs beside the game
// (CrySystem, CryGame, CryScriptSystem, Cry3DEngine, CryPhysics), with no RTTI.
// Everything here is found from the code and the strings of those DLLs, read
// through Memory, so the tests and cry1_scan run it on images laid out from
// disk and the backend on the loaded modules.
namespace uht::cry1 {

// CSystem, from CrySystem.dll.
struct System {
    // CSystem's vtable: the one holding the SetViewCamera/GetViewCamera pair
    // (`add ecx, imm32; jmp rel32` then `lea eax, [ecx+imm32]; ret`, the same
    // imm32), its start the highest vtable a constructor stores at or below
    // that pair.
    std::uintptr_t vtable = 0;
    std::uint32_t setViewCameraSlot = 0;  // byte offset into the vtable
    // The view camera, a CCamera inside CSystem.
    std::uint32_t cameraOffset = 0;
    // ISystem::Render: the only slot before the pair whose code, up to its
    // first return, takes the view camera's address (`lea r32, [esi+camera]`)
    // and reads its position at once (`fld dword ptr [r32]`), which it does to
    // skip a camera still at the origin before handing it to the 3D engine.
    std::uint32_t renderSlot = 0;
    std::uintptr_t render = 0;
    // The plain field getters (`mov eax, [ecx+imm32]; ret`) of the vtable, by
    // field: the engine's interfaces (IGame, IScriptSystem, IPhysicalWorld,
    // I3DEngine ...) are told apart in a live process by the module their
    // objects' vtables live in.
    std::vector<std::uint32_t> getterFields;
    // The same getters by vtable byte offset: (slot, field).
    std::vector<std::pair<std::uint32_t, std::uint32_t>> getterSlots;
};

// Strings and a thiscall member that name what they are, from CryGame.dll.
struct GameSlots {
    // IGame's vtable byte offsets of IsInMenu and IsMultiplayer, read off the
    // bodies of the Lua bindings CScriptObjectGame::IsInMenu and ::IsMultiplayer
    // (each names itself in its argument-count warning, then calls its IGame,
    // `mov ecx, [edi+0x10]`, through `call [eax+slot]`).
    std::uint32_t isInMenu = 0;
    std::uint32_t isMultiplayer = 0;
};

// From CryScriptSystem.dll: CScriptSystem::ExecuteBuffer(const char*, int),
// the one function that hands Lua a buffer named "__script_buffer__".
struct Script {
    std::uintptr_t executeBuffer = 0;
};

// From CrySystem.dll: the Lua binding System:RayTraceCheck, which calls
// IPhysicalWorld::RayWorldIntersection (origin, direction, object types,
// flags, hits, how many fit, and two entities to skip) through `call [eax+slot]` straight after pushing its object types 0x101 (the flags just before).
struct Physics {
    std::uint32_t rayWorldIntersectionSlot = 0;
    std::uint32_t objectTypes = 0;  // the objtypes RayTraceCheck asks for
    std::uint32_t flags = 0;
};

// From CrySystem.dll: where a ray_hit holds the surface normal. The Lua
// binding System:RayWorldIntersection turns each hit into a table, pushing the
// field names as it goes: the hit's point as "pos", then the normal as
// "normal", made into a table by a helper handed a register that points at
// it (the last `push r32` after "pos" and before "normal"), then the distance,
// which opens the hit, as "dist" from `fld dword [that register+disp]`. The
// normal is -disp from the hit's start.
struct RayHit {
    std::uint32_t normal = 0;
};

// From CryGame.dll: the Lua binding Game:GetVariable(name), which asks the
// system for its console, the console for the variable (GetCVar(name, true)),
// the variable for its type (1 a whole number, 2 a float, 3 a string) and then
// for the value of that type. Its error for an unknown name follows the
// GetCVar call; the type's switch (`dec eax; je`) follows that.
struct Console {
    std::uint32_t systemConsoleSlot = 0;  // ISystem::GetIConsole()
    std::uint32_t getCVarSlot = 0;        // IConsole::GetCVar(const char*, bool)
    std::uint32_t typeSlot = 0;           // ICVar::GetType()
    std::uint32_t intSlot = 0, floatSlot = 0, stringSlot = 0;
};

// From CryGame.dll: CPlayer::ProceedFLight, which names itself to the
// profiler, places a player's flashlight every frame and hands it to the 3D
// engine: it asks the system for the 3D engine (`call [eax+slot]`), writes the
// light's projector angles from the player entity's (`add edi, imm32` then
// three `movsd`) and calls I3DEngine::AddDynamicLightSource(light, entity, -1,
// 0) (`push dword ptr [ebx+light]; ...; call dword ptr [edx+slot]`). The AI's
// flashlights take the same code.
struct Flashlight {
    std::uint32_t system3DEngineSlot = 0;  // ISystem::GetI3DEngine()
    std::uint32_t addLightSlot = 0;        // I3DEngine::AddDynamicLightSource
    std::uintptr_t addLightReturn = 0;     // the address ProceedFLight's call returns to
    std::uint32_t projectorAngles = 0;     // CDLight's projector angles (degrees)
};

// From CryGame.dll: what the game calls with an entity id (a 16-bit EntityId,
// `movzx`/`mov r16`) on the object an ISystem getter answered (`call [r+slot]`,
// `mov ecx, eax`, `call [r+disp8]`): for each such ISystem slot whose every
// call site agrees, the slot it calls. On Far Cry 1.4 GetIEntitySystem (0x84)
// is called at IEntitySystem::GetEntity (0x18) and nothing else is; which of
// the slots is the entity system's is told in a live process by the module
// its object's vtable lives in.
struct EntitySlots {
    std::vector<std::pair<std::uint32_t, std::uint32_t>> idCalls;  // (ISystem slot, slot called with an id)
    // The slot called with an id on what ISystem `systemSlot` answers, or none.
    std::optional<std::uint32_t> IdCallAfter(std::uint32_t systemSlot) const {
        for (const auto& [s, c] : idCalls)
            if (s == systemSlot) return c;
        return std::nullopt;
    }
};

// From the renderer (XRenderD3D9.dll or XRenderOGL.dll): the near pass, which
// draws the objects flagged nearest (the first-person weapon and hands) after
// the world. It asks the renderer for its camera (`call [reg+getCamera]`),
// copies it, multiplies the copy's FOV by a constant (`fld dword [esp+disp]`,
// `fmul dword [abs]`, 0.6666 on Far Cry 1.4), gives it a 1 cm near plane and a
// 40 m far plane (`mov dword [esp+disp], 0x3C23D70A` and `0x42200000`) and
// hands it to IRenderer::SetCamera (`call [reg+setCamera]`). SetCamera is the
// entry next to GetCamera (`lea eax, [ecx+imm32]; ret`) in a vtable of the
// renderer whose code loads the view matrix it is handed (`lea esi,
// [reg+viewMatrix]`, `mov ecx, 0x10`, `rep movsd`) and builds the projection
// from the FOV times the projection ratio (`fld dword [reg+fov]`, `fmul dword
// [reg+projRatio]`): a vertical FOV of fov * ratio at an aspect of 1 / ratio.
struct NearPass {
    std::uint32_t getCameraSlot = 0;
    std::uint32_t setCameraSlot = 0;
    std::uintptr_t setCamera = 0;
    // The address the near pass's SetCamera call returns to.
    std::uintptr_t setCameraReturn = 0;
    float fovScale = 0;
    // In the CCamera SetCamera is handed.
    std::uint32_t viewMatrix = 0;
    std::uint32_t fov = 0;
    std::uint32_t projRatio = 0;
};

// From Cry3DEngine.dll: where a CCamera keeps its place, its angles and its
// viewport size, read off CCamera::Update, the one function that stores the
// viewport width and height it is handed into the camera (`fild dword
// [esp+arg]; fstp dword [reg+field]`, the width the earlier argument), turns three angles
// from degrees to radians (`fld dword [reg+angles]` and the next two floats,
// then `fmul dword [abs]` by pi / 180) and negates the place for the view
// matrix (`fld dword [reg+place]` and the next two, each followed by `fchs`).
// Far Cry 1.4: place +0x00, angles +0x18, width +0x40, height +0x44.
struct CameraLayout {
    std::uint32_t position = 0;
    std::uint32_t angles = 0;
    std::uint32_t width = 0;
    std::uint32_t height = 0;
};

template <class T>
struct Found {
    std::optional<T> value;
    std::string why;  // why not, when value is empty
};

Found<System> FindSystem(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& crySystem);
Found<GameSlots> FindGameSlots(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& cryGame);
Found<Script> FindScript(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& cryScriptSystem);
Found<Physics> FindPhysics(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& crySystem);
Found<RayHit> FindRayHit(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& crySystem);
Found<Console> FindConsole(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& cryGame);
Found<Flashlight> FindFlashlight(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& cryGame);
Found<EntitySlots> FindEntitySlots(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& cryGame);
Found<NearPass> FindNearPass(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& renderer);
Found<CameraLayout> FindCameraLayout(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& cry3DEngine);

// The address of every NUL-terminated copy of `text` in the module's
// read-only data, and every `push imm32` of one of them in its code. A copy
// starts after a NUL unless `packed`: MSVC packs some strings straight after
// other data, so their pushed address is all that marks their start.
std::vector<std::uintptr_t> StringPushes(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, const std::string& text, bool packed = false);

}  // namespace uht::cry1
