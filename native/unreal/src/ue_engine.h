// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <unordered_set>
#include <vector>

#include <cameraunlock/unreal/ue_reflection.h>

// The engine functions the view hook needs, found through reflection and the
// unwind table rather than byte patterns tied to one compiler build.
namespace uht::ue {

namespace cu = ::cameraunlock::unreal;

// FMinimalViewInfo's Location, Rotation and FOV offsets, from its own reflection.
struct ViewInfoLayout {
    std::int32_t location = 0, rotation = 0, fov = 0;
};
std::optional<ViewInfoLayout> FindViewInfoLayout(const cu::Reflection& refl);

constexpr std::size_t kMaxVtable = 0x400;

// The functions a vtable in the module holds, up to the first entry that is not
// code of the module or `max` of them.
std::vector<std::uintptr_t> VtableEntries(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, std::uintptr_t vt,
                                          std::size_t max = kMaxVtable);

// A virtual call on a LocalPlayer's PlayerController with a view's Location in
// RDX and Rotation in R8: mov rcx,[reg+PlayerController]; lea r8,[reg+Rotation];
// call [rax+slot]. ULocalPlayer::GetViewPoint makes one through GetPlayerViewPoint,
// whether or not the build makes GetViewPoint virtual (4.12 does not).
struct ViewCall {
    std::uintptr_t function;
    std::uint32_t slot;
};
std::vector<ViewCall> FindViewCalls(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& code, const cameraunlock::memory::ModuleMap& module,
                                    std::int32_t playerController, std::int32_t rotation);

// The vtable byte offset of AController::GetPlayerViewPoint, from the first of
// these a build allows: the native thunk of its reflected UFunction, which
// ends by calling the virtual; the function that formats its NaN diagnostics;
// or the slot most view calls use. 0 with `why`; `notLoaded` is set when a
// class default it reads is not created yet.
std::size_t FindGetPlayerViewPointSlot(const cu::Reflection& refl, const cameraunlock::memory::CodeMap& code, const cameraunlock::memory::ModuleMap& module,
                                       const std::vector<ViewCall>& viewCalls, std::string& why, bool& notLoaded);

// The distinct GetPlayerViewPoint implementations live player controllers and
// controller classes use, read out of their vtables at `slot`.
std::unordered_set<std::uintptr_t> GetPlayerViewPointTargets(const cu::Reflection& refl, const cameraunlock::memory::ModuleMap& module,
                                                             std::size_t slot);

// The GetPlayerViewPoint implementations the class defaults of `playerController`
// and its subclasses hold at `slot`. A class default lives as long as its class,
// where a live controller can be part way through destruction with its vtable
// already set back to a base class's, whose `slot` may be past its end.
std::unordered_set<std::uintptr_t> GetPlayerViewPointDefaults(const cu::Reflection& refl, const cameraunlock::memory::ModuleMap& module,
                                                              std::uintptr_t playerController, std::size_t slot);

// The vtable entries (their addresses) that hold `target` at `slot`, across the
// vtables of every instance and class default of `playerController` and its subclasses.
std::unordered_set<std::uintptr_t> GetPlayerViewPointEntries(const cu::Reflection& refl, std::uintptr_t playerController,
                                                             std::size_t slot, std::uintptr_t target);

// The vtable entries (their addresses) that hold `target` at the slot it has in
// UObject's own vtable, across the vtables of every object loaded, class
// defaults included: ProcessEvent's, for a detour where MinHook finds no
// memory near it. Throws when UObject's own vtable does not hold `target`.
std::unordered_set<std::uintptr_t> ObjectVtableEntries(const cu::Reflection& refl, const cameraunlock::memory::ModuleMap& module,
                                                       std::uintptr_t target);

// The live objects of `cls` and its subclasses, class defaults left out.
std::vector<std::uintptr_t> LiveInstancesOf(const cu::Reflection& refl, std::uintptr_t cls);

// The vtable entries of `objects` that hold `function` in a vtable brought by a
// base other than the first, as UGameViewportClient's FViewportClient brings
// Draw: each such vtable's pointer sits in the object past its first eight
// bytes. `target` is what the entries hold, `offset` the vtable pointer's place
// in the object and `slot` the entry's byte offset in it. None when no object
// has such a vtable that holds `function` in its first `span` bytes: nothing says
// where a vtable ends, and the next one lies right behind it.
struct BaseVirtual {
    std::uintptr_t target = 0;
    std::size_t offset = 0;
    std::size_t slot = 0;
    std::unordered_set<std::uintptr_t> entries;
};
std::optional<BaseVirtual> FindBaseVirtual(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& code, const cameraunlock::memory::ModuleMap& module,
                                           const std::vector<std::uintptr_t>& objects, std::uintptr_t function, std::size_t span);

// What the vtables of `objects` hold where the one of an object of their base class holds `base`. None where they hold
// no function there.
std::optional<BaseVirtual> OverrideOf(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module,
                                      const std::vector<std::uintptr_t>& objects, const BaseVirtual& base);

// The start of every function in the vtable of any LocalPlayer (class default
// objects and live instances, the game's subclasses included).
std::unordered_set<std::uintptr_t> LocalPlayerFunctions(const cu::Reflection& refl, const cameraunlock::memory::CodeMap& code,
                                                        const cameraunlock::memory::ModuleMap& module);

// The start of every function in the vtables of `cls`'s class default object
// and its live instances (a subclass's own included). With `ownOnly`, less the
// ones the vtable of its super's objects holds too: those it inherits; none
// at all when no object of the super class (its default object) is loaded.
std::unordered_set<std::uintptr_t> ClassFunctions(const cu::Reflection& refl, const cameraunlock::memory::CodeMap& code, const cameraunlock::memory::ModuleMap& module,
                                                  std::uintptr_t cls, bool ownOnly = false);

// The one function in `vtable` that hands back a struct through the pointer
// its caller passes (mov rax, rdx) and, within 64 bytes, holds every one of
// `offsets` (the fields it reads, as displacements or immediates). 0 with `why`
// when none does or more than one does.
std::uintptr_t FindStructGetter(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& code, const cameraunlock::memory::ModuleMap& module, std::uintptr_t vtable,
                                const std::vector<std::int32_t>& offsets, std::string& why);

// GNearClippingPlane, the engine's near clip in cm: the one float global the
// handler of the r.SetNearClipPlane console command stores. 0 with `why`.
std::uintptr_t FindNearClippingPlane(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& code, const cameraunlock::memory::ModuleMap& module, std::string& why);

// The direct calls (E8) and tail jumps (E9 out of the function) a native
// thunk's instructions in `bytes`, laid at `begin`, make with RCX holding the
// object the thunk runs on: RCX as it came in, or copied back from a register
// it was moved to with `mov r64, r64` (a call keeps only the callee-saved
// ones). The thunk's calls into FFrame take the frame in RCX instead, so what
// is left is the function the thunk wraps. Absolute targets. 64-bit code.
std::set<std::uintptr_t> ThisCalls(const std::vector<std::uint8_t>& bytes, std::uintptr_t begin);

// ThisCalls of a native thunk's first part that are functions of the game's.
std::set<std::uintptr_t> ThisCallsOf(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& code, const cameraunlock::memory::ModuleMap& module,
                                     std::uintptr_t thunk);

// The property that describes what is in the array `array`, or 0. UE 5.7 keeps the array's own flags before it.
std::uintptr_t ArrayInner(const cameraunlock::unreal::Reflection& refl, cameraunlock::unreal::Field array);

// Where the calls (E8) and the jumps (E9) in `bytes`, laid at `begin`, go. 64-bit code.
std::set<std::uintptr_t> DirectCalls(const std::vector<std::uint8_t>& bytes, std::uintptr_t begin);

// Those of `function` that are functions of the game's, less itself.
std::set<std::uintptr_t> DirectCallsOf(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& code,
                                       const cameraunlock::memory::ModuleMap& module, std::uintptr_t function);

// The functions in `bytes`, laid at `begin`, that answer an object of which the virtual function at `offset` of its
// vtable is called next. 64-bit code.
std::set<std::uintptr_t> GettersOf(const std::vector<std::uint8_t>& bytes, std::uintptr_t begin, std::uint8_t offset);

// The first address that code in `bytes`, laid at `begin`, loads a 64-bit register from, or 0 where a call or a jump comes
// first. 64-bit code.
std::uintptr_t FirstGlobal(const std::vector<std::uint8_t>& bytes, std::uintptr_t begin);

// The functions that `function` calls at `offset` of a vtable, on an object that one of the game's functions has just
// answered from a global it keeps it in: how the engine asks one of its modules for something.
std::set<std::uintptr_t> CallsOnGlobals(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& code,
                                        const cameraunlock::memory::ModuleMap& module, std::uintptr_t function, std::uint8_t offset);

// Where in an object code in `bytes` deletes what the object holds, through the vtable of each: if (p) delete p. 64-bit code.
std::set<std::size_t> FieldsDeleted(const std::vector<std::uint8_t>& bytes);

// Where an engine's frame holds the upscalers it was given, which it deletes at its end: three fields side by side in Unreal
// 5.4 to 5.7, and one more in 5.8. `draw` is the function that has the frame on its stack. Empty where it calls none that
// deletes such fields, or two that do not delete the same.
std::set<std::size_t> UpscalersOfFrame(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& code,
                                       const cameraunlock::memory::ModuleMap& module, std::uintptr_t draw);

// The one function in the game's code a reflected native function's thunk
// `thunk` calls on its object, less `helpers` (what other natives' thunks of
// the class also call on theirs: a check every one runs). 0 with `why`.
std::uintptr_t FindThisCall(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& code, const cameraunlock::memory::ModuleMap& module, std::uintptr_t thunk,
                            const std::set<std::uintptr_t>& helpers, std::string& why);

}  // namespace uht::ue
