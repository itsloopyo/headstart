// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <algorithm>
#include <cstring>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

#include "code_match.h"
#include "discover_steps.h"

namespace uht::nd::found {
namespace {

constexpr char kFreeSpaceCheck[] = "bool __cdecl CharacterWallHandIK::FreeSpaceCheck(const enum ArmIndex,const class SMath::Point &) const";
constexpr char kKickAim[] = "void __cdecl CameraControlStrafe::KickAimTargetPointJob(const class SMath::Point &,const class SMath::Vector &)";

std::uint64_t PointerAt(const Image& image, std::uint32_t rva) {
    if (!image.Has(rva, 8)) throw std::runtime_error("a table of virtual functions at " + Hex(rva) + " is outside the image");
    std::uint64_t v;
    std::memcpy(&v, image.Base() + rva, 8);
    return v;
}

}  // namespace

// CharacterWallHandIK::FreeSpaceCheck: clear (xor edx, edx; mov r8d, size; call), construct, set the table, open,
// then, past the filter's end, kick with its own name in r9; ready, wait, ready, close after.
void FindCastJob(const Image& image, Cast& c) {
    const std::uint32_t fn = OnlyFunctionNaming(image, kFreeSpaceCheck);
    const auto part = image.PartOf(fn);
    if (!part) throw std::runtime_error("CharacterWallHandIK::FreeSpaceCheck has no entry in the exception directory");
    const std::vector<Insn> code = image.DecodeRange(part->first, part->second);
    const auto fail = [&](const char* what) {
        return std::runtime_error("CharacterWallHandIK::FreeSpaceCheck (+" + Hex(fn) + ") does not " + what);
    };
    std::vector<std::size_t> calls;
    for (std::size_t k = 0; k < code.size(); ++k)
        if (IsCall(code[k])) calls.push_back(k);
    std::size_t clear = 0;
    for (; clear < calls.size(); ++clear) {
        const std::size_t k = calls[clear];
        const auto size = ImmediateIn(code, k, kR8);
        if (size && k >= 3 && std::any_of(code.begin() + (k - 3), code.begin() + k, [](const Insn& i) { return IsZeroing(i, kRdx); })) {
            c.bytes = *size;
            break;
        }
    }
    if (clear + 2 >= calls.size()) throw fail("clear a cast job before it builds one");
    c.construct = code[calls[clear + 1]].target;
    for (std::size_t k = calls[clear + 1] + 1; k < calls[clear + 2]; ++k)
        if (IsLea(code[k], code[k].reg) && code[k].IsRipRelative()) c.vtable = code[k].RipTarget();
    if (!c.vtable) throw fail("give the job a table of virtual functions");
    c.open = code[calls[clear + 2]].target;
    if (PointerAt(image, c.vtable + 0x10) != image.PointersAt() + c.open) throw fail("open the job through its table's third function");
    std::optional<std::size_t> kick;
    for (std::size_t n = clear + 3; n < calls.size(); ++n) {
        const auto name = RipArg(code, calls[n], kR9);
        if (name && image.Has(*name, sizeof(kFreeSpaceCheck)) && std::memcmp(image.Base() + *name, kFreeSpaceCheck, sizeof(kFreeSpaceCheck)) == 0) {
            kick = n;
            break;
        }
    }
    if (!kick || *kick + 4 >= calls.size()) throw fail("kick the job with its own name and wait for it");
    c.kick = code[calls[*kick]].target;
    if (PointerAt(image, c.vtable + 0x18) != image.PointersAt() + c.kick) throw fail("kick the job through its table's fourth function");
    c.filterDone = code[calls[*kick - 1]].target;
    if (c.filterDone == c.open || c.filterDone == c.construct) throw fail("end a filter between opening the job and kicking it");
    const std::uint32_t ready = code[calls[*kick + 1]].target;
    c.wait = code[calls[*kick + 2]].target;
    if (code[calls[*kick + 3]].target != ready) throw fail("ask whether the job is ready again after waiting");
    c.close = code[calls[*kick + 4]].target;
    if (c.close == ready || c.close == c.wait || c.close == c.kick) throw fail("close the job after reading it");
}

// The cast job's open: past its first call it stores the probes, the hit counts, a counter, the hits, the filters
// and its memory's end, in that order, into the job, sizing a probe by a shift and a hit by a shift after a multiply
// by the hits a probe may have.
void ReadOpen(const Image& image, Cast& c) {
    const auto part = image.PartOf(c.open);
    if (!part) throw std::runtime_error("the cast job's open (+" + Hex(c.open) + ") has no entry in the exception directory");
    const std::vector<Insn> code = image.DecodeRange(part->first, part->second);
    std::size_t k = 0;
    while (k < code.size() && !IsCall(code[k])) ++k;
    int job = -1;
    for (std::size_t j = 0; j < k; ++j)
        if (const auto to = MovDestination(code[j]); to && CopiedFrom(code[j], *to) == kRcx && IsNonVolatile(*to)) job = *to;
    std::vector<std::int64_t> stores;
    std::vector<std::uint8_t> shifts;
    bool multiplied = false;
    std::uint8_t hitShift = 0;
    for (++k; k < code.size() && !IsCall(code[k]); ++k) {
        const Insn& i = code[k];
        if (i.opcode == 0x89 && i.rex_w && i.IsMem(job)) stores.push_back(i.disp);
        if (i.opcode == 0x0F && i.map == 1 && i.opcode2 == 0xAF) multiplied = true;
        if (i.opcode == 0xC1 && i.reg == 4 && i.mod == 3 && i.has_imm) {
            shifts.push_back(static_cast<std::uint8_t>(i.imm));
            if (multiplied && !hitShift) hitShift = static_cast<std::uint8_t>(i.imm);
        }
    }
    if (job < 0 || stores.size() < 6 || shifts.empty() || !hitShift)
        throw std::runtime_error("the cast job's open (+" + Hex(c.open) + ") does not lay out its probes, counts, hits and filters");
    c.probes = static_cast<std::uint32_t>(stores[0]);
    c.hitCounts = static_cast<std::uint32_t>(stores[1]);
    c.hits = static_cast<std::uint32_t>(stores[3]);
    c.filters = static_cast<std::uint32_t>(stores[4]);
    c.filtersEnd = static_cast<std::uint32_t>(stores[5]);
    c.probeBytes = 1u << shifts[0];
    c.hitBytes = 1u << hitShift;
}

// CameraControlStrafe::KickAimTargetPointJob: it builds its settings, opens the cast job it keeps at camera + J
// through the table's open with its flags in r9d and its client at [rsp + 0x20], and writes the filter from its
// settings. Its readers (calls to wait from code that takes camera + J into a register) give the job's flags, the
// bits that say it was opened and that it ran, the probe count and the hit's fraction; every reader must agree.
void FindAimProbe(const Image& image, Cast& c) {
    const std::uint32_t fn = OnlyFunctionNaming(image, kKickAim);
    const auto part = image.PartOf(fn);
    if (!part) throw std::runtime_error("CameraControlStrafe::KickAimTargetPointJob has no entry in the exception directory");
    const std::vector<Insn> code = image.DecodeRange(part->first, part->second);
    const auto fail = [&](const char* what) {
        return std::runtime_error("CameraControlStrafe::KickAimTargetPointJob (+" + Hex(fn) + ") does not " + what);
    };
    std::optional<std::size_t> open;
    for (std::size_t k = 0; k < code.size() && !open; ++k)
        if (code[k].opcode == 0xFF && code[k].has_modrm && code[k].reg == 2 && code[k].HasMemory() && code[k].disp == 0x10 &&
            code[k].index == Insn::kNone && code[k].base != Insn::kRip)
            open = k;
    if (!open) throw fail("open its cast job through the job's table");
    const auto flags = ImmediateIn(code, *open, kR9);
    const auto client = ImmediateStoredAt(code, *open, 0x20);
    if (!flags || !client) throw fail("hand the open its flags and client");
    c.openFlags = *flags;
    c.client = *client;
    const auto arg = SetterOf(code, *open, kRcx);
    const auto held = arg ? CopiedFrom(code[*arg], kRcx) : std::nullopt;
    const auto lea = held ? SetterOf(code, *arg, *held) : std::nullopt;
    if (!lea || !IsLea(code[*lea], *held) || code[*lea].base == Insn::kRip || code[*lea].disp <= 0) throw fail("open a job it keeps inside the camera");
    const std::int64_t jobAt = code[*lea].disp;
    for (std::size_t k = 0; k < *open; ++k) {
        if (!IsCall(code[k])) continue;
        const auto calledPart = image.PartOf(code[k].target);
        if (!calledPart) continue;
        for (const Insn& i : image.DecodeRange(calledPart->first, calledPart->second)) {
            if (!IsCall(i) || i.target != c.filterDone) continue;
            if (c.settings && c.settings != code[k].target) throw fail("build one set of settings that end a filter");
            c.settings = code[k].target;
        }
    }
    if (!c.settings) throw fail("build its settings with a filter");
    // The settings are built on the stack (lea rcx, [rsp + S]) and read back as three broadcast floats, in the order
    // the probe takes them: how far ahead it starts, its length, its radius.
    std::optional<std::int64_t> settingsAt;
    for (std::size_t k = 0; k < *open + 40 && k < code.size(); ++k) {
        if (IsCall(code[k]) && code[k].target == c.settings) {
            const auto out = SetterOf(code, k, kRcx);
            if (out && IsLea(code[*out], kRcx) && code[*out].IsMem(kRsp)) settingsAt = code[*out].disp;
        }
        if (settingsAt && code[k].vex && code[k].map == 2 && code[k].opcode2 == 0x18 && code[k].IsMem(kRsp) && code[k].disp >= *settingsAt &&
            code[k].disp < *settingsAt + 0x10 && c.settingsFloats.size() < 3)
            c.settingsFloats.push_back(static_cast<std::uint32_t>(code[k].disp - *settingsAt));
    }
    if (c.settingsFloats.size() != 3) throw fail("read three numbers back from its settings");
    const auto settingsPart = image.PartOf(c.settings);
    if (!settingsPart) throw std::runtime_error("the aim probe's settings (+" + Hex(c.settings) + ") have no entry in the exception directory");
    // The settings copy the filter they built into the result, 32 bytes then 16: vmovups [out + filter], ymm, then
    // vmovups [out + filter + 0x20], xmm.
    const std::vector<Insn> settingsCode = image.DecodeRange(settingsPart->first, settingsPart->second);
    for (std::size_t k = 0; k < settingsCode.size() && !c.filterBytes; ++k) {
        const Insn& i = settingsCode[k];
        if (!IsVecStore(i, i.reg) || i.base == Insn::kRip || i.base == kRsp || i.index != Insn::kNone || i.disp <= 0 || i.disp >= 0x40) continue;
        const std::uint8_t* b = image.Base() + i.rva;
        if (!((b[0] == 0xC5 && (b[1] & 4)) || (b[0] == 0xC4 && (b[2] & 4)))) continue;
        for (std::size_t j = k + 1; j < settingsCode.size() && j <= k + 3; ++j)
            if (IsVecStore(settingsCode[j], settingsCode[j].reg) && settingsCode[j].IsMem(i.base) && settingsCode[j].disp == i.disp + 0x20) {
                c.settingsFilter = static_cast<std::uint32_t>(i.disp);
                c.filterBytes = 0x30;
            }
    }
    if (!c.filterBytes) throw std::runtime_error("the aim probe's settings (+" + Hex(c.settings) + ") do not copy a filter into their result");

    std::set<std::uint32_t> ts, readers, flagsAts, dones, counts;
    for (const std::uint32_t at : image.CallsTo(c.wait)) {
        const auto readerPart = image.PartOf(at);
        if (!readerPart) continue;
        const std::vector<Insn> r = image.DecodeRange(readerPart->first, readerPart->second);
        int job = -1;
        std::size_t from = 0;
        for (std::size_t k = 0; k < r.size() && r[k].rva < at; ++k)
            if (IsLea(r[k], r[k].reg) && r[k].IsMem(kRcx) && r[k].disp == jobAt) {
                job = r[k].reg;
                from = k;
            }
        if (job < 0) continue;
        std::vector<std::uint32_t> tested;
        std::int64_t count = -1, hitCounts = -1, hits = -1, t = -1, flagsAt = -1;
        for (std::size_t j = from; j < r.size() && t < 0; ++j) {
            const Insn& i = r[j];
            if (i.opcode == 0xF7 && i.reg == 0 && i.IsMem(job) && i.has_imm) {
                flagsAt = i.disp;
                tested.push_back(static_cast<std::uint32_t>(i.imm));
            }
            if (i.opcode == 0x83 && i.reg == 7 && i.IsMem(job) && i.has_imm && i.imm == 0) count = i.disp;
            if (IsLoadQword(i, kRax, job, c.hitCounts)) hitCounts = i.disp;
            if (IsLoadQword(i, kRax, job, c.hits)) hits = i.disp;
            if (hits >= 0 && i.vex && i.map == 1 && i.opcode2 == 0x10 && i.rep == 0xF3 && i.IsMem(kRax)) t = i.disp;
        }
        // The reader tests the opened bit, then again after waiting, then the done bit.
        const std::set<std::uint32_t> bits(tested.begin(), tested.end());
        if (t < 0 || count < 0 || hitCounts < 0 || flagsAt < 0 || bits.size() != 2 || tested.size() < 3 || tested[0] != tested[1]) continue;
        flagsAts.insert(static_cast<std::uint32_t>(flagsAt));
        for (const std::uint32_t b : bits)
            if (b != tested[0]) dones.insert(b);
        counts.insert(static_cast<std::uint32_t>(count));
        ts.insert(static_cast<std::uint32_t>(t));
        readers.insert(readerPart->first);
    }
    if (readers.empty() || ts.size() != 1 || flagsAts.size() != 1 || dones.size() != 1 || counts.size() != 1)
        throw std::runtime_error(std::to_string(readers.size()) + " readers of the camera's aim probe give " + std::to_string(flagsAts.size()) +
                                 " places for its flags, " + std::to_string(dones.size()) + " done bits, " + std::to_string(counts.size()) +
                                 " probe counts and " + std::to_string(ts.size()) + " places for a hit's fraction; one of each was expected");
    c.flags = *flagsAts.begin();
    c.done = *dones.begin();
    c.probeCount = *counts.begin();
    c.hitT = *ts.begin();
}

}  // namespace uht::nd::found
