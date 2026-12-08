// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "lean_find.h"

#include <stdexcept>
#include <string>
#include <vector>

#include "insn.h"

namespace uht::mtf::lean {
namespace {

// How far before the call the `mov ecx, [static]` may be: the pushes of the
// four arguments and the loads of their addresses.
constexpr std::uintptr_t kThisBefore = 0x20;
// How many instructions of the check are read for its return.
constexpr int kCheckInsns = 64;
// The bytes a thiscall with four arguments pops.
constexpr std::uint32_t kArgBytes = 0x10;
// How many instructions of a newInstance and of a deleting destructor are read.
constexpr int kNewInsns = 24, kDeleteInsns = 96;

// A jump out of the straight line the scans read: jmp rel and jmp r/m.
bool Jumps(const insn::Insn& in) { return in.op == 0xE9 || in.op == 0xEB || (in.op == 0xFF && in.reg == 4); }

// How far `in` moves esp down, for pushes, pops and add or sub esp; 0 for
// anything else.
std::int32_t Pushes(const insn::Insn& in) {
    if ((in.op >= 0x50 && in.op <= 0x57) || in.op == 0x68 || in.op == 0x6A || (in.op == 0xFF && in.reg == 6)) return 4;
    if (in.op >= 0x58 && in.op <= 0x5F) return -4;
    if ((in.op == 0x83 || in.op == 0x81) && in.mod == 3 && in.rm == insn::kEsp && (in.reg == 0 || in.reg == 5))
        return in.reg == 0 ? -static_cast<std::int32_t>(in.imm) : static_cast<std::int32_t>(in.imm);
    return 0;
}

// Whether `fn` pushes `size` as an immediate for its next call.
bool AllocatesSize(const image::Image& img, std::uintptr_t fn, std::uint32_t size) {
    bool pushed = false;
    std::uintptr_t at = fn;
    for (int i = 0; i < kNewInsns && img.InCode(at) && img.InCode(at + 15); ++i) {
        const insn::Insn in = insn::Decode(at);
        if (in.error || in.Ret() || in.op == 0xCC || Jumps(in)) return false;
        at = in.Next();
        if (in.op == 0xE8 || (in.op == 0xFF && in.reg == 2)) {
            if (pushed) return true;
            pushed = false;
        } else if ((in.op == 0x68 || in.op == 0x6A) && in.hasImm && in.imm == size) {
            pushed = true;
        } else if (Pushes(in) < 0) {
            pushed = false;
        }
    }
    return false;
}

// Whether `fn` tests bit 0 of its first stack argument and pops that argument.
bool DeletesOnBitZero(const image::Image& img, std::uintptr_t fn) {
    std::int32_t pushed = 0;
    bool tested = false;
    std::uintptr_t at = fn;
    for (int i = 0; i < kDeleteInsns && img.InCode(at) && img.InCode(at + 15); ++i) {
        const insn::Insn in = insn::Decode(at);
        if (in.error || in.op == 0xCC || Jumps(in)) return false;
        if (in.Ret()) return tested && in.op == 0xC2 && in.imm == 4;
        at = in.Next();
        pushed += Pushes(in);
        if (in.op == 0xF6 && in.reg == 0 && in.Memory() && in.base == insn::kEsp && in.index < 0 && in.hasImm && in.imm == 1 &&
            in.disp - pushed == 4)
            tested = true;
    }
    return false;
}

// The one slot of the first `slots` of `vtable` whose function `is` takes.
template <class F>
int OneSlot(const image::Image& img, std::uintptr_t vtable, int slots, const char* what, F&& is) {
    int found = -1;
    for (int s = 0; s < slots; ++s) {
        std::uint32_t fn = 0;
        if (!img.U32(vtable + 4 * s, fn) || !img.InCode(fn) || !is(fn)) continue;
        if (found >= 0)
            throw std::runtime_error("two slots of the vtable at " + img.Name(vtable) + " read as " + what + ": " + std::to_string(found) + " and " +
                                     std::to_string(s));
        found = s;
    }
    if (found < 0) throw std::runtime_error("no slot of the vtable at " + img.Name(vtable) + " reads as " + what);
    return found;
}

bool PopsFourArgs(const image::Image& img, std::uintptr_t fn) {
    std::uintptr_t at = fn;
    for (int i = 0; i < kCheckInsns && img.InCode(at); ++i) {
        const insn::Insn in = insn::Decode(at);
        if (in.error) return false;
        if (in.Ret()) return in.op == 0xC2 && in.imm == kArgBytes;
        at = in.Next();
    }
    return false;
}

}  // namespace

WallCheck FindWallCheck(const image::Image& img, std::uint32_t eye) {
    if (eye >= 0x80) throw std::runtime_error("the eye's offset does not fit the camera's one-byte store");
    // The call, its result tested, and a float off the stack stored at the eye.
    const std::vector<int> shape{0xE8, -1,   -1,   -1,   -1,   0x85, 0xC0, 0x74, -1, 0xF3,
                                 0x0F, 0x10, 0x44, 0x24, -1,   0xF3, 0x0F, 0x11, -1, static_cast<int>(eye)};
    WallCheck found;
    for (const image::Range& r : img.Code())
        for (std::uintptr_t at : image::Find(r, shape)) {
            // movss [reg + disp8], xmm0: mod 01, reg xmm0, any base but esp.
            std::uint32_t head = 0;
            if (!img.U32(at + 18, head)) continue;
            const std::uint8_t m = static_cast<std::uint8_t>(head);
            if ((m & 0xF8) != 0x40 || (m & 7) == 4) continue;
            std::uint32_t rel = 0;
            if (!img.U32(at + 1, rel)) continue;
            const std::uintptr_t check = at + 5 + static_cast<std::int32_t>(rel);
            if (!img.InCode(check)) continue;
            // The nearest `mov ecx, [abs32]` before the call.
            std::uintptr_t system = 0;
            for (std::uintptr_t back = 6; back <= kThisBefore && !system; ++back) {
                std::uint32_t w = 0, slot = 0;
                if (!img.U32(at - back, w) || (w & 0xFFFF) != 0x0D8B || !img.U32(at - back + 2, slot)) continue;
                if (img.InWritable(slot)) system = slot;
            }
            if (!system) continue;
            if (found.check && (found.check != check || found.system != system))
                throw std::runtime_error("two camera wall checks call " + img.Name(found.check) + " and " + img.Name(check));
            found.check = check;
            found.system = system;
            found.returns.insert(at + 5);
        }
    if (!found.check) throw std::runtime_error("no camera code checks its eye against the walls and stores where it stops");
    if (!PopsFourArgs(img, found.check))
        throw std::runtime_error("the camera's wall check " + img.Name(found.check) + " does not take the four arguments it is given");
    return found;
}

int FindNewInstanceSlot(const image::Image& img, std::uintptr_t dtiVtable, std::uint32_t size) {
    if (!size) throw std::runtime_error("the class's size in the registry is 0, so its newInstance cannot be told by it");
    return OneSlot(img, dtiVtable, kDtiSlots, "newInstance", [&](std::uintptr_t fn) { return AllocatesSize(img, fn, size); });
}

int FindDeletingDestructorSlot(const image::Image& img, std::uintptr_t vtable) {
    return OneSlot(img, vtable, kObjectSlots, "a deleting destructor", [&](std::uintptr_t fn) { return DeletesOnBitZero(img, fn); });
}

}  // namespace uht::mtf::lean
