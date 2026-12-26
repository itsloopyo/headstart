// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "ue3_two_eyes.h"

#include <algorithm>
#include <array>
#include <cstring>
#include <stdexcept>
#include <utility>
#include <vector>

#include <cameraunlock/memory/x86_decode.h>

namespace uht::ue3 {
namespace {

using cameraunlock::memory::Insn;
using cameraunlock::memory::Memory;
using cameraunlock::memory::ModuleMap;

constexpr std::size_t kPtr = sizeof(std::uintptr_t);
// FRenderTarget's first functions: its destructor, its surface, its width, its height, its gamma.
constexpr std::size_t kTargetSlots = 8;
constexpr std::size_t kMostCode = 0x1000;

// One function as far as its code goes on without a table of jumps: whether it names `value`, and what it calls or ends in.
struct Read {
    bool names = false;
    std::vector<std::uintptr_t> calls;
};
Read ReadFunction(const Memory& mem, std::uintptr_t function, std::uintptr_t value) {
    std::vector<std::uint8_t> code(kMostCode);
    std::size_t size = code.size();
    while (size && !mem.Read(function, code.data(), size)) size /= 2;
    Read out;
    std::uint32_t reaches = 0;  // the furthest place a branch goes to
    for (std::uint32_t at = 0; at < size;) {
        Insn in;
#if defined(_WIN64)
        if (!cameraunlock::memory::DecodeX64(code.data() + at, size - at, at, in)) break;
        if (in.IsRipRelative() && function + static_cast<std::int32_t>(in.RipTarget()) == value) out.names = true;
#else
        if (!cameraunlock::memory::DecodeX86(code.data() + at, size - at, at, in)) break;
        if (in.has_imm && static_cast<std::uint32_t>(in.imm) == value) out.names = true;
#endif
        const std::int32_t to = static_cast<std::int32_t>(in.target);
        const bool leaves = in.relative && (to < 0 || to >= static_cast<std::int32_t>(size));
        const bool jumps = in.opcode == 0xE9 || in.opcode == 0xEB;
        if (in.opcode == 0xE8 || (in.relative && (leaves || (jumps && at + in.len > reaches && to > static_cast<std::int32_t>(at))))) {
            // A jump that nothing goes past ends the function in another one.
            out.calls.push_back(function + to);
        } else if (in.relative && to > 0) {
            reaches = std::max(reaches, static_cast<std::uint32_t>(to));
        }
        at += in.len;
        if ((in.opcode == 0xC3 || in.opcode == 0xC2 || jumps || in.opcode == 0xCC) && at > reaches) break;
    }
    return out;
}

bool Names(const Memory& mem, const ModuleMap& module, std::uintptr_t function, std::uintptr_t value, int deep) {
    const Read read = ReadFunction(mem, function, value);
    if (read.names) return true;
    return deep > 0 && std::ranges::any_of(read.calls, [&](std::uintptr_t f) { return module.InCode(f) && Names(mem, module, f, value, deep - 1); });
}

using Code = std::array<std::uint8_t, 24>;
std::int32_t Far(const Code& code, std::size_t at) {
    std::int32_t v = 0;
    std::memcpy(&v, &code[at], 4);
    return v;
}

// A function by itself, and how far its object is moved back on the way to it.
struct Reached {
    Code code{};
    std::int32_t moved = 0;
};
std::optional<Reached> Reach(const Memory& mem, std::uintptr_t function) {
    // What a second base class has in its vtable goes on in the class's own function, with the object moved back to the
    // start of it, and a build linked for editing goes to each function by a jump.
    Reached out;
    auto& [code, moved] = out;
    for (int hop = 0; hop < 3; ++hop) {
        if (!mem.Get(function, code)) return std::nullopt;
        std::size_t at = 0;
#if defined(_WIN64)
        if (code[0] == 0x48 && (code[1] == 0x83 || code[1] == 0x81) && code[2] == 0xE9) at = 1;
#endif
        if (code[at] == 0x83 && code[at + 1] == 0xE9) {
            moved -= static_cast<std::int8_t>(code[at + 2]);
            at += 3;
        } else if (code[at] == 0x81 && code[at + 1] == 0xE9) {
            moved -= Far(code, at + 2);
            at += 6;
        }
        if (code[at] != 0xE9) break;
        function += at + 5 + static_cast<std::uintptr_t>(static_cast<std::intptr_t>(Far(code, at + 1)));
    }
    return out;
}

// The offset in `opcode eax/rax, [from + offset]` at `at`, which goes on past it. `from` is ecx/rcx, or eax/rax with `next`.
std::optional<std::int32_t> OffsetAt(const Code& code, std::size_t& at, std::uint8_t opcode, bool wide, bool next = false) {
    const std::uint8_t from = next ? 0x00 : 0x01;
    if (wide && code[at++] != 0x48) return std::nullopt;
    if (code[at] != opcode) return std::nullopt;
    const std::uint8_t how = code[at + 1];
    const std::size_t offset = at + 2;
    if (how == (0x40 | from)) {
        at += 3;
        return static_cast<std::int8_t>(code[offset]);
    }
    if (how == (0x80 | from)) {
        at += 6;
        return Far(code, offset);
    }
    return std::nullopt;
}

// The offset in the whole of a function that is nothing but that.
std::optional<std::int32_t> OffsetIn(const Memory& mem, std::uintptr_t function, std::uint8_t opcode, bool wide) {
    const auto f = Reach(mem, function);
    std::size_t at = 0;
    const auto offset = f ? OffsetAt(f->code, at, opcode, wide) : std::nullopt;
    return offset && f->code[at] == 0xC3 ? std::optional(f->moved + *offset) : std::nullopt;
}

// What `function` answers for `object`: a field of it, or of what a field of it points to, as the resource of an older
// engine's render target asks the render target.
std::optional<std::int32_t> NumberAnswered(const Memory& mem, std::uintptr_t object, std::uintptr_t function) {
    if (const auto own = FieldAnswered(mem, function)) return mem.Or0<std::int32_t>(object + *own);
    const auto f = Reach(mem, function);
    std::size_t at = 0;
    const auto owner = f ? OffsetAt(f->code, at, 0x8B, kPtr == 8) : std::nullopt;
    const auto field = owner ? OffsetAt(f->code, at, 0x8B, false, true) : std::nullopt;
    if (!field || f->code[at] != 0xC3) return std::nullopt;
    const std::uintptr_t asked = mem.Ptr(object + f->moved + *owner);
    return asked ? std::optional(mem.Or0<std::int32_t>(asked + *field)) : std::nullopt;
}

}  // namespace

std::optional<std::int32_t> FieldAnswered(const Memory& mem, std::uintptr_t function) { return OffsetIn(mem, function, 0x8B, false); }

std::optional<std::int32_t> FieldPointedTo(const Memory& mem, std::uintptr_t function) { return OffsetIn(mem, function, 0x8D, kPtr == 8); }

std::optional<Extent> ExtentOf(const Memory& mem, std::uintptr_t target, std::size_t widthSlot) {
    const std::uintptr_t vtable = mem.Ptr(target);
    const auto x = NumberAnswered(mem, target, mem.Ptr(vtable + widthSlot * kPtr)), y = NumberAnswered(mem, target, mem.Ptr(vtable + (widthSlot + 1) * kPtr));
    if (!x || !y) return std::nullopt;
    return Extent{*x, *y};
}

std::optional<RenderTargetPart> FindRenderTargetPart(const Memory& mem, const ModuleMap& module, std::uintptr_t object, std::size_t span, int width, int height) {
    for (std::size_t at = 0; at + kPtr <= span; at += kPacked) {
        if (!module.InModule(mem.Ptr(object + at)) || !module.InCode(mem.Ptr(mem.Ptr(object + at)))) continue;
        for (std::size_t slot = 0; slot + 1 < kTargetSlots; ++slot)
            if (ExtentOf(mem, object + at, slot) == Extent{width, height}) return RenderTargetPart{at, slot};
    }
    return std::nullopt;
}

bool HasPlainGamma(const Memory& mem, std::uintptr_t target, std::size_t widthSlot) {
    // fld1; ret
    return mem.Or0<std::uint32_t>(mem.Ptr(mem.Ptr(target) + (widthSlot + 2) * kPtr)) << 8 == 0xC3E8D900;
}

Answers::Answers(const Memory& mem, std::uintptr_t target, std::size_t widthSlot, Extent size, const float* gamma, void (*asked)())
    : size_(size), gamma_(gamma), asked_(asked) {
    if (!mem.Read(mem.Ptr(target) - kPtr, functions_.data(), sizeof functions_)) throw std::runtime_error("the functions of the engine's render target cannot be read");
    const auto put = [&](std::size_t slot, auto* function) { functions_[1 + slot] = reinterpret_cast<std::uintptr_t>(function); };
    put(widthSlot, &Width);
    put(widthSlot + 1, &Height);
    if (gamma) put(widthSlot + 2, &Gamma);
}

const Answers& Answers::Of(const void* target) {
    return *reinterpret_cast<const Answers*>(*static_cast<const std::uintptr_t*>(target) - kPtr - offsetof(Answers, functions_));
}

int __fastcall Answers::Width(const void* target) {
    const Answers& own = Of(target);
    if (own.asked_) own.asked_();
    return own.size_.width;
}
int __fastcall Answers::Height(const void* target) { return Of(target).size_.height; }
float __fastcall Answers::Gamma(const void* target) { return *Of(target).gamma_; }

std::optional<Coming::Frame> Coming::Came(Extent eye) {
    while (frames_.size() > behind_) frames_.pop_front();
    const auto of = std::ranges::find(frames_, eye, &Frame::eye);
    if (of != frames_.end()) {
        last_ = *of;
        frames_.erase(frames_.begin(), of + 1);
    }
    // It came to the screen before the last one that had none was given up.
    return last_ && last_->eye == eye ? last_ : std::nullopt;
}

std::optional<Coming::Frame> Coming::Missed() {
    while (frames_.size() > behind_ + 1) frames_.pop_front();
    if (frames_.size() <= behind_) return std::nullopt;
    const Frame gone = frames_.front();
    frames_.pop_front();
    return gone;
}

std::optional<std::size_t> FindPointer(const Memory& mem, std::uintptr_t object, std::size_t span, std::uintptr_t value) {
    for (std::size_t at = 0; at + kPtr <= span; at += kPacked)
        if (mem.Ptr(object + at) == value) return at;
    return std::nullopt;
}

std::uintptr_t FindClassConstructor(const Memory& mem, const ModuleMap& module, std::uintptr_t cls, std::size_t from, std::size_t to, std::uintptr_t vtable,
                                    std::string& why) {
    // The constructor itself, or a call to it.
    constexpr int kDeep = 2;
    std::vector<std::uintptr_t> found;
    for (std::size_t at = from; at + kPtr <= to; at += kPacked) {
        const std::uintptr_t f = mem.Ptr(cls + at);
        if (module.InCode(f) && std::ranges::find(found, f) == found.end() && Names(mem, module, f, vtable, kDeep)) found.push_back(f);
    }
    if (found.size() == 1) return found.front();
    why = std::to_string(found.size()) + " functions in the class make its objects";
    return 0;
}

std::uintptr_t SurfacePlaces::At(const Memory& mem, std::uintptr_t resource, const Place& place) {
    const std::uintptr_t first = mem.Ptr(resource + place.outer);
    return first && place.inner ? mem.Ptr(first + *place.inner) : first;
}

std::uintptr_t SurfacePlaces::Find(const Memory& mem, std::uintptr_t resource, std::size_t span, const std::function<bool(std::uintptr_t)>& is) {
    for (const Place& place : places_)
        if (const std::uintptr_t object = At(mem, resource, place); object && is(object)) {
            used_ = place;
            return object;
        }
    if (!places_.empty()) return 0;
    // The renderer's object starts before the part of it that is pointed to, and has the surface on either side of that: right
    // before it in every game seen so far.
    constexpr std::ptrdiff_t kBefore = 0x20, kAfter = 0x80, kUsual = -static_cast<std::ptrdiff_t>(kPtr);
    std::uintptr_t found = 0;
    const auto look = [&](const Place& place) {
        const std::uintptr_t object = At(mem, resource, place);
        if (!object || (found ? object != found : !is(object))) return;
        found = object;
        places_.push_back(place);
    };
    for (std::size_t outer = kPacked; outer < span; outer += kPacked) look({outer, kUsual});
    for (std::size_t outer = kPacked; outer < span; outer += kPacked) {
        if (!mem.Ptr(resource + outer)) continue;
        look({outer, std::nullopt});
        for (std::ptrdiff_t inner = -kBefore; inner < kAfter; inner += kPacked)
            if (inner != kUsual) look({outer, inner});
    }
    if (found) used_ = places_.front();
    return found;
}

std::uintptr_t FindFrameDraw(const Memory& mem, const ModuleMap& module, std::uintptr_t viewsReturn, int further, std::string& why) {
    constexpr std::size_t kBefore = 32, kAfter = 0x1000, kCall = 5;
    std::vector<std::uint8_t> code(kBefore + kAfter);
    if (kPtr != 4 || viewsReturn < kBefore || !mem.Read(viewsReturn - kBefore, code.data(), code.size())) {
        why = "the code that has the frame's views worked out is not that of a 32-bit game";
        return 0;
    }
    // lea r, [ebp + offset] or [esp + offset]; push r. The frame is a local of the function that draws it.
    struct Pushed {
        bool byStack;
        std::int32_t offset;
        std::size_t size;
    };
    const auto pushed = [&](std::size_t at) -> std::optional<Pushed> {
        const std::uint8_t how = code[at + 1];
        const bool byStack = (how & 0xC7) == 0x84 && code[at + 2] == 0x24;
        const std::size_t offsetAt = byStack ? 3 : 2, size = offsetAt + 5;
        if (code[at] != 0x8D || (!byStack && (how & 0xC7) != 0x85) || code[at + size - 1] != (0x50 | (how >> 3 & 7))) return std::nullopt;
        Pushed p{byStack, 0, size};
        std::memcpy(&p.offset, &code[at + offsetAt], 4);
        return p;
    };
    // It is the first of that call's parameters, and so the last one pushed.
    std::optional<Pushed> frame;
    for (std::size_t at = kBefore - kCall - 7; !frame && at > 0; --at) frame = pushed(at);
    // The stack pointer was further from it there, by the parameters pushed before.
    const auto isFrame = [&](const Pushed& p) { return p.byStack == frame->byStack && p.offset == frame->offset - (p.byStack ? further * 4 : 0); };
    std::vector<std::uintptr_t> found;
    for (std::size_t at = kBefore; frame && at + 17 <= code.size(); ++at) {
        const std::optional<Pushed> p = pushed(at);
        if (!p || !isFrame(*p)) continue;
        // push of the canvas; call; add esp, 8.
        const std::uint8_t* const next = &code[at + p->size];
        if ((next[0] & 0xF8) != 0x50 || next[1] != 0xE8 || next[6] != 0x83 || next[7] != 0xC4 || next[8] != 8) continue;
        std::int32_t by = 0;
        std::memcpy(&by, &next[2], 4);
        const std::uintptr_t f = viewsReturn - kBefore + at + p->size + 6 + static_cast<std::uintptr_t>(static_cast<std::intptr_t>(by));
        if (module.InCode(f) && std::ranges::find(found, f) == found.end()) found.push_back(f);
    }
    if (found.size() == 1) return found.front();
    why = std::to_string(found.size()) + " functions are handed the frame after its views are worked out";
    return 0;
}

void CountAlone(const float* counted, const std::vector<float*>& others) {
    for (float* const place : others) {
        std::copy_n(counted, 2, place);
        std::fill_n(place + 2, 2, 0.0f);
    }
}

bool DrawInTurns(const Turns& turns, Views& views, const std::function<void()>& draw) {
    if (!views.of || views.count < turns.before + 2 || views.room < views.count || views.of[turns.before] != turns.eyes[0] || views.of[turns.before + 1] != turns.eyes[1])
        return false;
    if (turns.apart) {
        const std::int32_t all = std::exchange(views.count, 1);
        for (const std::int32_t i : {turns.before, turns.before + 1}) {
            std::swap(views.of[0], views.of[i]);
            draw();
            std::swap(views.of[0], views.of[i]);
        }
        views.count = all;
    } else {
        draw();
    }
    if (turns.counted) CountAlone(turns.counted, turns.others);
    return true;
}

}  // namespace uht::ue3
