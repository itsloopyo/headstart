// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include <cameraunlock/memory/memory_view.h>

// Unreal Engine 3, read by ue3_discovery.cpp in a 64-bit game and by
// ue3_discovery_x86.cpp in a 32-bit one. Nothing is read from a per-build table: the engine
// registers its script natives by name, and ULocalPlayer's Project and
// DeProject natives both reach ULocalPlayer::CalcSceneView, which asks the
// player's controller for its view point with the FVector& and FRotator& it was
// handed, or through the GetPlayerViewPoint event with a copy of them. That one
// call is where the head pose goes.
namespace uht::ue3 {

struct Discovery {
    std::uintptr_t calcSceneView = 0;
    // APlayerController::GetPlayerViewPoint(FVector*, FRotator*), and the
    // instruction CalcSceneView returns to after calling it.
    std::uintptr_t getPlayerViewPoint = 0;
    std::uintptr_t viewPointReturn = 0;
    // A build that calls GetPlayerViewPoint through the controller's vtable
    // (Dishonored: Definitive Edition's call [rax+0x788]) leaves
    // getPlayerViewPoint 0 and gives the slot, which
    // AController::execGetPlayerViewPoint goes through too. The function is
    // read from a live controller's vtable once there is one (ViewPointThrough).
    std::uint32_t viewPointSlot = 0;
    // The native names it was found through, as the build spells them.
    std::string natives;
    // Where the frame's draw returns to from CalcSceneView, in a 32-bit build
    // whose CalcSceneView takes no FViewElementDrawer to tell it by (Mirror's
    // Edge); 0 in every other.
    std::uintptr_t drawReturn = 0;
    // A 32-bit CalcSceneView that takes a stereo pass after the drawer
    // (Aliens: Colonial Marines' pops 24 bytes); false in every other.
    bool stereoPass = false;
    // A build that asks the GetPlayerViewPoint script event for the view
    // inside CalcSceneView itself (Mass Effect Legendary Edition: its FVector
    // and FRotator copied into one stack block, ProcessEvent called through
    // the controller's vtable with that block, and the block copied back out)
    // sets this, with viewPointSlot ProcessEvent's slot and viewPointReturn
    // where that ProcessEvent call returns to. The block is the event's
    // parameters, the FVector at +0 and the FRotator at +12.
    bool viewPointEvent = false;
};

struct Result {
    std::optional<Discovery> found;
    std::string why;
    // The names are in the image but their table is not filled yet: a static
    // initialiser of the game's writes it during startup.
    bool retry = false;
};

// Whether the image registers a ULocalPlayer script native, named
// "ULocalPlayerexec<Function>" in a native table entry, which a UE4 or UE5
// build never does: they register natives by the function's name alone.
bool LooksLikeUe3(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module);

Result Discover(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, const cameraunlock::memory::CodeMap& code);

// GetPlayerViewPoint as `controller`'s vtable has it at `slot`; 0 when that is
// not a function in the module, and in a 32-bit game also when its code is not
// followed to every return or a return pops other than its two arguments.
std::uintptr_t ViewPointThrough(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, std::uintptr_t controller,
                                std::uint32_t slot);

// A script native's C++ function, from the engine's table of registered
// natives: {name, function} pairs, the name in ASCII or "int"-prefixed UTF-16.
struct Native {
    std::set<std::uintptr_t> fns;
    bool unfilled = false;  // an entry names it but its function is not written yet
    std::string spelled;    // how the build spells it, for the log
};
// The natives of `names` the build registers, keyed by the name asked for.
std::map<std::string, Native> FindNatives(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module,
                                          const std::vector<std::string>& names);

// UObject::ProcessEvent's vtable byte offset. Every eventXxx wrapper runs
// ProcessEvent(FindFunctionChecked(name), &Parms): a direct call whose result
// goes to rdx, then a virtual call. The slot most of those calls use is
// ProcessEvent's (Blue Estate 0x210, Outlast 0x218, Thief 0x2C8, which
// thief-headtracking's notes records as the event thunk's slot). A
// 32-bit build may find the function through a vtable slot too and make both
// calls in one helper every wrapper calls (Arkham City 0x10C), so there a call
// counts once for each call into the function making it.
struct ProcessEventSlot {
    std::uint32_t slot = 0;  // 0 with `why` when no slot stands out
    int votes = 0, runnerUp = 0;
    std::string why;
};
ProcessEventSlot FindProcessEventSlot(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module);

// The engine's line check, UWorld::SingleLineCheck or the wrapper a build puts
// in front of it, found as the one direct call AActor::execTrace makes with
// GWorld in rcx: (world, FCheckResult*, source actor, &End, &Start, flags, ...).
// It returns zero when something blocks the line. What execTrace passes after
// the flags differs by build (Blue Estate and Outlast take an extent and a
// light, Thief a byte, the extent and two nulls), so it is kept as execTrace
// passes it and passed the same way. Where execTrace leaves the trace to a
// helper, the one function it calls that builds TRACE_World, the call is read
// in that helper, which passes End, Start and the extent on from its own
// arguments (Mass Effect Legendary Edition's AActor::Trace, all three games).
struct LineCheck {
    std::uintptr_t fn = 0;
    std::uintptr_t gWorld = 0;  // the global execTrace reads the world from
    // Extent: a zero FVector. Buffer: `value` bytes of zeroed scratch, for a
    // stack address after the extent with more than kBufferRoom bytes of
    // execTrace's frame above it (Borderlands GOTY Enhanced passes the hit
    // list its line check fills, 0x200 records and their count, there).
    // On x86 any stack address after the extent is a Buffer of the room
    // above it (Aliens: Colonial Marines' zeroed TArray).
    struct Arg {
        enum class Kind { Extent, Value, Buffer } kind = Kind::Value;
        std::uint64_t value = 0;
    };
    static constexpr std::uint64_t kBufferRoom = 0x1000;
    // More room than this is a frame misread, refused rather than allocated.
    static constexpr std::uint64_t kBufferMost = 0x100000;
    std::vector<Arg> tail;  // [rsp+0x30] on, at most four
    // FCheckResult::Location and Normal, as execTrace copies them out.
    std::int32_t location = 0;
    std::int32_t normal = 0;
    // The nonzero dwords the caller seeds its FCheckResult with before the
    // line check, by offset within its first kSeedBytes, up to the next
    // argument of the call above it in the same frame: its constructor's
    // Time 1.0 and Item INDEX_NONE among them. Only Location and Normal are
    // read back, after a hit, so a seed that is not the whole constructor's
    // is replayed as it is, with `seedWhy` saying what it lacks.
    std::vector<std::pair<std::int32_t, std::uint32_t>> seed;
    std::string seedWhy;
    // The flags execTrace builds for a trace that takes actors in, as a shot
    // does; 0 with `actorsWhy` when they were not found.
    std::uint32_t traceActors = 0;
    std::string actorsWhy;
    // BioShock Infinite's UWorld::SingleLineCheck takes no source actor:
    // (world, FCheckResult*, &End, &Start, &Extent, &Params, flags, then
    // `tail`), Params being {kind, actor left out, filter}. Found through
    // FindTraceActionLineCheck.
    bool params = false;
};
// The bytes of a caller's FCheckResult its seed is looked for in, and the
// buffer the lean hands the line check: more than any FCheckResult a UE3
// build has (0x68 on x64).
constexpr std::int32_t kSeedBytes = 0x100;
struct LineCheckResult {
    std::optional<LineCheck> found;
    std::string why;
    bool retry = false;     // the native table is not filled in yet
    bool noNative = false;  // the build registers no AActor::execTrace at all
};
LineCheckResult FindLineCheck(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, const cameraunlock::memory::CodeMap& code);
// Empty when `check.seed` seeds the 1.0 of FCheckResult::Time once, past
// Normal; otherwise why not, to follow the line check's description.
std::string CheckSeed(const LineCheck& check);

// What moves a Scaleform display object a UGFxObject wraps, for a 32-bit build
// whose GFxObject script natives are stripped (BioShock Infinite registers only
// ActionScriptVoid). Every function is found by its code shape, all thiscall:
// UGFxObject::SetPosition(float x, float y) and GetPosition(float*, float*),
// the two functions that build a Scaleform DisplayInfo on the stack (its
// constructor called twice, for its two matrices), test the wrapped GFx value
// for a display object (type & 0x8f == 8) and pop 8; SetPosition sets the
// DisplayInfo's flags to 3 (x and y), GetPosition returns 1. GetPosition's
// third call is GetDisplayInfo, whose first call resolves the value's handle
// to its display character (handle in ecx, the movie root pushed), and whose
// calls followed by the DisplayInfo flags 0x1000 and 0x2000 fetch the
// character's projection and view matrices (inherit flag pushed, ret 4). The
// world matrix is the one function that recurses through the parent link
// those two walk, copies a 4x4 matrix and pops 4.
// After bioshock-infinite-headtracking src/game_crosshair.cpp:18-24,112-145
// and its notes, "2026-09-09 stock reticle replacement".
struct GfxFunctions {
    std::uintptr_t setPosition = 0, getPosition = 0;
    std::uintptr_t resolveCharacter = 0;
    std::uintptr_t worldMatrix = 0, viewMatrix = 0, projectionMatrix = 0;
    // The GFx value in a UGFxObject: {interface, type, handle}; the
    // interface's first word is the movie root.
    std::int32_t valueOffset = 0;
    // A display character's parent.
    std::int32_t parentOffset = 0;
};
struct GfxResult {
    std::optional<GfxFunctions> found;
    std::string why;
};

#if !defined(_WIN64)
// For a 32-bit build with no AActor::execTrace (BioShock Infinite): the line
// check USeqAct_Trace::Activated makes, found among the functions of
// `vtable`, a live SeqAct_Trace's: the one direct call with GWorld in ecx
// handed a stack FCheckResult, End, Start and Params block, popping seven
// arguments. FCheckResult::Location is read from Activated measuring the hit's
// distance from Start; Normal is the FVector after it.
LineCheckResult FindTraceActionLineCheck(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, std::uintptr_t vtable);

// The bytes the thiscall function `fn` pops on return, when all its returns
// agree. UObject::ProcessEvent pops its three arguments in most builds;
// Aliens: Colonial Marines' takes two more and pops 20.
std::optional<std::uint32_t> ReturnPops(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, std::uintptr_t fn);

GfxResult FindGfxPosition(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module);

// Where a UGFxMoviePlayer keeps the Scaleform movie every ActionScript call
// is made on, and the movie's Invoke(const char* method, GFxValue* result,
// const GFxValue* args, unsigned count), the one door every call from the game
// into its Flash passes (Arkham City's HUD places its gadget reticle through
// it). Found from execActionScriptVoid, the native of
// GFxMoviePlayer.ActionScriptVoid: it loads the movie's holder from the player
// (mov r, [ecx+movieAt]), takes the movie at holder + viewAt (add r, viewAt)
// and hands it to a helper that calls the movie's vtable at invokeSlot with
// the movie in ecx and four arguments pushed.
// After arkham-city-headtracking src/hud_movie.cpp:22-33.
struct GfxInvoke {
    std::int32_t movieAt = 0, viewAt = 0, invokeSlot = 0;
    std::uintptr_t helper = 0;
};
struct GfxInvokeResult {
    std::optional<GfxInvoke> found;
    std::string why;
};
GfxInvokeResult FindGfxInvoke(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, std::uintptr_t actionScriptVoid);

// A Scaleform value as the game's Scaleform lays it out: its kind in the dword
// at `type`, of which `mask` keeps the kind, a number (kind `numberKind`) kept
// as a double at `number`, and `size` bytes from one value to the next in an
// array, as Invoke is handed its arguments. Found from Scaleform's own code:
// the one switch on a value's kind, read from a dword of the value and masked,
// through a jump table, with a case that loads a double from the value onto
// the x87 (Arkham City: kind at +4, mask 0x8F, the double at +8). The size
// comes from the callers of the function holding it that hand it each value of
// an array in a loop, stepping the pointer they push by the size (16 there).
constexpr std::int32_t kMaxGfxValueBytes = 0x40;
struct GfxValue {
    std::int32_t type = 0, number = 0, size = 0;
    std::uint32_t mask = 0, numberKind = 0;
    std::uintptr_t kindSwitch = 0;  // the switch's jump
};
struct GfxValueResult {
    std::optional<GfxValue> found;
    std::string why;
};
GfxValueResult FindGfxValue(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module);
#endif

// FSceneView::DeprojectFVector2D(const FVector2D& screen, FVector& origin,
// FVector& direction), as UCanvas::execDeProject calls it: the one direct call
// made with the canvas's SceneView, the Canvas property at `sceneViewOffset`,
// in rcx (ecx). The canvas's SceneView is the view the frame is drawn from, so
// a script that turns a screen point into a world ray through Canvas.DeProject
// (Dungeon Defenders' HUD builds its aim ray that way) gets the tracked view.
// `returnTo` is the instruction after the call, which tells that caller from
// the engine's own.
struct CanvasDeproject {
    std::uintptr_t fn = 0;
    std::uintptr_t returnTo = 0;
};
struct CanvasDeprojectResult {
    std::optional<CanvasDeproject> found;
    std::string why;
    bool retry = false;  // the native table is not filled in yet
};
CanvasDeprojectResult FindCanvasDeproject(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, const cameraunlock::memory::CodeMap& code,
                                          std::int32_t sceneViewOffset);

// A script native's exec, exec(UObject* this, FFrame& stack, void* result),
// and where the FFrame keeps Code, the script's next bytecode: the first byte
// the native reads (movzx r, byte [r]) is through a register loaded from
// [stack + frameCode]. Object sits one pointer before Code and Node, the
// script function running, one before that (Dungeon Defenders: Code +0x24
// Win64, +0x18 Win32).
struct ScriptNative {
    std::uintptr_t fn = 0;
    std::int32_t frameCode = 0;
};
struct ScriptNativeResult {
    std::optional<ScriptNative> found;
    std::string why;
    bool retry = false;  // the native table is not filled in yet
};
ScriptNativeResult FindScriptNative(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, const cameraunlock::memory::CodeMap& code,
                                    const std::string& name);

#if defined(_WIN64)
// A native's exec reads its arguments off the script frame and calls the C++
// method through the object's own vtable (Borderlands' WillowWeapon exec of
// DrawWeaponCrosshair: `mov rax, [rdi]; call [rax+0x8a0]`, rdi the object).
// The byte offset of that one vtable call, which the game's native code calls
// the method through as well. Only an exec reading one argument off the frame
// and handing that to the method is taken: a pointer in rdx, with no floating
// point anywhere, or a float in xmm1 (Thief's AThiefCamera exec of Update:
// `movss xmm1, [rsp+0x30]; call [rax+0x8c0]`), with no floating point but
// zeroing the argument's stack slot before it is read.
struct ExecVirtualResult {
    std::optional<std::uint32_t> slot;
    enum class Argument { Pointer, Float } argument = Argument::Pointer;
    std::string why;
};
ExecVirtualResult FindExecVirtual(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& code, std::uintptr_t exec);

// The one function of the module whose code takes the address of `text`, a
// whole string in constant data, ASCII or UTF-16, with a RIP-relative lea
// (Mass Effect 1's reticule handler update, the only code naming the
// ActionScript method "reticuleManager.updateCombatReticule" it invokes).
struct TextUserResult {
    std::uintptr_t fn = 0;
    std::string why;
};
TextUserResult FindTextUser(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, const cameraunlock::memory::CodeMap& code, const std::string& text);
#endif

// TRACE_World, the flags execTrace builds for a trace that leaves actors out.
inline constexpr std::uint32_t kTraceWorld = 0x2086;

}  // namespace uht::ue3
