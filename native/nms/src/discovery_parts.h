// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "discovery.h"
#include <cameraunlock/memory/x86_decode.h>

// What discovery's steps share: reading the image, walking its code and the
// unwind table, and the steps Resolve runs in order. Only discovery*.cpp
// include this.
namespace uht::nms::discover {

using cameraunlock::memory::Insn;
using cameraunlock::memory::pe::Section;
namespace insn = cameraunlock::memory::x64::insn;

using insn::kRax;
using insn::kRcx;
using insn::kRdx;

std::string Format(const char* fmt, ...);

std::uint64_t U64(const Image& img, std::uint32_t rva);
std::int32_t I32(const Image& img, std::uint32_t rva);

// Where a RIP-relative operand points: the instruction at `at` is `len` bytes
// long and holds its 32-bit displacement `dispAt` bytes in.
std::uint32_t RipTargetAt(const Image& img, std::uint32_t at, std::uint32_t dispAt, std::uint32_t len);

// The function in slot `i` of the vtable at `vtable`, or 0 when it is not code.
std::uint32_t Slot(const Image& img, std::uint32_t vtable, int i);
int SlotCount(const Image& img, std::uint32_t vtable);
bool Vtable(const Image& img, const std::string& cls, std::uint32_t& out, std::string& why);

// Up to `max` instructions from `rva`, stopping where the decoder cannot go on.
std::vector<Insn> Decode(const Image& img, std::uint32_t rva, int max);

// cmp byte [base + disp], imm
bool IsCmpByteMem(const Insn& in, int base);
// call qword [base + disp]
bool IsCallThrough(const Insn& in, int base);
// mov reg, [rip + d] into a 64-bit register, its target RVA.
bool RipLoad(const Insn& in, int dst, std::uint32_t& target);
// add reg, imm32 (81 /0) on a 64-bit register.
bool AddImm(const Insn& in, int reg, std::uint32_t& imm);

// The unwind table's chunks, each with its function's first chunk: the commit
// sits in a chunk of its own that starts mid function, and only the primary
// can be compared with a vtable slot (build_resolver.cpp PrimaryEntry).
struct Chunk {
    std::uint32_t begin, end, primary;
};
std::vector<Chunk> Chunks(const Image& img);

// The first chunk of the function `rva` is in, or 0 (the table is sorted).
std::uint32_t PrimaryAt(const std::vector<Chunk>& chunks, std::uint32_t rva);

// The chunk's instructions, up to its end or where the decoder stops.
std::vector<Insn> DecodeChunk(const Image& img, const Chunk& c);

// Every chunk of the function whose first chunk is `primary`, decoded, in
// address order.
std::vector<Insn> FunctionCode(const Image& img, const std::vector<Chunk>& chunks, std::uint32_t primary);

// Every place `text` is stored in the image's constant data as a whole
// string, a NUL before it and after it.
std::vector<std::uint32_t> Strings(const Image& img, const char* text);

// The instructions in the image's code that name each of `targets` by a
// RIP-relative operand, by target (`by`). Code the unwind table does not
// cover (leaf functions) is read as GapCode reads it. `unread` counts the bytes
// that could be such an operand past where the decoder stopped, and those in
// gap code that the decode does not land on as one.
struct Refs {
    std::map<std::uint32_t, std::vector<Insn>> by;
    std::size_t unread = 0;
};
Refs RefsTo(const Image& img, const std::vector<Chunk>& chunks, const std::vector<std::uint32_t>& targets);

// Code and where it starts.
struct Around {
    std::uint32_t start;
    std::vector<Insn> code;
};
// The code between the unwind table's chunks that holds `rva` (leaf
// functions, and whatever else sits between functions): decoded from the end
// of the chunk before, past the int3 that pads one function from the next, up
// to the chunk after, the end of .text or where the decoder stops.
Around GapCode(const Image& img, const std::vector<Chunk>& chunks, std::uint32_t rva);
// The function `rva` is in, from its first chunk, or the gap code around it.
Around CodeAround(const Image& img, const std::vector<Chunk>& chunks, std::uint32_t rva);

// The required steps (discovery_camera.cpp): each false with `why` set when
// the camera cannot be found.
bool FindLiveAccessors(const Image& img, std::map<int, Cameras>& out, std::string& why);
bool FindProjectionHelper(const Image& img, const std::map<int, Cameras>& live, Resolved& r, std::uint32_t& helper, std::string& why);
// The graphics manager's render size, from the projection helper whose movss
// is at `helper`; a note when it is not found.
void FindRenderSize(const Image& img, const std::vector<Chunk>& chunks, std::uint32_t helper, Resolved& r);
// Drops the projection helper's FOV field, with a note, unless the game's
// other reads of the FOV scale bear it out.
void ConfirmFovField(const Image& img, const std::vector<Chunk>& chunks, Resolved& r);
bool FindManager(const Image& img, const std::vector<Chunk>& chunks, std::uint32_t helper, const std::map<int, Cameras>& live,
                 int& liveSlot, Resolved& r, std::string& why);
bool FindCommits(const Image& img, const std::vector<Chunk>& chunks, Resolved& r, std::string& why);

// What the gates and the crosshair read of the game (discovery_state.cpp);
// each leaves its field empty and a note when it fails.
void FindMenuPage(const Image& img, Resolved& r);
void FindPlayers(const Image& img, Resolved& r);
void FindShip(const Image& img, Resolved& r);
void FindStates(const Image& img, Resolved& r);

// The NGui toolkit's element and data layout (discovery_ngui.cpp), from the
// crosshair gui's offset in the HUD; nothing with `why` set when any of it is
// not found.
std::optional<NGuiLayout> FindNGuiLayout(const Image& img, const std::vector<Chunk>& chunks, std::uint32_t gui, std::string& why);

// The application state machine's current state (discovery_state.cpp), or a note.
void FindStateSlot(const Image& img, const std::vector<Chunk>& chunks, Resolved& r);

// What the features hook (discovery_features.cpp); the same.
void FindCrosshair(const Image& img, const std::vector<Chunk>& chunks, Resolved& r);
void FindTorch(const Image& img, const std::vector<Chunk>& chunks, Resolved& r);
// The up the explorer walks on and the states with none (discovery_state.cpp),
// from the ship getter's player and the torch's up; a note when not found.
void FindWalking(const Image& img, const std::vector<Chunk>& chunks, Resolved& r);
void FindCullView(const Image& img, const std::vector<Chunk>& chunks, Resolved& r);

}  // namespace uht::nms::discover
