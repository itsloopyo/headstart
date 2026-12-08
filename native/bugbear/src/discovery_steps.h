// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <set>
#include <string>
#include <vector>

#include "discovery.h"

// What every discovery step stands on: the image, its cross references, where
// a failure's reason goes, and the questions the steps ask of the code. The
// pipeline, value and driver rig steps each build on this in their own file.
// The anchors are wreckfest-2-headtracking's (src/builds/runtime_discovery.cpp,
// its notes, "Runtime discovery"), where each was checked against the shipped
// exe and the hooks ran in game on what they found. Wreckfest's own shapes (the
// cameras held by pointer, the teardown flag, a resume named twice) find the
// offsets wreckfest-headtracking measured in game for its Steam build.
namespace uht::bugbear::detail {

struct Steps {
    const Image& img;
    const Analysis& an;
    Fail& fail;

    // The rel32 references to `target`, refused when the raw bytes of .text
    // hold more of them than were decoded.
    bool CallsTo(std::uint32_t target, const char* what, std::vector<Ref>& out);

    static bool IsJmp(const cameraunlock::memory::Insn& in) { return in.relative && (in.opcode == 0xE9 || in.opcode == 0xEB); }
    // jmp through a register or memory, near (FF /4) or far (FF /5).
    static bool IsIndirectJmp(const cameraunlock::memory::Insn& in) { return in.opcode == 0xFF && in.has_modrm && ((in.reg & 7) == 4 || (in.reg & 7) == 5); }

    // At the start of each instruction of an.Body(fn), whether `reg` holds on
    // every path from the entry what one of the instructions at `sources` left
    // there, or with `fromEntry`, what it held as the function was entered.
    // Paths run through fall-through, relative jumps and, from a jump through
    // a register, the cases of the jump table read into that register just
    // ahead of it; a trap (int3, ud2, int 29h) ends one, as does a jump to
    // another function, and code no path reaches holds nothing. Any other jump
    // through a register, a jump through memory with an index and a far jump
    // may land on any instruction, so what they hold reaches all of them;
    // xbegin is taken the same way rather than followed to its fallback. A jump into an
    // instruction, into a table, or out of a leaf's decode other than to a
    // function runs code that was not decoded, as does a function whose decode
    // does not cover its chunks, so nothing is held anywhere then. Exception
    // dispatch is not followed.
    std::vector<bool> Held(std::uint32_t fn, int reg, const std::set<std::uint32_t>& sources, bool fromEntry = false) const;

    // [base + disp] with a real base register, positive displacement and no
    // index: a field of an object.
    static bool IsField(const cameraunlock::memory::Insn& in) {
        return in.HasMemory() && in.index == cameraunlock::memory::Insn::kNone && in.base >= 0 && in.base != insn::kRsp && in.base != cameraunlock::memory::Insn::kRip && in.disp > 0;
    }

    // The store of rax on the straight path from the call at body[i], through
    // unconditional jumps (past the one that merges an allocation's failed
    // path back in), while rax still holds what the call returned; null when
    // `accept` takes none, or the path branches, returns or leaves first.
    static const cameraunlock::memory::Insn* ResultStore(const Insns& body, std::size_t i, bool (*accept)(const cameraunlock::memory::Insn&));

    // At each instruction of `fn`, whether `reg` holds the copy of `this`
    // the function makes on entry.
    std::vector<bool> ThisIn(std::uint32_t fn, int reg);

    // The registers a function with unwind data copies `this` into in its
    // entry chunk, before the first call, branch or return, while rcx still
    // holds it, each with the RVA of its copy.
    std::map<int, std::uint32_t> RcxCopies(std::uint32_t fn);

    // The instruction of `fn`'s decode that covers `at`, or null when `at`
    // lies past where the decode of its chunk stopped.
    const cameraunlock::memory::Insn* Covering(std::uint32_t fn, std::uint32_t at) const;

    // The instruction at `at` in .text, decoded from the raw bytes.
    bool DecodeText(std::uint32_t at, cameraunlock::memory::Insn& in) const {
        const Section& text = img.Text();
        return text.Contains(at) && cameraunlock::memory::DecodeX64(img.At(at), text.rva + text.size - at, at, in);
    }

    // The one static the callers of `ctors` store what they construct into,
    // and the one allocation size each makes for it.
    bool CtorStatic(const std::string& what, const std::set<std::uint32_t>& ctors, std::uint32_t& out, std::uint32_t& size);
};

}  // namespace uht::bugbear::detail
