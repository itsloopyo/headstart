// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <functional>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include <cameraunlock/memory/x86_decode.h>

// What a 32-bit image's own code and RTTI say about it: where each instruction
// starts, who calls what, which instructions name a value, a class's vtable.
// Addresses are the image's own, as its code names them; its bytes are read
// where it lies (see SetCopyOffset).
namespace uht::lionhead::code {

struct Range {
    std::uintptr_t begin = 0, end = 0;
    bool Holds(std::uintptr_t a) const { return a >= begin && a < end; }
};

struct Image {
    std::uintptr_t base = 0;
    Range text, rdata, data;
};

// The image whose PE headers are at `base`, by its .text, .rdata and .data
// sections. Throws when one of them is missing.
Image FromHeaders(std::uintptr_t base);

// The instructions are core's 32-bit decoding of the image's bytes, at the
// image's own addresses.
using cameraunlock::memory::Insn;

inline std::uintptr_t Next(const Insn& in) { return in.rva + in.len; }
inline bool Call(const Insn& in) { return in.opcode == 0xE8; }
inline bool Jump(const Insn& in) { return in.opcode == 0xE9 || in.opcode == 0xEB; }
// jcc, short (70-7F) or near (0F 80-8F).
inline bool ConditionalJump(const Insn& in) {
    return (in.opcode >= 0x70 && in.opcode <= 0x7F) || (in.map == 1 && in.opcode2 >= 0x80 && in.opcode2 <= 0x8F);
}
// call r/m32 and jmp r/m32 (FF /2 and FF /4), through a register or memory.
inline bool IndirectCall(const Insn& in) { return in.opcode == 0xFF && in.has_modrm && in.reg == 2; }
inline bool IndirectJump(const Insn& in) { return in.opcode == 0xFF && in.has_modrm && in.reg == 4; }
inline bool Ret(const Insn& in) { return in.opcode == 0xC3 || in.opcode == 0xC2; }
inline bool Int3(const Insn& in) { return in.opcode == 0xCC; }

enum Reg { kEax = 0, kEcx, kEdx, kEbx, kEsp, kEbp, kEsi, kEdi };

// The instruction at `at`; nothing where the decoder refuses its bytes.
std::optional<Insn> Decode(std::uintptr_t at);

// Whether `in` may change register `r`. A call changes eax, ecx and edx; the
// moves of esp by push, pop and call are not counted.
bool Writes(const Insn& in, int r);

// An index over one image's code.
class Code {
public:
    explicit Code(const Image& image);

    const Image& image() const { return image_; }

    bool Starts(std::uintptr_t at) const;
    // The instruction before the one at `at`; nothing when none that decodes starts in the 15 bytes before it.
    std::optional<Insn> Previous(std::uintptr_t at) const;
    // The `n` instructions before the one at `at`, nearest last; fewer when the code runs out.
    std::vector<Insn> Before(std::uintptr_t at, std::size_t n) const;
    // Every instruction in .text, in order, with the ones before it: `window`
    // holds up to `depth` of them, the current one last.
    void Sweep(std::size_t depth, const std::function<void(std::span<const Insn> window)>& visit) const;
    // The direct calls (E8) to `target`, by the address of each call.
    std::vector<std::uintptr_t> CallsTo(std::uintptr_t target) const;
    // Every address some direct call goes to.
    const std::vector<std::uintptr_t>& CallTargets() const { return targets_; }
    // The instructions whose immediate or displacement is `value`.
    std::vector<std::uintptr_t> Naming(std::uint32_t value) const;
    // The start of the function `at` is in: the nearest address at or before
    // it that a direct call or a vtable goes to. 0 when none.
    std::uintptr_t FunctionOf(std::uintptr_t at) const;
    // A function's instructions in address order, from `start` to its first
    // run of int3 padding, the next function, or `limit` of them. None for a
    // start outside .text.
    std::vector<Insn> Body(std::uintptr_t start, std::size_t limit = 4000) const;
    // A jmp thunk followed to where it goes; anything else as it is.
    std::uintptr_t Through(std::uintptr_t function) const;
    // Every RTTI type descriptor with this type name (".?AVName@@").
    std::vector<std::uintptr_t> TypeDescriptors(const std::string& typeName) const;
    // Every vtable of the class with this RTTI type name (".?AVName@@") for
    // its complete object (offset 0).
    std::vector<std::uintptr_t> Vtables(const std::string& typeName) const;
    // A vtable's entries while they point into .text.
    std::vector<std::uintptr_t> Entries(std::uintptr_t vtable) const;
    // The import address table slot the loader fills with `name` from `dll`
    // (both as the image names them, the DLL's case aside); 0 when not imported.
    std::uintptr_t ImportSlot(const std::string& dll, const std::string& name) const;
    // Where the NUL-terminated string `text` is in .rdata and .data.
    std::vector<std::uintptr_t> Strings(const std::string& text) const;

private:
    Image image_;
    std::vector<std::uint8_t> starts_;  // a bit per byte of .text
    std::vector<std::uintptr_t> targets_;  // sorted, unique
    std::vector<std::uintptr_t> functions_;  // call targets and vtable entries, sorted, unique
    std::vector<std::pair<std::uintptr_t, std::uintptr_t>> calls_;  // (target, site), sorted
};

// Where the image's bytes lie less where its own code says they are: 0 in
// the game, where the image is at its own base; the offline scan reads a copy
// mapped wherever there was room.
void SetCopyOffset(std::intptr_t offset);
const void* Bytes(std::uintptr_t at);

std::uint32_t U32(std::uintptr_t at);

}  // namespace uht::lionhead::code
