// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "shared_exposure.h"

#include <Windows.h>

#include <array>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/memory/x86_decode.h>

namespace uht {
namespace {

namespace log = ::cameraunlock::logging;
using cameraunlock::memory::Insn;
using cameraunlock::memory::Memory;
using cameraunlock::memory::ModuleMap;
using cameraunlock::memory::PlausiblePtr;

constexpr std::wstring_view kExposure = L"EyeAdaptation";
// An FSceneViewState, and a pooled target up to the name in what it was made by.
constexpr std::size_t kStateSpan = 0x8000, kTargetSpan = 0x180;
constexpr std::size_t kFunctions = 16;
// A look reads all of both states, so one in some frames has it, and a state in use has both textures after two.
constexpr int kOneIn = 20, kLooks = 60;
// The right eye's state is made anew each time 3D comes on. An engine that puts textures of its own back each frame is one
// this does not fit.
constexpr int kMost = 200;

bool HasVtable(const Memory& mem, const ModuleMap& module, std::uintptr_t object) {
    return PlausiblePtr(object) && module.InModule(mem.Ptr(object)) && module.InCode(mem.Ptr(mem.Ptr(object)));
}

bool Says(const Memory& mem, std::uintptr_t text, std::wstring_view name) {
    std::array<wchar_t, 32> said{};
    if (name.size() + 1 > said.size() || !PlausiblePtr(text) || !mem.Read(text, said.data(), (name.size() + 1) * sizeof(wchar_t))) return false;
    return std::wstring_view(said.data()) == name;
}

bool Named(const Memory& mem, const ModuleMap& module, std::uintptr_t target, std::wstring_view name) {
    if (!HasVtable(mem, module, target)) return false;
    for (std::size_t at = 8; at < kTargetSpan; at += 8)
        if (Says(mem, mem.Ptr(target + at), name)) return true;
    return false;
}

struct Counting {
    std::optional<std::int32_t> added, answered;
};

// The field a function of nothing but `return ++field;` adds to, locked or not, or one of nothing but `return field;` answers.
// The one that adds may first ask whether the target is a copy for one frame, which is not counted.
std::optional<Counting> CountingOf(const Memory& mem, std::uintptr_t function) {
    std::array<std::uint8_t, 48> code{};
    if (!mem.Get(function, code)) return std::nullopt;
    std::optional<std::int32_t> added, loaded;
    std::int64_t one = 0;
    bool asked = false;
    for (std::uint32_t at = 0, n = 0; n < 7; ++n) {
        Insn in;
        if (!cameraunlock::memory::DecodeX64(code.data() + at, code.size() - at, at, in)) return std::nullopt;
        const bool field = in.has_modrm && in.mod != 3 && in.base == 1 && in.index == Insn::kNone && !in.rex_w && !in.opsize16;
        const bool counts = in.has_modrm && in.mod == 3 && !in.opsize16;
        const auto to = static_cast<std::int32_t>(in.disp);
        if (in.opcode == 0xC3) return Counting{added, added ? std::nullopt : loaded};
        if (in.opcode == 0x80 && field && in.reg == 7 && in.imm == 0 && !n) asked = true;                         // cmp byte ptr [rcx+m],0
        else if (in.opcode == 0x75 && asked && n == 1) {}                                                         // jne, which passes over the rest
        else if (in.opcode == 0xB8 && in.has_imm) one = in.imm;                                                   // mov eax,1
        else if (field && in.opcode == 0xFF && in.reg == 0) added = to;                                           // inc [rcx+n]
        else if (field && in.opcode == 0x83 && in.reg == 0 && in.imm == 1) added = to;                            // add [rcx+n],1
        else if (field && in.opcode == 0x0F && in.opcode2 == 0xC1 && one == 1) added = to;                        // xadd [rcx+n],eax
        else if (field && in.opcode == 0x8B) loaded = to;                                                         // mov eax,[rcx+n]
        else if (field && in.opcode == 0x89 && loaded == to && one == 1) added = to;                              // mov [rcx+n],eax
        else if (counts && ((in.opcode == 0xFF && in.reg == 0) || (in.opcode == 0x83 && in.reg == 0 && in.imm == 1) || in.opcode == 0x8D)) one = 1;  // inc eax
        else if (in.opcode == 0x8D && in.has_modrm && in.mod != 3 && in.disp == 1) one = 1;                       // lea eax,[rax+1]
        else return std::nullopt;
        at += in.len;
    }
    return std::nullopt;
}

}  // namespace

namespace ue {

std::optional<std::size_t> FindPooledPair(const Memory& mem, const ModuleMap& module, std::uintptr_t object, std::size_t span, std::wstring_view name) {
    bool before = false;
    for (std::size_t at = 0; at + 8 <= span; at += 8) {
        const bool now = Named(mem, module, mem.Ptr(object + at), name);
        if (now && before) return at - 8;
        before = now;
    }
    return std::nullopt;
}

std::optional<std::int32_t> FindCount(const Memory& mem, const ModuleMap& module, std::uintptr_t object) {
    const std::uintptr_t vtable = mem.Ptr(object);
    for (std::size_t slot = 0; slot < kFunctions; ++slot) {
        const std::uintptr_t adds = mem.Ptr(vtable + slot * 8), answers = mem.Ptr(vtable + (slot + 2) * 8);
        if (!module.InCode(adds) || !module.InCode(answers)) return std::nullopt;
        const std::optional<Counting> first = CountingOf(mem, adds);
        if (!first || !first->added) continue;
        const std::optional<Counting> third = CountingOf(mem, answers);
        if (third && third->answered == first->added) return first->added;
    }
    return std::nullopt;
}

}  // namespace ue

namespace eyes {

void SharedExposure::States(std::uintptr_t left, std::uintptr_t right) {
    left_.store(left, std::memory_order_relaxed);
    right_.store(right, std::memory_order_release);
}

void SharedExposure::Off() { States(0, 0); }

void SharedExposure::Share(const Memory& mem, const ModuleMap& module) {
    const std::uintptr_t right = right_.load(std::memory_order_acquire), left = left_.load(std::memory_order_relaxed);
    if (!left || !right || gaveUp_) return;
    const auto giveUp = [&](const char* why) {
        gaveUp_ = true;
        log::Line("3d: each eye adapts to the light by itself, as %s", why);
    };
    if (!at_) {
        if (++calls_ % kOneIn) return;
        const std::optional<std::size_t> found = ue::FindPooledPair(mem, module, left, kStateSpan, kExposure);
        if (!found || found != ue::FindPooledPair(mem, module, right, kStateSpan, kExposure)) {
            if (++looks_ == kLooks) giveUp("this engine's views do not say whose exposure they have, nor their states where it is");
            return;
        }
        const std::optional<std::int32_t> count = ue::FindCount(mem, module, mem.Ptr(left + *found));
        if (!count) return giveUp("this engine's textures do not say how they are held");
        count_ = *count;
        at_ = found;
        log::Line("3d: both eyes adapt to the light together (the textures at +0x%zx of a view's state, which count at +0x%x)", *at_, static_cast<unsigned>(count_));
    }
    for (const std::size_t at : {*at_, *at_ + 8}) {
        const std::uintptr_t theirs = mem.Ptr(left + at), own = mem.Ptr(right + at);
        if (theirs == own || !Named(mem, module, theirs, kExposure) || !Named(mem, module, own, kExposure)) continue;
        if (++given_ > kMost) return giveUp("this engine puts each view's own exposure back");
        // The one the state had stays counted as held. It is one texel, and a frame that is being drawn may still have it.
        InterlockedIncrement(reinterpret_cast<volatile LONG*>(theirs + count_));
        *reinterpret_cast<volatile std::uintptr_t*>(right + at) = theirs;
    }
}

}  // namespace eyes
}  // namespace uht
