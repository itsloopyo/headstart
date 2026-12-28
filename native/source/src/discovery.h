// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

#include "image.h"
#include "shapes.h"

// The render boundary every Source 1 branch shares, found in client.dll by its
// RTTI and its own telemetry, with nothing pinned to a build.
//
// CViewRender::Render opens a VPROF span named "CViewRender::Render", and the
// view it has set up for the frame goes to CViewRender::RenderView, which it
// calls on itself through its vtable. RenderView is the one such method that
// pops three or four stack arguments. It is a thiscall whose first is the
// frame's CViewSetup in every branch: (view, clearFlags, whatToDraw) in the
// 2013 branch (Half-Life 2, Portal, Black Mesa), (view, hudView, clearFlags,
// whatToDraw) in Portal 2's. Which one a build has is read off its return.
namespace uht::source {

// The engine's MASK_SHOT: what a bullet stops at.
inline constexpr std::uint32_t kShotMask = 0x46004003;

struct RenderBoundary {
    Va render = 0;      // CViewRender::Render
    Va renderView = 0;  // CViewRender::RenderView
    int arguments = 0;             // after `this`: 3 or 4
    Va vtable = 0;      // CViewRender's
    int renderViewSlot = 0;
};

// Throws with what was missing or ambiguous.
RenderBoundary FindRenderBoundary(const Image& client);

std::vector<std::string> Describe(const RenderBoundary& b, const Image& client);

// The 2013 branch's CHudCrosshair::Paint asks a cdecl helper,
// GetDrawPosition(float* x, float* y, bool* behind, QAngle offset), where to
// draw the crosshair; it is the one function CHudCrosshair calls that traces
// with MASK_SHOT (0x46004003) and returns to a cdecl caller. Returns it, or 0
// with what was missing in `why` (Portal 2's Paint traces for itself).
Va FindCrosshair(const Image& client, std::string& why);

// A crosshair drawn at the screen's centre, which Paint works out from the
// screen size (Portal 2). CHudCrosshair::Paint is its one method that traces
// with MASK_SHOT itself and pops nothing; CHUDQuickInfo, which draws the
// portal gun's ring and dots around the centre, has its Paint in the same
// slot. GetScreenSize(int* wide, int* tall) is the one function two of
// Paint's small callees (the width and height getters) both call, and
// CHUDQuickInfo's Paint must call those two as well. CHudWeapon's own
// Paint in that slot is armed too: Left 4 Dead 2's weapons draw their
// crosshair lines themselves from it (Redraw, DrawCrosshair), centred on the
// same screen size. Portal 2's CHudPortalCrosshair, which draws a piece of
// the portal gun's reticle at the same centre, has its Paint there too.
struct PaintedCrosshair {
    struct Paint {
        Va method = 0;
        std::string what;
        // The vtable it was found in, which serves the vgui::Panel its `this` is.
        Va vtable = 0;
    };
    Va getScreenSize = 0;
    // CHudCrosshair's, then CHUDQuickInfo's, CHudPortalCrosshair's and CHudWeapon's where they have one
    std::vector<Paint> paints;
    // A piece of the reticle left centred while the others are moved, and why; empty when none is.
    std::string missed;
    // CHudCrosshair's, also where `paints` is empty: the slot in which every HUD panel has its own.
    Paint panel;
};

// Empty paints with what was missing in `why` when there is no such crosshair.
// Where no CHudCrosshair method traces, Paint is the one method popping
// nothing with two small callees that both call one function (INFRA: a mark
// at the centre, with no trace).
PaintedCrosshair FindPaintedCrosshair(const Image& client, std::string& why);

// Black Mesa's crosshair is drawn by the weapon: CHudCrosshair::Paint calls
// the active weapon through C_BaseCombatWeapon's vtable, at a method that
// forwards to another of its own slots when the crosshair is to be drawn, and
// each weapon draws there with vgui's surface around the HUD's centre, its
// size taken from the screen height. Paint is the one CHudCrosshair method
// popping nothing that calls at such an offset. 0 with what was missing in
// `why`.
Va FindWeaponCrosshairPaint(const Image& client, std::string& why);

// Vampire: The Masquerade - Bloodlines draws its crosshair from CTargeted's
// Paint (a vgui panel of its own HUD), centred on the screen's width and
// height, which Paint and the helpers it calls read through two getters
// shaped `mov eax, [g]; ret` whose globals sit side by side. Paint is the one
// CTargeted method popping nothing that calls exactly two such getters, of
// adjacent globals, directly; the getters are in the order of their globals.
// paint 0 with what was missing in `why`.
struct TargetedCrosshair {
    Va paint = 0;
    Va sizeGetters[2] = {};
};
#ifndef _WIN64
// x86 only: Bloodlines has no x64 build.
TargetedCrosshair FindTargetedCrosshair(const Image& client, std::string& why);
#endif

// The ISurface methods that take screen coordinates, as slots of the
// surface's vtable `methods` (vguimatsurface.dll's CMatSystemSurface). The
// interface declares DrawSetColor(Color) and DrawSetColor(int r, int g, int
// b, int a) (in that order in the vtable: MSVC puts overloads in reverse),
// then DrawFilledRect(x0, y0, x1, y1), DrawFilledRectArray, DrawOutlinedRect,
// DrawLine(x0, y0, x1, y1) and DrawPolyLine(int* px, int* py, int n). The two
// DrawSetColor are the one adjacent pair of short methods that call nothing
// and pop 4 and 16; each method after them is checked by what it pops.
// DrawOutlinedCircle(x, y, radius, segments) is the one method popping 16
// that uses fsin, fcos or fsincos.
struct SurfaceDraws {
    int filledRect = -1, outlinedRect = -1, line = -1, polyLine = -1, outlinedCircle = -1;
};

// What the backend's own mark draws with: DrawSetColor(int r, int g, int b,
// int a) and DrawFilledRect after it. Both -1 with what was missing in `why`.
struct SurfaceFill {
    int setColor = -1, filledRect = -1;
};
SurfaceFill FindSurfaceFill(const Image& surface, const std::vector<Va>& methods, std::string& why);

// DrawFlushText(), as a slot: the surface keeps the letters it is given and draws them all at once when this is called. It
// comes after DrawPrintText and DrawUnicodeChar, and PopMakeCurrent, which is just before the two DrawSetColor, calls it.
// -1 with what was missing in `why`.
int FindTextFlush(const Image& surface, const std::vector<Va>& methods, std::string& why);

// filledRect -1 with what was missing in `why`.
SurfaceDraws FindSurfaceDraws(const Image& surface, const std::vector<Va>& methods, std::string& why);

// The ConVar a static initialiser constructs under `name`: the object whose
// address is moved into ecx (mov ecx, imm32) within 0x10 bytes after the
// name's address is pushed. 0 when no code or more than one object does.
Va ConVarNamed(const Image& client, const char* name, std::string& why);

// Black Mesa's flashlight is a deferred light (its gb_ ConVars) whose update,
// UpdateFlashlight(const Vector& origin, C_BasePlayer* player, const Vector&
// forward, const Vector& right, const Vector& up), a thiscall on the light
// renderer popping 20, places it from the eye ahead by gb_flashlight_PosX.
// It is the one function reading that ConVar that pops 20. 0 with what was
// missing in `why`.
Va FindDeferredFlashlight(const Image& client, std::string& why);
// INFRA's flashlight: a light of the player's own, placed by an update taking
// a position and a quaternion by value (28 bytes popped); the one function
// reading the infra_flashlight_fov ConVar that pops 28. 0 with the reason in
// `why` when no single one does.
Va FindHeldFlashlight(const Image& client, std::string& why);

// In the 2013 branch CHUDQuickInfo (Portal's ring, Half-Life 2's health and
// ammo arcs) centres itself on the screen size as Portal 2's does, while
// CHudCrosshair goes through `getDrawPosition`. Its Paint is in the slot of
// the CHudCrosshair method that calls GetDrawPosition, and so is Portal's
// CHudPortalCrosshair's, which centres the reticle's other piece the same
// way. Empty paints with what was missing in `why`.
PaintedCrosshair FindQuickInfo(const Image& client, Va getDrawPosition, std::string& why);

// The functions entered by a direct call that hold the address of the string
// `text` within `reach` bytes of their entry: the ones that name it, for a
// function no vtable leads to. A start must be 16-byte aligned and follow
// int3 padding or a return, as MSVC lays functions out.
std::vector<Va> FunctionsNaming(const Image& client, const char* text, std::uint32_t reach);

// The same for a function holding `value` (an address) as an immediate or a
// displacement.
std::vector<Va> FunctionsHolding(const Image& client, Va value, std::uint32_t reach);

// Where the flashlight's beam is aimed. In the 2013 branch it is
// CFlashlightEffect::UpdateLight(const Vector& pos, const Vector& dir, const
// Vector& right, const Vector& up, int distance), the one method of
// CFlashlightEffect that pops five stack arguments, and only the local
// player's flashlight has one. In Left 4 Dead 2 (and INFRA, whose
// CFlashlightEffect has no vtable at all) every survivor's flashlight
// is a CFlashlightEffect and UpdateLight is no method: it is the functions that
// open the "CFlashlightEffect::UpdateLight" span and pop ten stack arguments,
// (int entIndex, const Vector& pos, const Vector& dir, const Vector& right,
// const Vector& up, ...), the first naming whose flashlight it is. In Garry's
// Mod (the multiplayer branch) every player's flashlight is a
// CFlashlightEffect too, whose UpdateLight is its one method popping six
// (pos, dir, right, up, distance, then a flag), and whose owner is the entity
// index CFlashlightEffect(int entIndex) stores in the effect: the field the
// constructors holding the vtable and popping one argument write it to, which
// must be one field among those that store it at all.
struct Flashlight {
    std::vector<Va> updateLights;
    bool byEntity = false;       // the ten-argument kind, entIndex first
    std::uint32_t ownerField = 0;  // non-zero: the six-argument method, the owner's entity index at this + ownerField
};

// Where an UpdateLight hands its light to the client's shadow manager, which
// projects it: CreateFlashlight(const FlashlightState_t&) the first time and
// UpdateFlashlightState(handle, const FlashlightState_t&) after, both virtual
// on the object a global holds. Read off UpdateLight and the functions it
// calls directly: `mov ecx, [global]`, the vtable loaded from [ecx], and a call
// through one of its slots with the address of a local of the caller (the
// state) pushed alone, or pushed before one other argument (the handle). The
// state begins with the light's origin (3 floats) and orientation (a
// quaternion). holder 0 with the reason in `why` when no single pair is found.
struct FlashlightShadow {
    Va holder = 0;  // the global holding the shadow manager
    std::uint32_t create = 0;  // vtable byte offset of CreateFlashlight
    std::uint32_t update = 0;  // vtable byte offset of UpdateFlashlightState
};
FlashlightShadow FindFlashlightShadow(const Image& client, const std::vector<Va>& updateLights, std::string& why);

// The field a constructor `ctor` stores its first stack argument in, read off
// `mov reg, [ebp+8]` and then `mov [this+d8], reg` (32-bit, through ecx or a
// register ecx was copied to); 0 when it stores it in none or in several.
std::uint32_t StoredArgumentField(const Image& image, Va ctor);

// Empty updateLights with what was missing in `why` (Portal 2 has no
// CFlashlightEffect).
Flashlight FindFlashlight(const Image& client, std::string& why);

// Left 4 Dead's CTerrorGameRules::HasPlayerControlledZombies(): whether the
// game mode mp_gamemode names lets people play the infected (versus,
// scavenge and the mutations built on them), read from the mode's
// "playercontrolledzombies" key. It is the one function naming that key
// that returns to a cdecl caller from within 0x80 bytes, after one direct
// call (KeyValues::GetInt); the larger ones inline it. Returns it, or 0 with
// what was missing in `why`.
Va FindPlayerControlledZombies(const Image& client, std::string& why);

// The one method among `methods` that compares a value with `value` and sets a
// register from the result (cmp ..., value; sete): IVEngineClient::IsInGame
// with 6, SIGNONSTATE_FULL. -1 when none or several do.
int FindSignonTest(const Image& image, const std::vector<Va>& methods, std::uint8_t value);

// ISurface::IsCursorVisible among `methods` (the vgui surface's vtable):
// `return cursorAlwaysVisible || currentCursor != dc_none;`, a compare of a
// byte field with 0 and of a dword field with 1 (dc_none) before its first
// return, which pops nothing, within 0x20 bytes and calling nothing. Where no
// method is shaped so, the 2004 branch's (Vampire: The Masquerade -
// Bloodlines, which has no cursorAlwaysVisible): `return currentCursor !=
// dc_none;`, a dword field loaded into a register, compared with 1 and setne,
// under the same rules. -1 when none or several are.
int FindCursorVisible(const Image& image, const std::vector<Va>& methods);

// IVEngineClient's methods the backend calls, from its vtable's `methods`.
// IsInGame is the one method testing the signon state against 6 (sete), a
// getter that pops nothing within 0x20 bytes. The 2004 branch (Vampire: The
// Masquerade - Bloodlines, VEngineClient006, kEngineClient2004) has no
// signon test; its IsInGame, in the x86 build, is the one method opening with
// a compare of a writable global with 4 (cmp dword ptr [g], 4) that pops
// nothing and calls nothing. GetLocalPlayer and GetMaxClients are the
// getters FindEngineClientGetters finds. Throws, naming `interfaceName`, when
// one is not there.
struct EngineClientMethods {
    int inGameSlot = 0;
    Va isInGame = 0;
    Va getMaxClients = 0;
    Va getLocalPlayer = 0;
};
// The signon test is looked for among the first kSignonSlots methods; the
// caller hands up to kEngineClientSlots, which reach the 2004 branch's.
inline constexpr std::size_t kSignonSlots = 48, kEngineClientSlots = 128;
inline constexpr char kEngineClient2004[] = "VEngineClient006";
EngineClientMethods FindEngineClientMethods(const Image& engine, const std::vector<Va>& methods, const std::string& interfaceName);

// GetLocalPlayer and GetMaxClients among IVEngineClient's `methods`, as
// PickEngineClientGetters tells them. A getter is read straight through to
// its return: a load of a global into eax, or a call followed by a load of a
// field of what it returns into eax. Before the call x86 may push a byte
// (popped after) and x64 may reserve stack and set ecx; then comes an
// optional increment of eax, x64's stack given back, and the return. A
// compare is of a register with a global, or with a field of what a call
// straight before it returned, in a method's first 0x40 bytes.
EngineClientGetters FindEngineClientGetters(const Image& engine, const std::vector<Va>& methods, std::string& why);

// The first `n` of `methods`, or all of them when there are fewer.
inline std::vector<Va> First(const std::vector<Va>& methods, std::size_t n) {
    return {methods.begin(), methods.begin() + static_cast<std::ptrdiff_t>((std::min)(n, methods.size()))};
}

// IBaseClientDLL::GetAllClasses among `methods` (the client interface's
// vtable): `return g_pClientClassHead;`, a load from writable data and a
// plain ret (A1 imm32 C3). Slot 8 in VClient017 (Half-Life 2, Portal) and an
// earlier one in the Left 4 Dead branch, so it is found by that shape, among
// the first 16 slots. -1 when none or several are.
int FindGetAllClasses(const Image& client, const std::vector<Va>& methods);

// IClientNetworkable::GetClientClass: among C_BaseEntity's vtables, the one
// slot of the first four shaped `return &g_ClientClass;` (mov eax, imm32 into
// writable data; ret). Slot 2 in the 2013 and Portal 2 branches, slot 1 in
// Left 4 Dead 2, whose IClientNetworkable has no Release before it (its slot
// 2 is NotifyShouldTransmit, which takes an argument). `clientClass` is the
// address C_BaseEntity's returns. slot -1 when none or several are.
struct GetClientClassMethod {
    int slot = -1;
    Va clientClass = 0;
};
GetClientClassMethod FindGetClientClass(const Image& client);

// IEngineTrace::TraceRay among `methods` (the EngineTraceClient vtable): the
// one opening the "TraceRay" telemetry span ("CEngineTrace::TraceRay" in the
// 2004 branch) and popping four stack arguments. Ray_t is four aligned
// vectors and then the flags, after a world axis transform pointer in Portal
// 2's branch, so m_IsRay is at +0x40 or +0x44, read from the byte TraceRay
// tests (cmp byte ptr [reg+d], 0). The 2004 branch (Vampire: The Masquerade -
// Bloodlines) packs the four vectors in 12 bytes each, so m_IsRay is at
// +0x30, which its TraceRay loads into a register and tests there. Searched
// for among the first kTraceRaySlots `methods`. Throws, naming `interfaceName`.
struct TraceRayMethod {
    Va traceRay = 0;
    std::uint32_t rayFlags = 0;
    std::uint32_t vectorStride = 16;  // bytes from one of Ray_t's vectors to the next
};
inline constexpr std::size_t kTraceRaySlots = 12, kEngineTraceSlots = 64;
TraceRayMethod FindTraceRay(const Image& engine, const std::vector<Va>& methods, const std::string& interfaceName);

// Where trace_t keeps fraction and startsolid, read off what `traceRay` reads
// and writes of its trace_t argument, and what the methods of its own vtable
// (`methods`, the whole EngineTraceClient vtable: kEngineTraceSlots) that it
// calls on itself do (ReadArguments, TraceLayoutOf). Empty with the reason in
// `why` when that does not tell, or the code does not decode.
std::optional<TraceLayout> FindTraceLayout(const Image& engine, Va traceRay, const std::vector<Va>& methods, std::string& why);

// How the engine tells a static prop from an entity: CStaticPropMgr's
// IsStaticProp(IHandleEntity*), among its vtables (an adjustor thunk is
// followed), is the one method taking one argument that makes one call, a
// virtual one on that entity (GetRefEHandle, in `refHandleSlot`), and tests
// the handle it returns: (handle & mask) == value, or for a bit test
// (handle & bit) != 0, as mask and value both the bit. Every method shaped so
// must agree. refHandleSlot -1 with the reason in `why` when none is, or
// several disagree.
struct StaticPropTest {
    int refHandleSlot = -1;
    std::uint32_t mask = 0;
    std::uint32_t value = 0;
};
StaticPropTest FindStaticPropTest(const Image& engine, std::string& why);
// The test in the one method at `at`, read straight through; nothing when it
// is not shaped so.
std::optional<StaticPropTest> ReadStaticPropTest(const Image& image, Va at);

// IClientEntityList's lookups among its first `methods`, read into the
// shapes PickEntityListMethods tells them by.
EntityListMethods FindEntityListMethods(const Image& client, const std::vector<Va>& methods, std::string& why);

// What the method at `entry` reads of the objects its first `arguments`
// pointer arguments after `this` point at, following its branches and the
// arguments through registers and stack slots. x86: stack arguments, and a
// direct callee's pops are read from its returns (one that cannot be read
// pops what was pushed for it, unless the caller takes it back at once); x64:
// rdx, r8, r9, then the caller's stack. Calls on `this` to its own
// `ownMethods` (the vtable `entry` is in) are read too, two deep, with the
// arguments handed on. Throws when the code cannot be decoded.
ArgumentReads ReadArguments(const Image& image, Va entry, int arguments, const std::vector<Va>& ownMethods);

// The split screen of the Left 4 Dead and Portal 2 branches: the engine's
// CSplitScreen manager knows which local player the client is drawing (the
// active slot, set around each player's view and HUD), which slots are in use
// and each one's entity. Its vtable (RTTI) is ISplitScreen's: Init, Shutdown,
// three that take two arguments, then GetActiveSplitScreenPlayerSlot() in
// slot 5, SetActiveSplitScreenPlayerSlot(slot) 6, IsValidSplitScreenSlot(slot)
// 7, FirstValidSplitScreenSlot() 8, NextValidSplitScreenSlot(previous) 9,
// GetNumSplitScreenPlayers() 10 and GetSplitScreenPlayerEntity(slot) 11, each
// checked by what it pops. The manager is the object a global holds, the one
// IVEngineClient::GetActiveSplitScreenPlayerSlot forwards to: among
// `engineClientMethods`, the one that loads the global into ecx and jumps to
// slot 5 of its vtable. Whether the global holds a manager with that vtable is
// for the caller to check in the running game.
struct SplitScreenMethods {
    bool engineHasOne = false;  // the engine has a CSplitScreen, followed or not
    Va vtable = 0;   // 0 when there is no split screen to follow
    Va holder = 0;
    Va getActive = 0, isValid = 0, playerEntity = 0;
};

// vtable 0 with the reason in `why`: no CSplitScreen (the 2013 branch has no
// split screen), or one not shaped as above (engineHasOne set).
SplitScreenMethods FindSplitScreen(const Image& engine, const std::vector<Va>& engineClientMethods, std::string& why);

// The renderer's Push3DView, which every 3D view goes through (the world, the
// held weapon, a monitor). IVRenderView::Push3DView loads the renderer from a
// global and calls it with every one of its own stack arguments, in order,
// sometimes with constants after them (Black Mesa and Portal 2 add a null
// depth texture). It is the one IVRenderView method doing that with four or
// more arguments.
struct RendererPush {
    Va holder = 0;  // the global holding the renderer
    std::uint32_t offset = 0;  // the renderer vtable byte offset it calls
    int arguments = 0;         // the stack arguments IVRenderView's method takes
};
// holder 0 with the reason in `why` when no single method does.
RendererPush FindPush3DView(const Image& engine, const std::vector<Va>& renderViewMethods, std::string& why);

// Which stack argument of the renderer's Push3DView at `at` is the view: the
// first of its own arguments it pushes, which goes straight to the call that
// copies the view onto its stack of views. The view comes first in the 2013
// branch and Left 4 Dead 2 (`push [ebp+8]`, or `mov edx, [ebp+8]` ... `push
// edx`), second in Portal 2 and INFRA (`mov edx, [ebp+0xC]` ... `push edx`).
// Throws unless exactly one of its arguments, and nothing after it, is pushed
// to a direct call within the first 0x80 bytes.
int FindPushedView(const Image& engine, Va at);

// C_BaseEntity::SetLocalOrigin(const Vector&) and SetLocalAngles(const
// QAngle&) as each branch compiles them: pops 4, stores the three floats at
// this + field, and calls InvalidatePhysicsRecursive with POSITION_CHANGED (1)
// or ANGLES_CHANGED (2) pushed. The fields are the only register-relative
// 32-bit displacements past 0x100 it uses. flag 0 when `at` is not shaped so.
struct LocalSetter {
    int flag = 0;                  // 1: the origin, 2: the angles
    Va invalidate = 0;             // the function called with the flag pushed
    std::uint32_t field = 0;       // m_vecOrigin or m_angRotation
};
LocalSetter ReadLocalSetter(const Image& client, Va at);

// The held weapon (the view model) as an entity the backend can move.
// C_BaseViewModel::CalcViewModelView(owner, eyePosition, eyeAngles) poses it
// from the eye and ends by handing what it worked out to SetLocalOrigin and
// SetLocalAngles; it is the one C_BaseViewModel method popping 12 that calls
// an origin setter and an angles setter sharing one invalidate.
struct ViewModelCarry {
    Va calcViewModelView = 0;
    int calcSlot = -1;
    Va setLocalOrigin = 0, setLocalAngles = 0;
    std::uint32_t originField = 0, anglesField = 0;
};
// calcViewModelView 0 with what was missing in `why`. `methods` is
// C_BaseViewModel's vtable.
ViewModelCarry FindCalcViewModelView(const Image& client, const std::vector<Va>& methods, std::string& why);
// The carry from C_BaseViewModel's RTTI. calcViewModelView 0 with what was
// missing in `why`.
ViewModelCarry FindViewModelCarry(const Image& client, std::string& why);

}  // namespace uht::source
