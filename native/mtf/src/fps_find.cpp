// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "fps_find.h"

#include <cstdio>
#include <set>
#include <vector>

#include "insn.h"

namespace uht::mtf::fps {
namespace {

using insn::Insn;

// A store to the instruction's memory operand: mov r/m, r; mov r/m, imm; the
// SSE stores (movss, movups, movsd, movaps, movq, movlps, movhps, movdqa,
// movdqu, movntps, movntdq); fst, fstp.
bool Stores(const Insn& in) {
    switch (in.op) {
        case 0x88: case 0x89: case 0xC6: case 0xC7:
        case 0x0F11: case 0x0F13: case 0x0F17: case 0x0F29: case 0x0F2B: case 0x0F7F: case 0x0FD6: case 0x0FE7:
            return true;
        case 0xD9: case 0xDD:
            return in.reg == 2 || in.reg == 3;
        default:
            return false;
    }
}

struct Body {
    bool storesEye = false;
    // The functions called, or jumped to on leaving, with ECX = this.
    std::vector<std::uintptr_t> thisCalls;
};

// One pass over a thiscall's code from `fn`, in address order, to its end: the
// first ret or jmp past every forward branch seen so far, the int3 padding,
// or kMoveSpan bytes. `this` is ECX on entry, followed by insn::Follow.
Body Read(const image::Image& img, std::uintptr_t fn, std::uint32_t eye) {
    Body b;
    std::set<int> self{insn::kEcx};
    std::uintptr_t furthest = fn;
    for (std::uintptr_t at = fn; at < fn + kMoveSpan && img.InCode(at);) {
        const Insn in = insn::Decode(at);
        constexpr unsigned kInt3 = 0xCC, kCall = 0xE8, kJmp = 0xE9, kJmpShort = 0xEB;
        if (in.error || in.op == kInt3) break;
        if (in.Memory() && Stores(in) && self.count(in.base) && in.index < 0 && in.disp >= static_cast<std::int32_t>(eye) &&
            in.disp < static_cast<std::int32_t>(eye + 12))
            b.storesEye = true;
        const bool branch = in.target && in.op != kCall;
        const bool last = at >= furthest && (in.Ret() || in.op == kJmp || in.op == kJmpShort || (in.op == 0xFF && in.modrm && in.reg == 4));
        // A jmp that ends the function, or goes back before its start, leaves it.
        const bool leaves = in.op == kJmp && (last || in.target < fn);
        if ((in.op == kCall || leaves) && self.count(insn::kEcx) && img.InCode(in.target)) b.thisCalls.push_back(in.target);
        if (last) break;
        if (branch && !leaves && in.target > furthest) furthest = in.target;
        insn::Follow(in, self);
        at = in.Next();
    }
    return b;
}

// The entries of `vtable` up to the next class's vtable or the first that is not code.
std::vector<std::uintptr_t> Slots(const image::Image& img, const dti::Registry& reg, std::uintptr_t vtable) {
    std::vector<std::uintptr_t> out;
    for (int s = 0; s < kMostSlots; ++s) {
        const std::uintptr_t at = dti::Slot(vtable, s);
        std::uintptr_t fn = 0;
        if ((s > 0 && reg.OfVtable(at)) || !img.Ptr(at, fn) || !img.InCode(fn)) break;
        out.push_back(fn);
    }
    return out;
}

std::string Hex(std::uintptr_t v) {
    char b[24];
    std::snprintf(b, sizeof b, "0x%llX", static_cast<unsigned long long>(v));
    return b;
}

}  // namespace

std::optional<Move> FindMove(const image::Image& img, const dti::Registry& reg, const dti::Class& camera, std::uint32_t eye, std::string& why) {
    const dti::Class* parent = reg.At(camera.parent);
    if (!parent || parent->vtables.empty()) {
        why = camera.name + "'s parent class has no vtable to tell its own slots from";
        return std::nullopt;
    }
    if (camera.vtables.empty()) {
        why = camera.name + " has no vtable";
        return std::nullopt;
    }
    std::vector<std::vector<std::uintptr_t>> inherited;
    for (std::uintptr_t vt : parent->vtables) inherited.push_back(Slots(img, reg, vt));
    std::optional<Move> found;
    for (std::uintptr_t vt : camera.vtables) {
        const std::vector<std::uintptr_t> slots = Slots(img, reg, vt);
        std::vector<Move> own, calling;
        for (std::size_t s = 0; s < slots.size(); ++s) {
            bool taken = false;
            for (const auto& p : inherited) taken = taken || (s < p.size() && p[s] == slots[s]);
            if (taken) continue;
            const Body b = Read(img, slots[s], eye);
            if (b.storesEye) {
                own.push_back({static_cast<int>(s), slots[s], slots[s]});
                continue;
            }
            for (std::uintptr_t c : b.thisCalls)
                if (Read(img, c, eye).storesEye) {
                    calling.push_back({static_cast<int>(s), slots[s], c});
                    break;
                }
        }
        // One slot that stores the eye itself, and none that calls a storer;
        // or, where none stores it itself, one that calls a storer.
        const bool one = (own.size() == 1 && calling.empty()) || (own.empty() && calling.size() == 1);
        if (!one) {
            why = camera.name + "'s vtable " + img.Name(vt) + " has " + std::to_string(own.size()) + " slots of its own that store this->eye (+" +
                  Hex(eye) + ") themselves and " + std::to_string(calling.size()) + " that call a function storing it with ECX = this, not one";
            return std::nullopt;
        }
        const Move& m = own.empty() ? calling[0] : own[0];
        if (found && (found->slot != m.slot || found->function != m.function)) {
            why = camera.name + "'s vtables put the eye from different slots";
            return std::nullopt;
        }
        found = m;
    }
    return found;
}

}  // namespace uht::mtf::fps
