// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "swf_root.h"

#include <windows.h>

#include <cmath>
#include <utility>
#include <vector>

#include <hde/hde32.h>

#include "reflection.h"

namespace uht::ue2 {
namespace {

constexpr int kVtableEntries = 64;
constexpr int kThunkHops = 8;
// How far into the movie_interface a member that answers set_variable is looked for.
constexpr std::uintptr_t kMembersEnd = 0x40;
// How far into a function its first return is looked for.
constexpr std::uintptr_t kBodyBytes = 0x200;

// Body() for a pointer read from game memory: 0 when the thunk chain does not read.
std::uintptr_t SafeBody(std::uintptr_t at) {
    for (int hops = 0; at && hops < kThunkHops; ++hops) {
        std::uint8_t op = 0;
        std::int32_t rel = 0;
        if (!ReadBytes(at, &op, 1)) return 0;
        if (op != 0xE9) return at;
        if (!ReadBytes(at + 1, &rel, 4)) return 0;
        at += 5 + rel;
    }
    return 0;
}

bool Answers(std::uintptr_t object, std::uintptr_t setVariable) {
    const std::uintptr_t table = object ? Ptr(object) : 0;
    for (int i = 0; table && i < kVtableEntries; ++i) {
        const std::uintptr_t fn = SafeBody(Ptr(table + 4 * i));
        if (!fn) return false;
        if (fn == setVariable) return true;
    }
    return false;
}

bool Executable(std::uintptr_t at) {
    MEMORY_BASIC_INFORMATION info{};
    if (!VirtualQuery(reinterpret_cast<const void*>(at), &info, sizeof(info)) || info.State != MEM_COMMIT) return false;
    return (info.Protect & (PAGE_EXECUTE | PAGE_EXECUTE_READ | PAGE_EXECUTE_READWRITE | PAGE_EXECUTE_WRITECOPY)) != 0;
}

// The bytes a function's first return pops, -1 when none decodes within kBodyBytes.
int FirstReturnPops(std::uintptr_t fn) {
    std::uint8_t code[kBodyBytes + 16] = {};
    if (!ReadBytes(fn, code, kBodyBytes)) return -1;
    for (std::uintptr_t pc = 0; pc < kBodyBytes;) {
        hde32s h{};
        const unsigned len = hde32_disasm(code + pc, &h);
        if (!len || (h.flags & F_ERROR)) return -1;
        if (h.opcode == 0xC3) return 0;
        if (h.opcode == 0xC2) return h.imm.imm16;
        pc += len;
    }
    return -1;
}

constexpr std::uint16_t kViewportPops = 0x10;

// set_display_viewport(x0, y0, w, h): the four arguments stored one after the other in `this`, and of one
// object held by `this`, two spans taken as max - min, the second right after the first.
std::optional<SwfViewportFields> ViewportFields(std::uintptr_t fn) {
    constexpr int kEcx = 1, kEbp = 5, kNone = -1;
    std::uint8_t code[kBodyBytes + 16] = {};
    if (!ReadBytes(fn, code, kBodyBytes)) return std::nullopt;
    std::vector<int> stores;
    std::vector<std::pair<int, int>> spans;  // min, max
    int definition = kNone, definitionReg = kNone, loadedMax = kNone;
    for (std::uintptr_t pc = 0; pc < kBodyBytes;) {
        hde32s h{};
        const unsigned len = hde32_disasm(code + pc, &h);
        if (!len || (h.flags & F_ERROR)) return std::nullopt;
        if (h.opcode == 0xC2 || h.opcode == 0xC3) break;
        pc += len;
        const bool member = (h.flags & F_MODRM) && h.modrm_mod == 1 && h.modrm_rm != 4;
        const int disp = member ? static_cast<std::int8_t>(h.disp.disp8) : 0;
        const bool ofDefinition = member && definitionReg != kNone && h.modrm_rm == definitionReg;
        if (h.opcode == 0x89 && member && h.modrm_rm == kEcx) {
            stores.push_back(disp);
        } else if (h.opcode == 0x8B && member && h.modrm_rm == kEcx) {
            if (definition != kNone) return std::nullopt;
            definition = disp;
            definitionReg = h.modrm_reg;
        } else if (h.opcode == 0x8B && member && h.modrm_rm == kEbp && h.modrm_reg == definitionReg) {
            definitionReg = kNone;
        } else if (h.opcode == 0xD9 && h.modrm_reg == 0 && ofDefinition) {
            loadedMax = disp;
            continue;
        } else if (h.opcode == 0xD8 && h.modrm_reg == 4 && ofDefinition && loadedMax != kNone) {
            spans.emplace_back(disp, loadedMax);
        }
        loadedMax = kNone;
    }
    if (stores.size() != 4 || definition == kNone || spans.size() != 2) return std::nullopt;
    for (int i = 1; i < 4; ++i)
        if (stores[i] != stores[0] + 4 * i) return std::nullopt;
    const int frame = spans[0].first;
    if (spans[0].second != frame + 4 || spans[1].first != frame + 8 || spans[1].second != frame + 12) return std::nullopt;
    return SwfViewportFields{static_cast<std::int8_t>(stores[0]), static_cast<std::int8_t>(definition), static_cast<std::int8_t>(frame)};
}

}  // namespace

std::optional<SwfViewportFields> FindSwfViewportFields(std::uintptr_t movieRoot) {
    const std::uintptr_t vtable = movieRoot ? Ptr(movieRoot) : 0;
    std::optional<SwfViewportFields> found;
    for (int i = 0; vtable && i < kVtableEntries; ++i) {
        const std::uintptr_t fn = SafeBody(Ptr(vtable + 4 * i));
        if (!fn || !Executable(fn)) break;
        if (FirstReturnPops(fn) != kViewportPops) continue;
        const std::optional<SwfViewportFields> fields = ViewportFields(fn);
        if (!fields) continue;
        if (found) return std::nullopt;
        found = fields;
    }
    return found;
}

SwfDisplay ReadSwfDisplay(const SwfViewportFields& fields, std::uintptr_t movieRoot) {
    SwfDisplay d;
    float frame[8] = {};
    std::int32_t viewport[4] = {};
    const std::uintptr_t definition = Ptr(movieRoot + fields.definition);
    if (!definition || !ReadBytes(movieRoot + fields.viewport, viewport, sizeof(viewport)) ||
        !ReadBytes(definition + fields.frame, frame, sizeof(frame)))
        return d;
    for (const float f : frame)
        if (!(std::abs(f) < 1e6f)) return d;
    d.x = viewport[0], d.y = viewport[1], d.width = viewport[2], d.height = viewport[3];
    d.x0 = std::lround(frame[0] + frame[6]), d.x1 = std::lround(frame[1] * frame[4] + frame[6]);
    d.y0 = std::lround(frame[2] + frame[7]), d.y1 = std::lround(frame[3] * frame[5] + frame[7]);
    return d;
}

std::uintptr_t SwfDisplayRect(std::uintptr_t movieRoot) {
    const std::uintptr_t vtable = movieRoot ? Ptr(movieRoot) : 0;
    std::uintptr_t found = 0;
    int count = 0;
    for (int i = 0; vtable && i < kVtableEntries; ++i) {
        // The table ends where the next one's RTTI pointer, into data, starts.
        const std::uintptr_t fn = SafeBody(Ptr(vtable + 4 * i));
        if (!fn || !Executable(fn)) break;
        if (FirstReturnPops(fn) == 0x20) {
            found = fn;
            ++count;
        }
    }
    return count == 1 ? found : 0;
}

std::uintptr_t SwfRoot(std::uintptr_t movieRoot, std::uintptr_t setVariable) {
    const std::uintptr_t vtable = Ptr(movieRoot);
    for (int i = 0; vtable && i < kVtableEntries; ++i) {
        const std::uintptr_t fn = SafeBody(Ptr(vtable + 4 * i));
        std::uint8_t code[12];
        if (!fn || !ReadBytes(fn, code, sizeof(code))) break;
        // push ebp; mov ebp, esp; mov ecx, [ecx+d8]; mov eax, [ecx]; pop ebp; jmp [eax+d8]
        if (code[0] != 0x55 || code[1] != 0x8B || code[2] != 0xEC || code[3] != 0x8B || code[4] != 0x49 || code[6] != 0x8B || code[7] != 0x01 ||
            code[8] != 0x5D || code[9] != 0xFF || code[10] != 0x60)
            continue;
        const std::uintptr_t inner = Ptr(movieRoot + static_cast<std::int8_t>(code[5]));
        const std::uintptr_t innerTable = inner ? Ptr(inner) : 0;
        if (innerTable && SafeBody(Ptr(innerTable + static_cast<std::int8_t>(code[11]))) == setVariable) return inner;
    }
    // No such thunk (BioShock 2's 2010 build).
    if (Answers(movieRoot, setVariable)) return movieRoot;
    for (std::uintptr_t at = 4; at < kMembersEnd; at += 4)
        if (const std::uintptr_t member = Ptr(movieRoot + at); Answers(member, setVariable)) return member;
    return 0;
}

}  // namespace uht::ue2
