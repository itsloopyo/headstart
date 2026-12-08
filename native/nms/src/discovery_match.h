// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include <cameraunlock/memory/pe_image.h>
#include <cameraunlock/memory/x86_decode.h>

#include "discovery.h"

// The code shapes discovery reads its values off, each over instructions
// already decoded, so the tests can drive them with instructions of their own.
namespace uht::nms::discover {

using cameraunlock::memory::Insn;
using cameraunlock::memory::pe::Section;

// mov r64, r64, in either encoding.
bool IsMovRegToReg64(const Insn& in, int& dst, int& src);

// A field an MXML reader reads: its place in the struct and the reader of its
// type that is called for it.
using Field = std::pair<std::int64_t, std::uint32_t>;

// The fields an MXML reader reads, by the RVA of the name it reads each from.
// A reader is handed its struct in rcx; for each field it points rcx into the
// struct (lea rcx, [S + field], mov rcx, S, or add rcx, field while rcx still
// holds the struct), r8 at the field's name (lea r8, [rip + name]), and calls
// or jumps to the reader of the field's type:
//     lea r8, [rip + "PositionX"]; mov rdx, node; lea rcx, [rdi + 0x2c]; call readFloat
// A name read into more than one place has each. Where the code does not run
// on from the instruction before (a return, a jump, the start of another
// chunk), nothing is known of rcx or r8, nor of which registers hold the struct.
std::map<std::uint32_t, std::set<Field>> ReaderFields(const std::vector<Insn>& code);

// Whether the function whose code is `from` hands the struct it was given in
// rcx on to `to`, in rcx, wherever it calls or jumps to it, and does so at
// least once. An MXML struct field is read by a function that finds the
// field's node and then reads the struct in it, as the element data's reader
// does its Layout.
bool PassesOn(const std::vector<Insn>& from, std::uint32_t to);

// The function the HUD looks a child up by, from `code`, which starts at the
// instruction that loads the child's name (`name`): the first call made with
// rcx at lea rcx, [hud + gui] must also have rdx at the name: lea rdx,
// [rip + name], a pointer to where the loaded name was stored, or what a call
// handed that pointer returned (the id the name is turned into):
//     movdqa xmm1, [rip + name]; movups [rbp - 0x50], xmm1; lea rdx, [rbp - 0x50]
//     ... lea rcx, [rbx + gui]; call lookup
//     movdqa xmm0, [rip + name]; lea rdx, [rbp - 0x50]; movdqu [rbp - 0x50], xmm0; call toId
//     mov rdx, rax; lea rcx, [rbx + gui]; call lookup
// Nothing when that call has anything else in rdx, or there is no such call.
std::optional<std::uint32_t> LookupCall(const std::vector<Insn>& code, std::uint32_t name, std::uint32_t gui);

struct Children {
    std::uint32_t count, array, data;
};
// The lookup walks the element's children: it reads their count and array
// through the element, loads each child from the array by an index it counts
// up to the count, loads the child's data block and reads the 16-character
// name in it as two qwords:
//     mov esi, [this + count]; ... mov r11, [this + array]; mov rcx, [r11 + rbx*8]
//     ... mov rdx, [rcx + data]; mov rcx, [rdx + name + 8]; xor rcx, [rdx + name]
//     ... inc rbx; cmp rbx, rsi; jb
std::optional<Children> ChildrenOf(const std::vector<Insn>& lookup, std::int64_t name, std::string& why);

// The render size in a function handed the graphics manager in rcx: it reads
// two ints through it as floats and divides the one by the other, width by
// height:
//     cvtsi2ss xmmA, dword [rcx + width]; cvtsi2ss xmmB, dword [rcx + height] ... divss xmmA, xmmB
// The functions it calls with the manager still in rcx go in `handed`.
void DividedSizes(const std::vector<Insn>& code, std::set<std::pair<std::uint32_t, std::uint32_t>>& out, std::set<std::uint32_t>* handed);

// The state machine's slot read where the code names "FSM_NOSTATE" at
// code[at]: the nearest load before it from `data` whose register is tested
// for null, untouched in between, with a conditional jump straight after the
// test. The test may come before the name's load or after it:
//     mov rax, [rip + slot]; test rax, rax; jne named; movups xmm0, [rip + "FSM_NOSTATE"]
//     mov rax, [rip + slot]; mov rcx, [rip + "FSM_NOSTATE"]; ... test rax, rax; jne named
std::optional<std::uint32_t> StateSlotRead(const std::vector<Insn>& code, std::size_t at, const Section& data);

// The field the FOV scale is multiplied by where code[at] loads it:
//     movss xmmA, [rip + scale]; ... mulss xmmA, [reg + field]
// within a few instructions and with xmmA untouched in between; nothing when
// it is multiplied by anything else first.
std::optional<std::int64_t> FovFieldBeside(const std::vector<Insn>& code, std::size_t at);

// The canvas rule in the toolkit's render, `render` its code from its first
// instruction, `globals` the RVA of the pointer to the globals block. Between
// the gui's arrival in rcx (kept in another register) and the size function's
// call:
//     mov gui, rcx ... mov rcx, [rip + globals]
//     cmp byte [gui + customFlag], r ; je ; movsd xmm0, [gui + customSize]
//     movzx r32, byte [gui + screenFlag]
//     add rcx, sizeArg; lea rdx, [rsp + d]; call sizeFn
//     mov dword [rsp + d], fixedWidth; mov dword [rsp + d + 4], fixedHeight
// Nothing, with the reason, when any part is missing or there is more than one.
std::optional<CanvasRule> CanvasRuleOf(const std::vector<Insn>& render, std::uint32_t globals, std::string& why);

// How many functions count for `mine` and how many for every other field
// together, from the functions that count for each field.
struct FieldVotes {
    std::size_t mine = 0, others = 0;
};
FieldVotes CountFieldVotes(const std::map<std::int64_t, std::set<std::uint32_t>>& by, std::uint32_t mine);

}  // namespace uht::nms::discover
