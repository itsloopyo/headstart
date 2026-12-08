// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "trace_groups.h"

#include <Windows.h>

#include <cstring>
#include <set>
#include <stdexcept>
#include <utility>
#include <vector>

#include "code.h"

namespace uht::maxfx::trace_groups {
namespace {

namespace code = ::uht::obscure::code;

constexpr const char* kPhysics = "X_PhysicalSimulationMFC.dll";
constexpr const char* kFind =
    "?findClosestPointOfCollision@X_LineSegmentTest@@QAEXPAVX_LineSegmentTestResult@@ABVX_LineSegment@@IIPBVX_RigidBody@@2@Z";
// The test's singleton, the one call allowed among the trace's pushes: it takes no arguments.
constexpr const char* kInstance = "?getInstance@X_LineSegmentTest@@SIPAV1@XZ";
constexpr const char* kCrosshairUpdate = "?update@X_Crosshair@@";
// result, segment, include, exclude, ignore, ignoreToo: thiscall, pushed right to left.
constexpr std::size_t kArguments = 6;
// How many instructions before the call its pushes are looked for in.
constexpr std::size_t kBeforeCall = 16;

constexpr unsigned kPushImm32 = 0x68, kPushImm8 = 0x6A, kPushReg = 0x50, kPopReg = 0x58, kPopMem = 0x8F, kGroup5 = 0xFF;
constexpr int kPushSlash = 6, kCallSlash = 2, kEsp = 4;

const IMAGE_NT_HEADERS32* Headers(std::uintptr_t base) {
    return reinterpret_cast<const IMAGE_NT_HEADERS32*>(base + reinterpret_cast<const IMAGE_DOS_HEADER*>(base)->e_lfanew);
}

// The import address table slot `name` is called through, by the name in the
// import's own name table, which the loader leaves as it is.
std::optional<std::uintptr_t> Slot(std::uintptr_t base, const char* name) {
    const IMAGE_DATA_DIRECTORY& dir = Headers(base)->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_IMPORT];
    if (!dir.VirtualAddress) return std::nullopt;
    for (const auto* d = reinterpret_cast<const IMAGE_IMPORT_DESCRIPTOR*>(base + dir.VirtualAddress); d->Name; ++d) {
        if (_stricmp(reinterpret_cast<const char*>(base + d->Name), kPhysics) != 0 || !d->OriginalFirstThunk) continue;
        const auto* names = reinterpret_cast<const IMAGE_THUNK_DATA32*>(base + d->OriginalFirstThunk);
        for (std::size_t i = 0; names[i].u1.AddressOfData; ++i) {
            if (IMAGE_SNAP_BY_ORDINAL32(names[i].u1.Ordinal)) continue;
            const auto* byName = reinterpret_cast<const IMAGE_IMPORT_BY_NAME*>(base + names[i].u1.AddressOfData);
            if (std::strcmp(reinterpret_cast<const char*>(byName->Name), name) == 0) return base + d->FirstThunk + 4 * i;
        }
    }
    return std::nullopt;
}

// The exports whose names start with `prefix`.
std::vector<std::uintptr_t> Exports(std::uintptr_t base, const char* prefix) {
    std::vector<std::uintptr_t> out;
    const IMAGE_DATA_DIRECTORY& dir = Headers(base)->OptionalHeader.DataDirectory[IMAGE_DIRECTORY_ENTRY_EXPORT];
    if (!dir.VirtualAddress) return out;
    const auto* e = reinterpret_cast<const IMAGE_EXPORT_DIRECTORY*>(base + dir.VirtualAddress);
    const auto* names = reinterpret_cast<const std::uint32_t*>(base + e->AddressOfNames);
    const auto* ordinals = reinterpret_cast<const std::uint16_t*>(base + e->AddressOfNameOrdinals);
    const auto* functions = reinterpret_cast<const std::uint32_t*>(base + e->AddressOfFunctions);
    const std::size_t n = std::strlen(prefix);
    for (std::uint32_t i = 0; i < e->NumberOfNames; ++i)
        if (std::strncmp(reinterpret_cast<const char*>(base + names[i]), prefix, n) == 0) out.push_back(base + functions[ordinals[i]]);
    return out;
}

bool CallsThrough(const code::Insn& in, std::uintptr_t slot) {
    return in.opcode == kGroup5 && in.reg == kCallSlash && in.IsAbsolute() && static_cast<std::uint32_t>(in.disp) == slot;
}

bool Pushes(const code::Insn& in) {
    return in.opcode == kPushImm32 || in.opcode == kPushImm8 || (in.opcode >= kPushReg && in.opcode < kPushReg + 8) ||
           (in.opcode == kGroup5 && in.reg == kPushSlash);
}

// A jump whose target is known.
bool Jumps(const code::Insn& in) {
    return in.opcode == 0xE9 || in.opcode == 0xEB || (in.opcode >= 0x70 && in.opcode <= 0x7F) ||
           (in.map == 1 && in.opcode2 >= 0x80 && in.opcode2 <= 0x8F) || (in.opcode >= 0xE0 && in.opcode <= 0xE3);
}

// jmp r/m (FF /4, /5): a switch's table or a register, whose targets cannot be known.
bool JumpsUnknown(const code::Insn& in) { return in.opcode == kGroup5 && (in.reg == 4 || in.reg == 5); }

// What the pushes cannot be read across: a branch or return, another call
// (its own arguments are pushes too), or anything else that moves esp.
bool Breaks(const code::Insn& in, std::optional<std::uintptr_t> instance) {
    if (Jumps(in) || JumpsUnknown(in) || code::Ret(in)) return true;
    if (code::Call(in) || (in.opcode == kGroup5 && (in.reg == kCallSlash || in.reg == 3))) return !(instance && CallsThrough(in, *instance));
    if ((in.opcode >= kPopReg && in.opcode < kPopReg + 8) || in.opcode == kPopMem) return true;
    // leave, pushfd, popfd, pushad, popad.
    if (in.opcode == 0xC9 || in.opcode == 0x9C || in.opcode == 0x9D || in.opcode == 0x60 || in.opcode == 0x61) return true;
    const bool toEsp = in.has_modrm && in.mod == 3 && in.rm == kEsp;
    const bool arithmetic = (in.opcode == 0x81 || in.opcode == 0x83) && toEsp;
    const bool moved = (in.opcode == 0x8B || in.opcode == 0x8D) && in.reg == kEsp;
    return arithmetic || moved || (in.opcode == 0x89 && toEsp);
}

}  // namespace

std::optional<Groups> Find(std::uintptr_t base, std::string& why) {
    try {
        const std::optional<std::uintptr_t> slot = Slot(base, kFind);
        if (!slot) {
            why = std::string("X_GameObjectsMFC.dll does not import ") + kFind + " by name from " + kPhysics;
            return std::nullopt;
        }
        const std::vector<std::uintptr_t> updates = Exports(base, kCrosshairUpdate);
        if (updates.size() != 1) {
            why = "X_GameObjectsMFC.dll exports " + std::to_string(updates.size()) + " X_Crosshair::update, not one";
            return std::nullopt;
        }
        const std::optional<std::uintptr_t> instance = Slot(base, kInstance);
        const code::Code c(code::FromHeaders(base));
        // The crosshair's update and what it calls itself.
        std::set<std::uintptr_t> functions{updates[0]};
        for (const code::Insn& in : c.Body(updates[0]))
            if (code::Call(in) && c.image().text.Holds(in.target)) functions.insert(c.Through(in.target));

        // Every call to the trace there is read, or none is taken: one that
        // cannot be read could be the crosshair's.
        std::set<std::pair<std::uint32_t, std::uint32_t>> found;
        std::size_t calls = 0, unread = 0;
        for (const std::uintptr_t fn : functions) {
            const std::vector<code::Insn> f = c.Body(fn);
            std::set<std::uintptr_t> targets;
            bool switches = false;
            for (const code::Insn& in : f) {
                if (Jumps(in)) targets.insert(in.target);
                switches = switches || JumpsUnknown(in);
            }
            for (std::size_t j = 0; j < f.size(); ++j) {
                if (!CallsThrough(f[j], *slot)) continue;
                ++calls;
                if (switches) {
                    ++unread;
                    continue;
                }
                // The pushes nearest the call first: result, segment, include, exclude, ignore, ignoreToo.
                std::vector<code::Insn> pushes;
                bool joined = targets.count(f[j].rva) != 0;
                for (std::size_t k = j; k-- > 0 && j - k <= kBeforeCall && pushes.size() < kArguments && !joined;) {
                    if (Breaks(f[k], instance)) break;
                    if (Pushes(f[k])) pushes.push_back(f[k]);
                    // Code another path jumps into between the first push and the call.
                    joined = targets.count(f[k].rva) != 0 && pushes.size() < kArguments;
                }
                if (joined || pushes.size() != kArguments) {
                    ++unread;
                    continue;
                }
                // push imm8 widens its byte; a 66 push imm16 is its word as it stands.
                const auto value = [](const code::Insn& p) -> std::optional<std::uint32_t> {
                    if (p.opcode == kPushImm32) return static_cast<std::uint32_t>(p.imm_raw);
                    if (p.opcode == kPushImm8) return static_cast<std::uint32_t>(p.imm);
                    return std::nullopt;
                };
                const auto include = value(pushes[2]), exclude = value(pushes[3]), ignore = value(pushes[4]), ignoreToo = value(pushes[5]);
                if (include && exclude && ignore == 0u && ignoreToo == 0u) found.emplace(*include, *exclude);
            }
        }
        if (unread) {
            why = std::to_string(unread) + " of the " + std::to_string(calls) +
                  " calls to findClosestPointOfCollision in X_Crosshair::update and what it calls could not be read";
            return std::nullopt;
        }
        if (found.size() != 1) {
            why = "of the " + std::to_string(calls) + " calls to findClosestPointOfCollision in X_Crosshair::update and what it calls, " +
                  std::to_string(found.size()) + " push both groups as values and ignore no body, not one";
            return std::nullopt;
        }
        return Groups{found.begin()->first, found.begin()->second};
    } catch (const std::runtime_error& e) {
        why = std::string("X_GameObjectsMFC.dll's code could not be read: ") + e.what();
        return std::nullopt;
    }
}

}  // namespace uht::maxfx::trace_groups
