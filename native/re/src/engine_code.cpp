// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "engine_code.h"

#include <Windows.h>
#include <hde/hde64.h>

#include <algorithm>
#include <cstdio>
#include <optional>
#include <stdexcept>
#include <string>

#include <cameraunlock/re_engine/exe.h>

#include "rt/rt.h"

namespace uht::re::code {
namespace {

struct Unwind {
    std::uint8_t versionAndFlags, prolog, codes, frame;
};

// The entry a chained one goes on from, or null for one that begins a function.
const RUNTIME_FUNCTION* ParentOf(std::uintptr_t image, const RUNTIME_FUNCTION& f) {
    const std::uintptr_t at = image + f.UnwindData;
    const std::optional<Unwind> u = rt::Read<Unwind>(at);
    if (!u || !((u->versionAndFlags >> 3) & UNW_FLAG_CHAININFO)) return nullptr;
    const auto chained = rt::Read<RUNTIME_FUNCTION>(at + sizeof(Unwind) + ((u->codes + 1u) & ~1u) * 2);
    if (!chained) return nullptr;
    DWORD64 base = 0;
    return RtlLookupFunctionEntry(image + chained->BeginAddress, &base, nullptr);
}

const RUNTIME_FUNCTION* EntryOf(std::uintptr_t at, std::uintptr_t& image) {
    DWORD64 base = 0;
    const RUNTIME_FUNCTION* f = RtlLookupFunctionEntry(at, &base, nullptr);
    image = base;
    constexpr int kMostParts = 16;
    for (int i = 0; f && i < kMostParts; ++i) {
        const RUNTIME_FUNCTION* parent = ParentOf(image, *f);
        if (!parent || parent == f) break;
        f = parent;
    }
    return f;
}

struct Part {
    std::uintptr_t from, to;
};

// Compilers split a function into parts, each with an entry of its own that names the one before it.
std::vector<Part> PartsOf(std::uintptr_t function) {
    std::uintptr_t image = 0;
    const RUNTIME_FUNCTION* f = EntryOf(function, image);
    if (!f) {
        // A leaf ends at its first return or jump, which CallsOf stops at.
        constexpr std::size_t kLeaf = 0x100;
        return {{function, function + kLeaf}};
    }
    std::vector<Part> parts{{image + f->BeginAddress, image + f->EndAddress}};
    for (const RUNTIME_FUNCTION* next = f + 1;; ++next) {
        const auto entry = rt::Read<RUNTIME_FUNCTION>(reinterpret_cast<std::uintptr_t>(next));
        if (!entry || !entry->BeginAddress || !ParentOf(image, *next)) break;
        std::uintptr_t same = 0;
        if (EntryOf(image + entry->BeginAddress, same) != f) break;
        parts.push_back({image + entry->BeginAddress, image + entry->EndAddress});
    }
    return parts;
}

std::string PointerPattern(std::uintptr_t to) {
    std::string pattern;
    for (int i = 0; i < 8; ++i) {
        char byte[4];
        std::snprintf(byte, sizeof byte, "%02X ", static_cast<unsigned>(to >> (8 * i) & 0xFF));
        pattern += byte;
    }
    pattern.pop_back();
    return pattern;
}

}  // namespace

std::uintptr_t FunctionAt(std::uintptr_t at) {
    std::uintptr_t image = 0;
    const RUNTIME_FUNCTION* f = EntryOf(at, image);
    return f ? image + f->BeginAddress : at;
}

std::vector<std::uintptr_t> CallsOf(std::uintptr_t function) {
    std::vector<std::uintptr_t> out;
    const std::vector<Part> parts = PartsOf(function);
    const auto inside = [&](std::uintptr_t at) { return std::ranges::any_of(parts, [&](const Part& p) { return at >= p.from && at < p.to; }); };
    std::uintptr_t image = 0;
    const bool leaf = !EntryOf(function, image);
    for (const Part& part : parts) {
        // hde64 reads up to fifteen bytes whatever the instruction's length.
        std::vector<std::uint8_t> bytes(part.to - part.from + 15);
        if (!rt::SafeRead(part.from, bytes.data(), bytes.size())) continue;
        for (std::size_t i = 0; i < part.to - part.from;) {
            hde64s hs;
            const unsigned length = hde64_disasm(&bytes[i], &hs);
            if (hs.flags & F_ERROR) break;
            if (hs.opcode == 0xE8 || hs.opcode == 0xE9) {
                const std::uintptr_t to = part.from + i + length + static_cast<std::int32_t>(hs.imm.imm32);
                if (rt::Game().Contains(to) && !inside(to)) out.push_back(to);
            }
            if (leaf && (hs.opcode == 0xC3 || hs.opcode == 0xE9)) break;
            i += length;
        }
    }
    return out;
}

std::vector<std::uintptr_t> CallsUnder(std::uintptr_t function, int deep) {
    std::vector<std::uintptr_t> all = CallsOf(function);
    std::vector<std::uintptr_t> level = all;
    for (int i = 1; i < deep; ++i) {
        std::vector<std::uintptr_t> next;
        for (const std::uintptr_t f : level)
            for (const std::uintptr_t called : CallsOf(f))
                if (!std::ranges::count(all, called)) all.push_back(called), next.push_back(called);
        level = std::move(next);
    }
    return all;
}

RenderTextures FindRenderTextures() {
    // cmp dword ptr [reg], 'RTEX'
    std::optional<std::uintptr_t> loader;
    for (const std::uintptr_t at : rt::ScanAll("81 ? 52 54 45 58")) {
        const std::uintptr_t f = FunctionAt(at);
        if (f == at) continue;
        // The version it reads, compared right after: cmp dword ptr [reg + 4], 5.
        std::uint8_t after[32] = {};
        if (!rt::SafeRead(at, after, sizeof after)) continue;
        bool reads = false;
        for (std::size_t i = 6; i + 4 <= sizeof after; ++i) reads |= after[i] == 0x83 && after[i + 2] == 4 && after[i + 3] == 5;
        if (!reads) throw std::runtime_error("the engine's render textures are not read by version 5");
        if (loader && *loader != f) throw std::runtime_error("more than one function reads the engine's render textures");
        loader = f;
    }
    if (!loader) throw std::runtime_error("no function that reads the engine's render textures was found");
    std::optional<RenderTextures> found;
    for (const std::uintptr_t at : rt::ScanAll(PointerPattern(*loader))) {
        // A resource's table of functions: its fourth answers its type (mov rax, [rip + type]; ret) and its eighth loads it.
        constexpr int kTypeSlot = 3, kLoadSlot = 7;
        const std::optional<std::uintptr_t> getter = rt::Read<std::uintptr_t>(at - (kLoadSlot - kTypeSlot) * sizeof(void*));
        std::uint8_t code[8] = {};
        if (!getter || !rt::Game().Contains(*getter) || !rt::SafeRead(*getter, code, sizeof code)) continue;
        if (code[0] != 0x48 || code[1] != 0x8B || code[2] != 0x05 || code[7] != 0xC3) continue;
        const std::optional<void*> type = rt::Read<void*>(rt::RipTarget(*getter + 3));
        if (!type || !*type) throw std::runtime_error("the engine has not made its type of render textures");
        if (found) throw std::runtime_error("more than one class loads the engine's render textures");
        found = RenderTextures{*type, kLoadSlot};
    }
    if (!found) throw std::runtime_error("the engine's class of render textures was not found");
    return *found;
}

std::uintptr_t FindLayerAbove(const void* type) {
    std::optional<std::uintptr_t> found;
    // It starts at the layer's own parent (mov rbx, [rcx + 40h]) and stops at none.
    for (const std::uintptr_t at : rt::ScanAll("48 89 5C 24 08 57 48 83 EC 20 48 8B 59 40 48 85 DB 74")) {
        std::uint8_t code[64] = {};
        if (!rt::SafeRead(at, code, sizeof code)) continue;
        for (std::size_t i = 19; i + 10 <= sizeof code; ++i) {
            // mov rdi, [rip + type]; call [rax + 18h], which answers the parent's type.
            if (code[i] != 0x48 || code[i + 1] != 0x8B || code[i + 2] != 0x3D || code[i + 7] != 0xFF || code[i + 8] != 0x50 || code[i + 9] != 0x18) continue;
            const std::optional<const void*> looksFor = rt::Read<const void*>(rt::RipTarget(at + i + 3));
            if (!looksFor || *looksFor != type) break;
            if (found) throw std::runtime_error("more than one function answers the scene layer above a render layer");
            found = at;
            break;
        }
    }
    if (!found) throw std::runtime_error("the function that answers the scene layer above a render layer was not found");
    return *found;
}

std::uintptr_t FindMeshDraw(const void* type) {
    std::optional<std::uintptr_t> found;
    // It keeps what it is given to draw (r8) and starts at the parent of the layer in there (mov rax, [r8 + 10h]).
    for (const std::uintptr_t at : rt::ScanAll("48 89 5C 24 10 48 89 6C 24 18 48 89 74 24 20 57 41 54 41 55 41 56 41 57 48 83 EC 20 49 8B 40 10 33 F6")) {
        std::uint8_t code[128] = {};
        if (!rt::SafeRead(at, code, sizeof code)) continue;
        for (std::size_t i = 34; i + 10 <= sizeof code; ++i) {
            // mov rbx, [rip + type]; call [rax + 18h], which answers the parent's type.
            if (code[i] != 0x48 || code[i + 1] != 0x8B || code[i + 2] != 0x1D || code[i + 7] != 0xFF || code[i + 8] != 0x50 || code[i + 9] != 0x18) continue;
            const std::optional<const void*> looksFor = rt::Read<const void*>(rt::RipTarget(at + i + 3));
            if (!looksFor || *looksFor != type) break;
            if (found) throw std::runtime_error("more than one function draws a mesh for a render layer");
            found = at;
            break;
        }
    }
    if (!found) throw std::runtime_error("the function that draws a mesh for a render layer was not found");
    return *found;
}

std::uintptr_t FindMeshTargets(std::uintptr_t above) {
    // It has five sets of targets at most, and asks for the scene above the layer first.
    constexpr std::size_t kCall = 39;
    std::vector<std::uintptr_t> found;
    for (const std::uintptr_t at : rt::ScanAll("83 FA 05 0F 83 ? ? ? ? 55 56 41 56 48 8D 6C 24 B9 48 81 EC C0 00 00 00 44 8B F2 48 8B F1 4C 89 BC 24 B0 00 00 00 E8"))
        if (rt::RipTarget(at + kCall + 1) == above) found.push_back(at);
    if (found.size() != 1) throw std::runtime_error("the function that makes the targets for the HUD's meshes was found " + std::to_string(found.size()) + " times");
    return found.front();
}

std::uintptr_t FindMeshLayers() {
    const std::vector<std::uintptr_t> found = rt::ScanAll(
        "48 89 4C 24 08 53 48 83 EC 60 83 79 30 00 48 8B D9 0F 84 ? ? ? ? 48 89 7C 24 48 48 8B 3D ? ? ? ? 4C 89 64 24 40 48 8B CF 4C 89 74 24 30");
    if (found.size() != 1) throw std::runtime_error("the function that settles which layers the HUD's meshes are drawn into was found " + std::to_string(found.size()) + " times");
    return found.front();
}

std::uintptr_t FindLayerList() {
    const std::vector<std::uintptr_t> found = rt::ScanAll(
        "4C 89 44 24 18 48 89 4C 24 08 53 55 56 57 41 54 41 55 41 56 41 57 B8 28 10 00 00 E8 ? ? ? ? 48 2B E0 BF 01 00 00 00 48 89 94 24 20 08 00 00");
    if (found.size() != 1) throw std::runtime_error("the function that lists the layers of an output was found " + std::to_string(found.size()) + " times");
    return found.front();
}

std::uintptr_t FindOverScene() {
    // The last thing but one an overlay layer's update calls, with the layer, the list and the scene.
    constexpr std::size_t kCall = 20;
    const std::vector<std::uintptr_t> found = rt::ScanAll("48 8B D6 48 8B CF E8 ? ? ? ? 4D 8B C7 48 8B D6 48 8B CF E8 ? ? ? ? 80 BF 08 02 00 00 00");
    if (found.size() != 1) throw std::runtime_error("the function that finishes the scene under an overlay was found " + std::to_string(found.size()) + " times");
    return rt::RipTarget(found.front() + kCall + 1);
}

std::uintptr_t FindMetering() {
    // It looks at its mode and its last flag before anything else.
    const std::vector<std::uintptr_t> found = rt::ScanAll(
        "40 55 56 57 41 54 41 56 48 8D 6C 24 D9 48 81 EC 00 01 00 00 48 8B 05 ? ? ? ? 48 33 C4 48 89 45 E7 83 7D 77 01 4D 8B E1 4D 8B F0 48 8B F2 48 8B F9 75 40 80 7D 7F 00");
    if (found.size() != 1) throw std::runtime_error("the function that measures how bright a picture is was found " + std::to_string(found.size()) + " times");
    return found.front();
}

std::uintptr_t FindClear() {
    // It keeps the target (rdx), the colour (r8) and the flag (r9b), and asks for room for command 0, of 38h bytes.
    const std::vector<std::uintptr_t> found = rt::ScanAll("48 89 5C 24 08 48 89 6C 24 10 48 89 74 24 18 57 48 83 EC 20 48 8B FA 49 8B E8 33 D2 41 0F B6 F1 48 8B D9 44 8D 42 38 E8");
    if (found.size() != 1) throw std::runtime_error("the function that clears a colour target was found " + std::to_string(found.size()) + " times");
    return found.front();
}

std::uintptr_t FindMatrices(std::uintptr_t update, std::uintptr_t view, std::uintptr_t projection) {
    constexpr int kDeep = 2;
    std::vector<std::uintptr_t> under = CallsUnder(update, kDeep), found;
    under.push_back(update);
    for (const std::uintptr_t f : under) {
        const std::vector<std::uintptr_t> calls = CallsOf(f);
        if (std::ranges::count(calls, view) && std::ranges::count(calls, projection) && !std::ranges::count(found, f)) found.push_back(f);
    }
    if (found.size() != 1) throw std::runtime_error("the function that fills in a scene layer's matrices was found " + std::to_string(found.size()) + " times");
    return found.front();
}

}  // namespace uht::re::code
