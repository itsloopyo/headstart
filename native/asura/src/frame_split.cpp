// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "frame_split.h"

#include <optional>
#include <stdexcept>
#include <string>

#include "function_entry.h"

namespace uht::asura::split {
namespace {

using code::Insn;

// The longest call: FF /2 with a SIB, a disp32 and a REX prefix.
constexpr int kLongestCall = 8;

std::optional<Insn> CallEndingAt(const Image& image, Va ret) {
    for (int back = 2; back <= kLongestCall; ++back) {
        const Va at = ret - back;
        if (!image.InCode(at)) continue;
        const std::optional<Insn> i = code::TryDecode(image, at);
        if (!i || i->next != ret) continue;
        if (i->CallRel() || (i->opcode == 0xFF && i->modrm && i->reg == 2)) return i;
    }
    return std::nullopt;
}

// The callee a direct call ending at `ret` names; nothing for an indirect one.
std::optional<Va> DirectCallee(const Image& image, Va ret) {
    const std::optional<Insn> i = CallEndingAt(image, ret);
    if (i && i->CallRel()) return i->target;
    return std::nullopt;
}

bool Same(const Slot& a, const Slot& b) { return a.at == b.at && a.ret == b.ret; }

bool Holds(const std::vector<Slot>& stack, const Slot& s) {
    for (const Slot& o : stack)
        if (Same(o, s)) return true;
    return false;
}

// The outermost slot of `stack` below `under` that `other` does not hold:
// a slot both stacks hold alike is left over from an earlier call that
// neither stack's own frames wrote over.
std::optional<std::size_t> OutermostBelow(const std::vector<Slot>& stack, std::uintptr_t under, const std::vector<Slot>& other) {
    for (std::size_t i = stack.size(); i-- > 0;)
        if (stack[i].at < under && !Holds(other, stack[i])) return i;
    return std::nullopt;
}

// The function the call ending at `stack[i].ret` went into: its target for a
// direct call, else the function the next return address in lies in.
Va Callee(const Image& image, const std::vector<Slot>& stack, std::size_t i, const std::vector<Slot>& other) {
    if (const std::optional<Va> direct = DirectCallee(image, stack[i].ret)) return *direct;
    const std::optional<std::size_t> in = OutermostBelow(stack, stack[i].at, other);
    if (!in) throw std::runtime_error("the stack ends at " + source::Hex(stack[i].ret) + ", an indirect call");
    return FunctionEntry(image, stack[*in].ret);
}

}  // namespace

bool AfterCall(const Image& image, Va ret) { return CallEndingAt(image, ret).has_value(); }

std::vector<Slot> ReturnSlots(const Image& image, const std::uintptr_t* lo, const std::uintptr_t* hi, std::uintptr_t stackBase) {
    std::vector<Slot> out;
    for (const std::uintptr_t* p = lo; p < hi; ++p) {
        const Va v = *p;
        if (!image.InCode(v) || !AfterCall(image, v)) continue;
        out.push_back({stackBase + static_cast<std::uintptr_t>(p - lo) * sizeof(std::uintptr_t), v});
    }
    return out;
}

Split Find(const Image& image, const std::vector<Slot>& publish, const std::vector<Slot>& present) {
    std::optional<std::uintptr_t> lastCommon;
    std::optional<std::size_t> parted;
    for (std::size_t i = present.size(); i-- > 0;) {
        if (!Holds(publish, present[i])) {
            parted = i;
            break;
        }
        lastCommon = present[i].at;
    }
    if (!lastCommon) throw std::runtime_error("the stacks at the view's publish and at Present share no return address");
    if (!parted) throw std::runtime_error("the stack at Present holds nothing the stack at the view's publish does not");
    const std::optional<std::size_t> other = OutermostBelow(publish, *lastCommon, present);
    if (!other) throw std::runtime_error("the stack at the view's publish ends where the stack at Present parts from it");

    const Slot& d = present[*parted];
    const Slot& e = publish[*other];
    const Va fd = FunctionEntry(image, d.ret), fe = FunctionEntry(image, e.ret);
    Split s;
    if (fd == fe) {
        s.render = Callee(image, present, *parted, publish);
        s.update = Callee(image, publish, *other, present);
    } else {
        s.render = fd;
        s.update = fe;
    }
    if (s.render == s.update) throw std::runtime_error("the update and the render read as one function, " + source::Hex(s.render));
    return s;
}

}  // namespace uht::asura::split
