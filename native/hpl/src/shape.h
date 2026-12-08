// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "code.h"
#include "discover.h"

// The instruction shapes both HPL generations' discovery reads code by
// (discover1.cpp for HPL1, discover2.cpp for HPL2), and the parts of the
// engine they share: the scene's place in the engine, the main loop's calls on
// it, cCamera's view builder and the player's active flag.
namespace uht::hpl::found::shape {

using code::Insn;

std::string Hex(std::uintptr_t v);
[[noreturn]] void Fail(const std::string& what);

// [reg + disp] off a register other than esp and ebp, with no index.
bool Own(const Insn& in);
// [self + disp], with no index: a member of the object a function keeps in
// `self`, which may be ebp.
bool Member(const Insn& in, int self);
// mov r32, [abs]: the address, with the register loaded in `reg`.
std::optional<std::uintptr_t> LoadAbs(const Insn& in, int& reg);
// mov r32, [base + disp]: the register loaded, or -1.
int LoadFrom(const Insn& in, int base, std::int32_t& disp);
// mov ecx, r32 (either encoding): the source register, or -1.
int MovToEcx(const Insn& in);
// A jcc's condition, the low four bits of its opcode in either form (7x or 0F 8x): 4 je, 5 jne.
inline unsigned Condition(const Insn& in) { return (in.map == 1 ? in.opcode2 : in.opcode) & 0x0Fu; }
bool X87(const Insn& in);
bool FldM32(const Insn& in);
bool FstpM32(const Insn& in);
// cmp byte [r + disp], 0
bool CmpByteZero(const Insn& in);

std::uintptr_t OneNaming(const code::Code& c, const char* text);
// The instructions from `at` on, at most `n`, stopping at a return.
std::vector<Insn> From(std::uintptr_t at, std::size_t n);
// A NUL-terminated string at `at` in .rdata or .data, up to `max` characters; empty when none.
std::string ReadText(const code::Code& c, std::uintptr_t at, std::size_t max = 200);
// Whether the function's first return is a plain ret, which a function with
// no arguments makes under __stdcall; ret N pops arguments it was given.
bool PopsNoArguments(std::uintptr_t function);
// The start of the function `at` is in, for one that no direct call or
// vtable reaches: back to the int3 padding before it, or the nearest function
// known to start before it.
std::uintptr_t StartOf(const code::Code& c, std::uintptr_t at);
// The register a function keeps its this in: ecx, or the one it moves ecx to
// first, within its first `opening` instructions.
int ThisRegister(const std::vector<Insn>& body, std::size_t opening = 12);
// A lazy-rebuild byte tested in a function's opening: `cmp byte [this + x], 0`,
// or `mov r8, byte [this + x]; test r8, r8`.
std::optional<std::int32_t> DirtyByte(const std::vector<Insn>& body, int self);
// cCamera's view builder, by its shape: it tests its view byte, then takes
// the position (three floats) and three angles, each loaded and negated
// (fld; fchs) in the order the view is built: yaw, pitch, roll. Fills the
// position, the angles, the rotate mode and the view byte.
bool ReadView(const code::Code& c, std::uintptr_t f, CameraLayout& out);
// The camera's move byte, which UpdateMoveMatrix tests before it builds the
// matrix the camera's Move* functions walk along from the yaw.
std::int32_t MoveByte(const code::Code& c, const CameraLayout& k);
// The scene's offset in the engine: the store of what the virtual call after
// " Creating scene module" returns.
std::int32_t SceneOffset(const code::Code& c);
// The main loop's calls on the scene, in order: the direct calls whose this is
// the scene, loaded off the engine just before.
std::vector<std::uintptr_t> SceneCalls(const code::Code& c, std::int32_t scene);
// The player's "is active" byte, from the member function the game's
// SetPlayerActive script function hands on to.
Part<PlayerActive> FindActive(const code::Code& c, const std::map<std::string, ScriptFunction>& scripts);
// The functions whose code calls `dll`'s `name` through its import slot.
std::vector<std::uintptr_t> CallersOfImport(const code::Code& c, const std::string& dll, const std::string& name);
// The global object and the player's offset in it, from the start of
// GetPlayerHealth: mov r, [base]; mov r2, [r + player].
void BaseAndPlayer(const ScriptFunction& health, Core& core);
const ScriptFunction& Script(const std::map<std::string, ScriptFunction>& scripts, const char* name);

// iEntity3D::SetMatrix, by its shape in both generations: within its opening
// it copies sixteen dwords from its argument into a member of its own (lea
// edi, [this + local]; mov ecx, 16; rep movsd), then calls or jumps on to
// mark the transform updated. The local matrix's offset, or nothing.
std::optional<std::int32_t> SetMatrixLocal(std::uintptr_t f);

// The rest of discovery for an HPL1 game, whose main loop makes `calls` on
// the scene: its UpdateRenderList, then its Render.
Found DiscoverHpl1(const code::Code& c, const std::vector<std::uintptr_t>& calls);
// The rest of discovery for an HPL2 game, whose main loop calls `render` on
// the scene.
Found DiscoverHpl2(const code::Code& c, std::uintptr_t render);

}  // namespace uht::hpl::found::shape
