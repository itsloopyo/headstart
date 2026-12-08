// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "status_find.h"

#include <cstdio>
#include <optional>
#include <set>
#include <stdexcept>
#include <utility>

#include "insn.h"

namespace uht::mtf::status {
namespace {

using insn::Insn;
// A status dword's offset in the player and a bit of it.
using Bits = std::set<std::pair<std::uint32_t, int>>;

// The status dword `fn` ORs its first argument into, when that is all it does.
std::optional<std::uint32_t> Setter(const image::Image& img, std::uintptr_t fn) {
    if (!img.InCode(fn)) return std::nullopt;
    const Insn load = insn::Decode(fn);
    if (load.error || load.op != 0x8B || !load.Memory() || load.reg != insn::kEax || load.base != insn::kEsp || load.index >= 0 || load.disp != 4)
        return std::nullopt;
    const Insn set = insn::Decode(load.Next());
    if (set.error || set.op != 0x09 || !set.Memory() || set.reg != insn::kEax || set.base != insn::kEcx || set.index >= 0 || set.disp <= 0)
        return std::nullopt;
    if (!insn::Decode(set.Next()).Ret()) return std::nullopt;
    return static_cast<std::uint32_t>(set.disp);
}

// The bits `fn` sets through a setter called with a number, read in address
// order to its end: the first ret or jmp past every forward branch seen so
// far, the int3 padding, or kActionSpan bytes.
Bits SetBy(const image::Image& img, std::uintptr_t fn) {
    Bits out;
    std::optional<std::uint32_t> pushed;
    std::uintptr_t furthest = fn;
    for (std::uintptr_t at = fn; at < fn + kActionSpan && img.InCode(at);) {
        const Insn in = insn::Decode(at);
        constexpr unsigned kInt3 = 0xCC, kCall = 0xE8, kJmp = 0xE9, kJmpShort = 0xEB, kPush = 0x68, kPushByte = 0x6A;
        if (in.error || in.op == kInt3) break;
        const bool indirectCall = in.op == 0xFF && in.modrm && in.reg == 2;
        if (in.op == kPush) pushed = in.imm;
        else if (in.op == kPushByte) pushed = static_cast<std::uint32_t>(static_cast<std::int32_t>(static_cast<std::int8_t>(in.imm)));
        else if ((in.op >= 0x50 && in.op <= 0x57) || (in.op == 0xFF && in.modrm && in.reg == 6)) pushed.reset();
        if (in.op == kCall && pushed)
            if (const auto offset = Setter(img, in.target))
                for (int b = 0; b < 32; ++b)
                    if (*pushed >> b & 1) out.insert({*offset, b});
        if (in.op == kCall || indirectCall) pushed.reset();
        if (at >= furthest && (in.Ret() || in.op == kJmp || in.op == kJmpShort || (in.op == 0xFF && in.modrm && in.reg == 4))) break;
        if (in.target && in.op != kCall && in.target < fn + kActionSpan && in.target > furthest) furthest = in.target;
        at = in.Next();
    }
    return out;
}

const dti::Class& Action(const dti::Registry& reg, const std::string& name) {
    const dti::Class* cls = reg.Named(name);
    if (!cls) throw std::runtime_error("the game has no class " + name);
    if (cls->vtables.empty()) throw std::runtime_error(name + " has no vtable");
    return *cls;
}

}  // namespace

Flag Find(const image::Image& img, const dti::Registry& reg, const std::vector<std::string>& set, const std::vector<std::string>& clear,
          std::uint32_t size) {
    Bits found;
    for (int slot = 0; slot < kActionSlots; ++slot) {
        const auto in = [&](std::uintptr_t vt) {
            std::uintptr_t fn = 0;
            return img.Ptr(dti::Slot(vt, slot), fn) && img.InCode(fn) ? SetBy(img, fn) : Bits{};
        };
        std::optional<Bits> shared;
        for (const std::string& name : set)
            for (std::uintptr_t vt : Action(reg, name).vtables) {
                const Bits bits = in(vt);
                if (!shared) shared = bits;
                else std::erase_if(*shared, [&](const auto& b) { return !bits.count(b); });
            }
        for (const std::string& name : clear)
            for (std::uintptr_t vt : Action(reg, name).vtables) {
                const Bits bits = in(vt);
                if (shared) std::erase_if(*shared, [&](const auto& b) { return bits.count(b) != 0; });
            }
        if (shared) found.insert(shared->begin(), shared->end());
    }
    if (found.size() != 1) throw std::runtime_error("the actions named set " + std::to_string(found.size()) + " status bits of their own together, not one");
    const auto [offset, bit] = *found.begin();
    if (offset + 4 > size) {
        char why[96];
        std::snprintf(why, sizeof why, "the status dword found, +0x%X, is past the player's 0x%X bytes", offset, size);
        throw std::runtime_error(why);
    }
    return {offset, 1u << bit};
}

}  // namespace uht::mtf::status
