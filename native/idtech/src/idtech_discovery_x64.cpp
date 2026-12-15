// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <algorithm>
#include <cstring>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>

#include "hde/hde64.h"
#include "idtech_discovery_parts.h"
#include "image_scan.h"

// The scans of 64-bit code: id Tech 6 and later.
namespace uht::idtech {

using namespace discovery_parts;

namespace {

std::int32_t Disp(const std::vector<std::uint8_t>& b, std::size_t at) {
    std::int32_t v = 0;
    std::memcpy(&v, b.data() + at, 4);
    return v;
}

// Whether `b` holds lea r64, [base + disp32] into register `reg` (0 rax ...
// 7 rdi), the base any register but rsp and r12, which take a SIB byte.
bool LeaInto(const std::vector<std::uint8_t>& b, int reg, std::int32_t disp) {
    for (std::size_t i = 0; i + 7 <= b.size(); ++i) {
        const std::uint8_t modrm = b[i + 2];
        if ((b[i] == 0x48 || b[i] == 0x49) && b[i + 1] == 0x8D && (modrm & 0xF8) == (0x80 | reg << 3) && (modrm & 7) != 4 &&
            Disp(b, i + 3) == disp)
            return true;
    }
    return false;
}

}  // namespace

ModelMatrixBuilder FindModelMatrixBuilder(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& code, const ModelMatrixShape& shape) {
    ModelMatrixBuilder out;
    if (shape.viewOriented.mask != 0x80) {
        out.why = "idRenderModelParms.viewOriented is not the top bit of its byte, the check the model matrix builder is known by";
        return out;
    }
    if (shape.worldGui.byte != shape.flags.byte) {
        out.why = "idRenderModelParms.mvpIsWorldGui is not in the byte of mvpIsIdentity, which the model matrix builder reads first";
        return out;
    }
    const std::string viewMatrix(reinterpret_cast<const char*>(&shape.viewMatrix), 4);
    std::set<std::uintptr_t> roots;
    for (std::uintptr_t at : cameraunlock::memory::FindBytes(mem, map.code, viewMatrix)) {
        std::uint8_t op[3];
        if (!mem.Read(at - 3, op, sizeof op)) continue;
        if ((op[0] == 0x48 || op[0] == 0x49) && op[1] == 0x8D && (op[2] & 0xF8) == 0x88 && (op[2] & 7) != 4)
            if (const std::uintptr_t root = code.RootOf(at)) roots.insert(root);
    }
    std::vector<ModelMatrixBuilder> found;
    for (std::uintptr_t root : roots) {
        // movzx r32, byte ptr [rdx + disp32] among the first instructions of
        // its first part; a REX prefix with B set would make the base r10.
        std::vector<std::uint8_t> head(std::min<std::size_t>(0x60, code.PartAt(root).end - root));
        if (!mem.Read(root, head.data(), head.size())) continue;
        std::optional<std::int32_t> parms;
        for (std::size_t i = 0; i + 7 <= head.size() && !parms; ++i)
            if (head[i] == 0x0F && head[i + 1] == 0xB6 && (head[i + 2] & 0xC7) == 0x82 && !(i > 0 && (head[i - 1] & 0xF1) == 0x41))
                parms = Disp(head, i + 3) - shape.flags.byte;
        if (!parms || *parms < 0) continue;
        std::vector<std::uint8_t> b;
        bool whole = true;
        for (const cameraunlock::memory::Range& part : code.Parts(root)) {
            const std::size_t at = b.size();
            b.resize(at + (part.end - part.begin));
            whole = whole && mem.Read(part.begin, b.data() + at, part.end - part.begin);
        }
        if (!whole) {
            out.why = "the code of the function at " + Hex(root - map.base) + " does not read";
            return out;
        }
        bool viewOriented = false, worldGui = false;
        std::set<std::int32_t> added;
        for (std::size_t i = 0; i + 7 <= b.size(); ++i) {
            // cmp byte ptr [rdx + disp32], 0x80
            if (b[i] == 0x80 && b[i + 1] == 0xBA && Disp(b, i + 2) == *parms + shape.viewOriented.byte && b[i + 6] == 0x80)
                viewOriented = true;
            // test byte ptr [base + disp32], imm8
            if (b[i] == 0xF6 && (b[i + 1] & 0xF8) == 0x80 && (b[i + 1] & 7) != 4 && Disp(b, i + 2) == *parms + shape.flags.byte &&
                b[i + 6] == shape.worldGui.mask)
                worldGui = true;
            // add rdx, imm32
            if (b[i] == 0x48 && b[i + 1] == 0x81 && b[i + 2] == 0xC2) added.insert(Disp(b, i + 3));
        }
        if (!viewOriented || !worldGui || !LeaInto(b, 1, shape.projectionMatrix)) continue;
        std::set<std::int32_t> placement;
        for (std::int32_t m : added)
            if (m > *parms + shape.flags.byte && LeaInto(b, 2, m)) placement.insert(m);
        if (placement.size() != 1) continue;
        found.push_back({root, *parms, *placement.begin(), {}});
    }
    if (found.size() != 1) {
        out.why = std::to_string(roots.size()) + " functions load idRenderView.viewMatrix, and " + std::to_string(found.size()) +
                  " of them have the model matrix builder's shape, not one";
        return out;
    }
    return found.front();
}

bool CopiesHandedView(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, std::uintptr_t render, std::int32_t r) {
    constexpr std::size_t kHead = 0x80;
    std::uint8_t b[kHead + 16];
    std::memset(b, 0xCC, sizeof b);
    if (!map.InCode(render) || !mem.Read(render, b, kHead))
        throw std::runtime_error("the render function at " + Hex(render - map.base) + " does not read");
    bool rdxTookRcx = false, rcxMoved = false;
    for (std::size_t at = 0; at < kHead;) {
        hde64s h{};
        const unsigned len = hde64_disasm(&b[at], &h);
        if (!len || (h.flags & F_ERROR)) return false;
        at += len;
        if (h.opcode == 0xE8) return rdxTookRcx && rcxMoved;
        // A return or a jump ends the opening: the copy is not its first call.
        const bool jcc = (h.opcode >= 0x70 && h.opcode <= 0x7F) || (h.opcode == 0x0F && h.opcode2 >= 0x80 && h.opcode2 <= 0x8F);
        if (h.opcode == 0xC3 || h.opcode == 0xC2 || h.opcode == 0xE9 || h.opcode == 0xEB || (jcc && rdxTookRcx)) return false;
        const bool regs = (h.flags & F_MODRM) && h.modrm_mod == 3 && h.rex_w && !h.rex_r && !h.rex_b;
        // mov rdx, rcx, in either encoding, before rcx moves on
        if (regs && !rcxMoved && ((h.opcode == 0x8B && h.modrm_reg == 2 && h.modrm_rm == 1) ||
                                  (h.opcode == 0x89 && h.modrm_reg == 1 && h.modrm_rm == 2))) {
            rdxTookRcx = true;
            continue;
        }
        // add rcx, imm32
        if (regs && rdxTookRcx && !rcxMoved && h.opcode == 0x81 && h.modrm_reg == 0 && h.modrm_rm == 1 &&
            static_cast<std::int32_t>(h.imm.imm32) == r) {
            rcxMoved = true;
            continue;
        }
        // Once set up, a load into rcx or rdx (mov or lea) undoes it.
        if (rdxTookRcx && (h.opcode == 0x8B || h.opcode == 0x8D) && (h.flags & F_MODRM) && !h.rex_r &&
            (h.modrm_reg == 1 || h.modrm_reg == 2))
            return false;
    }
    return false;
}

namespace {

// The code a vtable slot starts with, up to 0x100 bytes or the int3 padding
// after it, whichever comes first; a leaf function has no unwind entry to
// bound it by.
std::vector<std::uint8_t> SlotBody(const cameraunlock::memory::Memory& mem, std::uintptr_t fn) {
    std::vector<std::uint8_t> b(0x100);
    std::size_t n = b.size();
    while (n && !mem.Read(fn, b.data(), n)) n /= 2;
    b.resize(n);
    for (std::size_t i = 0; i + 1 < b.size(); ++i)
        if (b[i] == 0xCC && b[i + 1] == 0xCC) {
            b.resize(i);
            break;
        }
    return b;
}

// The functions of `vtable`'s slots, each once.
std::vector<std::uintptr_t> SlotFunctions(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, std::uintptr_t vtable) {
    std::vector<std::uintptr_t> out;
    for (std::uintptr_t s = vtable; s < vtable + 0x200 * 8; s += 8) {
        const std::uintptr_t fn = mem.Ptr(s);
        if (!map.InCode(fn)) break;
        if (std::find(out.begin(), out.end(), fn) == out.end()) out.push_back(fn);
    }
    return out;
}

// mov r64, [base + disp32] with ModRM mod 10: the base register `base` (0 rax
// ... 7 rdi, never rsp, which takes a SIB byte; -1 for any), into `dest`
// (-1 for any). Only REX.W (48) or REX.WR (4C): a REX.B would make the base
// r8 to r15.
bool LoadsFrom(const std::vector<std::uint8_t>& b, std::size_t i, int base, std::int32_t disp, int dest) {
    if (i + 7 > b.size() || (b[i] != 0x48 && b[i] != 0x4C) || b[i + 1] != 0x8B) return false;
    const std::uint8_t modrm = b[i + 2];
    if (modrm >> 6 != 2 || (modrm & 7) == 4 || (base >= 0 && (modrm & 7) != base)) return false;
    if (dest >= 0 && (((modrm >> 3) & 7) | (b[i] == 0x4C ? 8 : 0)) != dest) return false;
    return Disp(b, i + 3) == disp;
}

}  // namespace

LogicUiCrosshair FindLogicUiCrosshair(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const LogicUiShape& shape) {
    LogicUiCrosshair out;
    out.controllerVtable = idt::VtableOf(mem, map, shape.controller);
    const std::uintptr_t elementVtable = idt::VtableOf(mem, map, shape.element);
    if (!out.controllerVtable || !elementVtable) {
        out.why = (out.controllerVtable ? shape.element : shape.controller) + " has no RTTI vtable";
        return out;
    }
    std::set<std::uintptr_t> updates;
    for (std::uintptr_t fn : SlotFunctions(mem, map, out.controllerVtable)) {
        const std::vector<std::uint8_t> b = SlotBody(mem, fn);
        // mov [rcx + field], r32: 89, mod 10, r/m 001, with no REX.B before it.
        for (std::size_t i = 0; i + 6 <= b.size(); ++i)
            if (b[i] == 0x89 && (b[i + 1] & 0xC7) == 0x81 && Disp(b, i + 2) == shape.updateWrites &&
                !(i > 0 && (b[i - 1] & 0xF1) == 0x41))
                updates.insert(fn);
    }
    std::set<std::uintptr_t> draws, setters;
    for (std::uintptr_t fn : SlotFunctions(mem, map, elementVtable)) {
        const std::vector<std::uint8_t> b = SlotBody(mem, fn);
        bool sprite = false, visible = false;
        for (std::size_t i = 0; i < b.size(); ++i) {
            sprite = sprite || LoadsFrom(b, i, 1, shape.spriteAt, -1);
            // movzx r32, byte ptr [base + disp32], any base but rsp.
            visible = visible || (i + 7 <= b.size() && b[i] == 0x0F && b[i + 1] == 0xB6 && (b[i + 2] & 0xC0) == 0x80 &&
                                  (b[i + 2] & 7) != 4 && Disp(b, i + 3) == shape.visibleAt);
            // mov rcx, [base + sprite], an epilogue (registers other than rcx
            // reloaded from the stack, add rsp, imm, pops), then jmp rel32.
            if (!LoadsFrom(b, i, -1, shape.spriteAt, 1)) continue;
            std::size_t j = i + 7;
            const auto restores = [&](std::size_t k, std::uint8_t mod, std::size_t length) {
                return k + length <= b.size() && (b[k] == 0x48 || b[k] == 0x4C) && b[k + 1] == 0x8B && (b[k + 2] & 0xC7) == mod &&
                       b[k + 3] == 0x24 && !(b[k] == 0x48 && ((b[k + 2] >> 3) & 7) == 1);
            };
            while (j < b.size()) {
                if (restores(j, 0x44, 5)) j += 5;
                else if (restores(j, 0x84, 8)) j += 8;
                else if (j + 4 <= b.size() && b[j] == 0x48 && b[j + 1] == 0x83 && b[j + 2] == 0xC4) j += 4;
                else if (j + 7 <= b.size() && b[j] == 0x48 && b[j + 1] == 0x81 && b[j + 2] == 0xC4) j += 7;
                else if (b[j] >= 0x58 && b[j] <= 0x5F) j += 1;
                else if (j + 2 <= b.size() && b[j] == 0x41 && b[j + 1] >= 0x58 && b[j + 1] <= 0x5F) j += 2;
                else break;
            }
            if (j + 5 > b.size() || b[j] != 0xE9) continue;
            const std::uintptr_t target = fn + j + 5 + static_cast<std::intptr_t>(Disp(b, j + 1));
            if (map.InCode(target)) setters.insert(target);
        }
        if (sprite && visible) draws.insert(fn);
    }
    if (updates.size() != 1) {
        out.why = std::to_string(updates.size()) + " slots of " + shape.controller + "'s vtable write the field at +" +
                  Hex(static_cast<std::uintptr_t>(shape.updateWrites)) + ", not one";
    } else if (draws.size() != 1) {
        out.why = std::to_string(draws.size()) + " slots of " + shape.element + "'s vtable read its sprite at +" +
                  Hex(static_cast<std::uintptr_t>(shape.spriteAt)) + " and its visible byte at +" +
                  Hex(static_cast<std::uintptr_t>(shape.visibleAt)) + ", not one";
    } else if (setters.size() != 1) {
        out.why = std::to_string(setters.size()) + " functions are tail-jumped to by " + shape.element +
                  "'s slots with rcx loaded from its sprite, not one";
    } else {
        out.update = *updates.begin();
        out.draw = *draws.begin();
        out.setPosition = *setters.begin();
    }
    return out;
}

LogicUiMarkers FindLogicUiMarkers(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const std::string& cls) {
    LogicUiMarkers out;
    const std::uintptr_t vtable = idt::VtableOf(mem, map, cls);
    if (!vtable) {
        out.why = cls + " has no RTTI vtable";
        return out;
    }
    std::set<std::pair<std::uintptr_t, std::int32_t>> found;
    for (std::uintptr_t fn : SlotFunctions(mem, map, vtable)) {
        const std::vector<std::uint8_t> b = SlotBody(mem, fn);
        // mov rdx, [rdx + view]; call project
        for (std::size_t i = 0; i + 12 <= b.size(); ++i)
            if (b[i] == 0x48 && b[i + 1] == 0x8B && b[i + 2] == 0x92 && b[i + 7] == 0xE8) {
                const std::uintptr_t target = fn + i + 12 + static_cast<std::intptr_t>(Disp(b, i + 8));
                if (map.InCode(target)) found.emplace(target, Disp(b, i + 3));
            }
    }
    if (found.size() != 1) {
        out.why = std::to_string(found.size()) + " calls in " + cls + "'s slots are handed a view loaded from rdx, not one";
        return out;
    }
    out.project = found.begin()->first;
    out.viewAt = found.begin()->second;
    return out;
}

namespace {

// The matrix `fn` projects a point with, when it is a HudProjection; else 0.
std::uintptr_t ProjectionMatrixOf(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& code, std::uintptr_t fn) {
    const cameraunlock::memory::Range part = code.PartAt(fn);
    constexpr std::size_t kMaxProjection = 0x400;
    if (part.begin != fn || part.end - part.begin > kMaxProjection) return 0;
    // Padded with int3 so the decoder never reads past the copy.
    const std::size_t size = part.end - part.begin;
    std::vector<std::uint8_t> b(size + 16, 0xCC);
    if (!mem.Read(fn, b.data(), size)) return 0;
    // The registers the point and the result are kept in, as 0 rax ... 15 r15.
    int point = 1, out = 8;
    std::set<std::uintptr_t> floats;
    std::set<std::int32_t> loaded, stored;
    for (std::size_t at = 0; at < size;) {
        hde64s h{};
        const unsigned len = hde64_disasm(&b[at], &h);
        if (!len || (h.flags & F_ERROR)) return 0;
        at += len;
        if (!(h.flags & F_MODRM)) continue;
        const int reg = h.modrm_reg | (h.rex_r ? 8 : 0), rm = h.modrm_rm | (h.rex_b ? 8 : 0);
        // mov r64, rcx and mov r64, r8, in either encoding.
        if (h.modrm_mod == 3 && h.rex_w && (h.opcode == 0x8B || h.opcode == 0x89)) {
            const int from = h.opcode == 0x8B ? rm : reg, to = h.opcode == 0x8B ? reg : rm;
            if (from == 1 && point == 1) point = to;
            if (from == 8 && out == 8) out = to;
            continue;
        }
        if (h.p_rep != 0xF3 || h.opcode != 0x0F || h.modrm_mod == 3) continue;
        if (h.modrm_mod == 0 && h.modrm_rm == 5) {
            const std::uintptr_t from = fn + at + static_cast<std::intptr_t>(static_cast<std::int32_t>(h.disp.disp32));
            const bool writable = std::any_of(map.writable.begin(), map.writable.end(), [&](const cameraunlock::memory::Range& r) { return r.Contains(from); });
            if ((h.opcode2 == 0x59 || h.opcode2 == 0x58) && writable) floats.insert(from);
            continue;
        }
        if (h.modrm_rm == 4 || h.modrm_mod == 2) continue;
        const std::int32_t disp = h.modrm_mod == 1 ? static_cast<std::int8_t>(h.disp.disp8) : 0;
        if (h.opcode2 == 0x10 && rm == point) loaded.insert(disp);
        if (h.opcode2 == 0x11 && rm == out) stored.insert(disp);
    }
    if (floats.size() != 12 || loaded != std::set<std::int32_t>{0, 4, 8} || stored != std::set<std::int32_t>{0, 4}) return 0;
    const std::uintptr_t matrix = *floats.begin();
    for (const std::uintptr_t row : {0x00, 0x10, 0x30})
        for (std::uintptr_t i = 0; i < 4; ++i)
            if (!floats.count(matrix + row + 4 * i)) return 0;
    return matrix;
}

// The functions `fn` calls directly, its separated parts included.
void CalledBy(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::CodeMap& code, std::uintptr_t fn, std::set<std::uintptr_t>& out) {
    for (const cameraunlock::memory::Range& part : code.Parts(code.RootOf(fn))) {
        std::vector<std::uint8_t> b(part.end - part.begin);
        if (!mem.Read(part.begin, b.data(), b.size())) continue;
        for (std::size_t i = 0; i + 5 <= b.size(); ++i) {
            if (b[i] != 0xE8) continue;
            const std::uintptr_t target = part.begin + i + 5 + static_cast<std::intptr_t>(Disp(b, i + 1));
            // An E8 inside another instruction seldom names a function's start.
            if (code.RootOf(target) == target) out.insert(target);
        }
    }
}

}  // namespace

HudProjection FindHudProjection(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& code, const std::string& cls) {
    HudProjection out;
    const std::uintptr_t vtable = idt::VtableOf(mem, map, cls);
    if (!vtable) {
        out.why = cls + " has no RTTI vtable";
        return out;
    }
    std::set<std::uintptr_t> called, all;
    for (std::uintptr_t fn : SlotFunctions(mem, map, vtable)) CalledBy(mem, code, fn, called);
    all = called;
    for (std::uintptr_t fn : called) CalledBy(mem, code, fn, all);
    std::map<std::uintptr_t, std::uintptr_t> found;
    for (std::uintptr_t fn : all)
        if (const std::uintptr_t matrix = ProjectionMatrixOf(mem, map, code, fn)) found.emplace(fn, matrix);
    if (found.size() != 1) {
        out.why = std::to_string(found.size()) + " functions within two calls of " + cls + "'s slots project a point with a static matrix, not one";
        return out;
    }
    out.project = found.begin()->first;
    out.matrix = found.begin()->second;
    return out;
}

FrameParms FindFrameParms(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map) {
    FrameParms out;
    const std::uintptr_t vtable = idt::VtableOf(mem, map, "idCommonLocal");
    if (!vtable) {
        out.why = "idCommonLocal has no RTTI vtable";
        return out;
    }
    out.vtable = vtable;
    std::set<std::int32_t> members;
    for (std::uintptr_t fn : SlotFunctions(mem, map, vtable)) {
        // Padded with int3 so the decoder never reads past the copy.
        std::vector<std::uint8_t> b = SlotBody(mem, fn);
        const std::size_t end = b.size();
        b.resize(end + 16, 0xCC);
        // Registers 0 rax ... 15 r15; -1 until set.
        int ownVtable = -1, member = -1;
        std::int32_t at = 0;
        bool handed = false, called = false, returned = false;
        for (std::size_t i = 0; i < end;) {
            hde64s h{};
            const unsigned len = hde64_disasm(&b[i], &h);
            if (!len || (h.flags & F_ERROR)) break;
            i += len;
            if (i > end) break;
            if (h.opcode == 0xC3) {
                if (returned) members.insert(at);
                break;
            }
            if (!(h.flags & F_MODRM)) continue;
            const int reg = h.modrm_reg | (h.rex_r ? 8 : 0), rm = h.modrm_rm | (h.rex_b ? 8 : 0);
            const bool regs = h.modrm_mod == 3 && h.rex_w;
            const bool rcxBased = !h.rex_b && h.modrm_rm == 1;
            // mov r64, [rcx]
            if (h.rex_w && h.opcode == 0x8B && h.modrm_mod == 0 && rcxBased) ownVtable = reg;
            // lea r64, [rcx + disp32]
            else if (h.rex_w && h.opcode == 0x8D && h.modrm_mod == 2 && rcxBased && ownVtable >= 0 && member < 0)
                member = reg, at = static_cast<std::int32_t>(h.disp.disp32);
            // mov rdx, member
            else if (regs && member >= 0 && ((h.opcode == 0x8B && reg == 2 && rm == member) || (h.opcode == 0x89 && rm == 2 && reg == member)))
                handed = true;
            // call qword ptr [own vtable + disp]
            else if (h.opcode == 0xFF && h.modrm_reg == 2 && (h.modrm_mod == 1 || h.modrm_mod == 2) && rm == ownVtable && handed)
                called = true;
            // mov rax, member
            else if (regs && called && ((h.opcode == 0x8B && reg == 0 && rm == member) || (h.opcode == 0x89 && rm == 0 && reg == member)))
                returned = true;
        }
    }
    if (members.size() != 1) {
        out.why = std::to_string(members.size()) + " slots of idCommonLocal's vtable have a member filled by another slot and return it, not one";
        return out;
    }
    out.at = *members.begin();
    const std::vector<std::uintptr_t> statics = StaticsHolding(mem, map, vtable);
    if (statics.size() != 1) {
        out.why = std::to_string(statics.size()) + " places in the image's writable data hold idCommonLocal's vtable, not one";
        return out;
    }
    out.common = statics.front();
    return out;
}

std::vector<std::uintptr_t> StaticsHolding(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, std::uintptr_t vtable) {
    const std::uint64_t pointer = vtable;
    std::vector<std::uintptr_t> out;
    for (std::uintptr_t at : cameraunlock::memory::FindBytes(mem, map.writable, std::string_view(reinterpret_cast<const char*>(&pointer), sizeof pointer)))
        if (at % alignof(std::uint64_t) == 0) out.push_back(at);
    return out;
}

PoolRelease FindPoolRelease(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, std::uintptr_t vtable, const std::string& cls) {
    constexpr std::size_t kLeastCleared = 6;
    constexpr std::uint16_t kRax = 1, kRcx = 2, kRdx = 4, kRbx = 8, kRsp = 0x10, kRbp = 0x20, kRsi = 0x40, kRdi = 0x80;
    const auto bit = [](int r) { return static_cast<std::uint16_t>(1u << r); };
    PoolRelease out;
    std::vector<std::pair<std::uintptr_t, std::set<std::int32_t>>> found;
    std::vector<std::uintptr_t> resizes;
    for (std::uintptr_t fn : SlotFunctions(mem, map, vtable)) {
        // Padded with int3 so the decoder never reads past the copy.
        std::vector<std::uint8_t> b = SlotBody(mem, fn);
        const std::size_t end = b.size();
        b.resize(end + 16, 0xCC);
        // Registers 0 rax ... 15 r15 known to hold zero or this pool's
        // vtable, and per base register the fields a zero is stored into
        // while that base holds.
        std::uint16_t zero = 0, ownVtable = 0;
        bool resize = false;
        std::map<int, std::set<std::int32_t>> open;
        std::vector<std::set<std::int32_t>> sets;
        for (std::size_t at = 0; at < end;) {
            hde64s h{};
            const unsigned len = hde64_disasm(&b[at], &h);
            if (!len || (h.flags & F_ERROR)) break;
            at += len;
            // An instruction running into the padding was cut off by the 0x100 bytes read.
            if (at > end) break;
            const std::uint8_t op = h.opcode, op2 = h.opcode2;
            const bool modrm = (h.flags & F_MODRM) != 0, memory = modrm && h.modrm_mod != 3;
            int reg = h.modrm_reg | (h.rex_r ? 8 : 0), rm = h.modrm_rm | (h.rex_b ? 8 : 0);
            // Without a REX prefix, byte registers 4 to 7 are ah, ch, dh, bh.
            const bool byteOp = (op < 0x40 && (op & 7) < 4 && !(op & 1)) || op == 0x84 || op == 0x86 || op == 0x88 || op == 0x8A ||
                                op == 0x80 || op == 0xC0 || op == 0xC6 || op == 0xD0 || op == 0xD2 || op == 0xF6 || op == 0xFE;
            if (byteOp && !h.rex) {
                if (reg >= 4) reg -= 4;
                if (!memory && rm >= 4) rm -= 4;
            }
            // lea r64, [rip + disp32] naming this pool's own vtable
            const bool loadsVtable = op == 0x8D && h.rex_w && h.modrm_mod == 0 && h.modrm_rm == 5 &&
                                     fn + at + static_cast<std::intptr_t>(static_cast<std::int32_t>(h.disp.disp32)) == vtable;
            // mov [rbp or rsp + disp], that register: a pool of its own class built on the stack
            const bool stackBase = memory && !h.rex_b &&
                                   ((h.modrm_rm == 5 && h.modrm_mod != 0) ||
                                    (h.modrm_rm == 4 && (h.flags & F_SIB) && h.sib_base == 4 && h.sib_index == 4 && !h.rex_x));
            if (op == 0x89 && h.rex_w && stackBase && (ownVtable & bit(reg))) resize = true;
            // mov qword ptr [base + disp], zeroed r64: REX.W 89, mod 01 or 10,
            // no SIB byte (rm 100 is a SIB, so rsp and r12 bases are skipped)
            if (op == 0x89 && h.rex_w && memory && h.modrm_mod != 0 && h.modrm_rm != 4 && (zero & bit(reg))) {
                open[rm].insert(h.modrm_mod == 1 ? static_cast<std::int8_t>(h.disp.disp8) : static_cast<std::int32_t>(h.disp.disp32));
                continue;
            }
            const bool zeroing = (op == 0x31 || op == 0x33) && modrm && h.modrm_mod == 3 && reg == rm && !h.p_66;
            // Anything else is taken to change the registers its ModRM names
            // (reg, and rm when it is a register; an opcode extension in reg
            // is counted too, which only ever clears a mark) and the ones it
            // writes without naming. What only reads, stores to memory, jumps
            // or does nothing is left out. A call may change rax, rcx, rdx
            // and r8 to r11.
            const bool group = op == 0x80 || op == 0x81 || op == 0x83;
            const bool unary = op == 0xF6 || op == 0xF7;
            const bool reads = (op >= 0x38 && op <= 0x3D) || op == 0x84 || op == 0x85 || op == 0xA8 || op == 0xA9 ||
                               (group && h.modrm_reg == 7) || (unary && h.modrm_reg <= 1) || (op >= 0x50 && op <= 0x57) ||
                               (op >= 0x70 && op <= 0x7F) || op == 0xE9 || op == 0xEB || op == 0xC3 || op == 0xC2 || op == 0xCC ||
                               (op == 0x90 && !h.rex_b) || (op == 0x0F && ((op2 >= 0x80 && op2 <= 0x8F) || op2 == 0x1F)) ||
                               ((op == 0x88 || op == 0x89 || op == 0xC6 || op == 0xC7) && memory);
            std::uint16_t changed = 0;
            if (op == 0xE8 || (op == 0xFF && modrm && h.modrm_reg == 2)) {
                changed = 0x0F07;
            } else if (zeroing || loadsVtable) {
                changed = bit(reg);
            } else if (!reads) {
                // A mov, lea or movzx/movsx writes only its destination, so
                // mov eax, edi leaves rdi's zero standing.
                const bool intoReg = op == 0x8A || op == 0x8B || op == 0x8D || op == 0x63 ||
                                     (op == 0x0F && (op2 == 0xB6 || op2 == 0xB7 || op2 == 0xBE || op2 == 0xBF));
                const bool intoRm = op == 0x88 || op == 0x89;
                const bool embedsReg = (op >= 0x58 && op <= 0x5F) || (op >= 0x90 && op <= 0x97) || (op >= 0xB0 && op <= 0xBF);
                if (modrm && intoReg) changed |= bit(reg);
                else if (modrm && intoRm) changed |= bit(rm);
                else if (modrm) changed |= static_cast<std::uint16_t>(bit(reg) | (h.modrm_mod == 3 ? bit(rm) : 0));
                if (op >= 0xB0 && op <= 0xB7 && !h.rex) changed |= bit(op & 3);
                else if (embedsReg) changed |= bit((op & 7) | (h.rex_b ? 8 : 0));
                if (op >= 0x90 && op <= 0x97) changed |= kRax;
                // Written without being named: mul, div and their kin, the
                // cbw and cwd forms, cmpxchg, cmpxchg8b/16b, cpuid, rdtsc,
                // the string instructions and leave.
                if (unary && h.modrm_reg >= 4) changed |= kRax | kRdx;
                if (op == 0x98) changed |= kRax;
                if (op == 0x99) changed |= kRdx;
                if (op == 0x0F && (op2 == 0xB0 || op2 == 0xB1)) changed |= kRax;
                if (op == 0x0F && (op2 == 0xC7 || op2 == 0xA2 || op2 == 0x31)) changed |= kRax | kRbx | kRcx | kRdx;
                if (op >= 0xA4 && op <= 0xAF) changed |= kRax | kRcx | kRsi | kRdi;
                if (op == 0xC9) changed |= kRsp | kRbp;
                if (!modrm && !embedsReg && op != 0xC9) changed |= kRax;
            }
            // A return or a jump ends the straight run: what follows is
            // reached some other way.
            if (op == 0xC3 || op == 0xC2 || op == 0xE9 || op == 0xEB || (op == 0xFF && modrm && h.modrm_reg == 4)) changed = 0xFFFF;
            zero &= static_cast<std::uint16_t>(~changed);
            ownVtable &= static_cast<std::uint16_t>(~changed);
            for (auto it = open.begin(); it != open.end();) {
                if (changed & bit(it->first)) {
                    sets.push_back(std::move(it->second));
                    it = open.erase(it);
                } else {
                    ++it;
                }
            }
            if (zeroing) zero |= bit(reg);
            if (loadsVtable) ownVtable |= bit(reg);
        }
        for (auto& [base, fields] : open) sets.push_back(std::move(fields));
        std::vector<std::set<std::int32_t>> qualifying;
        for (std::set<std::int32_t>& fields : sets)
            if (fields.size() >= kLeastCleared) qualifying.push_back(std::move(fields));
        // Stores through two bases would leave open which object is cleared.
        if (qualifying.size() == 1) found.emplace_back(fn, std::move(qualifying.front()));
        if (resize) resizes.push_back(fn);
    }
    if (found.size() != 1) {
        out.why = std::to_string(found.size()) + " slots of " + cls + "'s vtable store a zeroed register into " + std::to_string(kLeastCleared) +
                  " or more fields of one object, not one, so a free of its columns could not be waited out";
        return out;
    }
    if (resizes.size() != 1 || resizes.front() == found.front().first) {
        out.why = std::to_string(resizes.size()) + " slots of " + cls +
                  "'s vtable build a pool of their own class on the stack, not one besides the release, so a resize could not be waited out";
        return out;
    }
    // movzx r32, word ptr [base + d], then within kIdReach instructions that
    // leave the register alone, mov word ptr [... + 4], r16 of it.
    constexpr std::size_t kIdReach = 3;
    std::set<std::int32_t> ids;
    for (std::uintptr_t fn : SlotFunctions(mem, map, vtable)) {
        std::vector<std::uint8_t> b = SlotBody(mem, fn);
        const std::size_t end = b.size();
        b.resize(end + 16, 0xCC);
        std::vector<hde64s> code;
        for (std::size_t at = 0; at < end;) {
            hde64s h{};
            const unsigned len = hde64_disasm(&b[at], &h);
            if (!len || (h.flags & F_ERROR) || at + len > end) break;
            code.push_back(h);
            at += len;
        }
        const auto disp = [](const hde64s& h) {
            return h.modrm_mod == 1 ? static_cast<std::int32_t>(static_cast<std::int8_t>(h.disp.disp8))
                   : h.modrm_mod == 2 ? static_cast<std::int32_t>(h.disp.disp32)
                                      : 0;
        };
        for (std::size_t i = 0; i < code.size(); ++i) {
            const hde64s& load = code[i];
            const bool movzxWord = load.opcode == 0x0F && load.opcode2 == 0xB7 && load.modrm_mod != 3 && !load.p_66 &&
                                   !(load.modrm_mod == 0 && load.modrm_rm == 5);
            if (!movzxWord || ((load.flags & F_SIB) && load.sib_index != 4)) continue;
            const int reg = load.modrm_reg | (load.rex_r ? 8 : 0);
            for (std::size_t j = i + 1; j < code.size() && j <= i + kIdReach; ++j) {
                const hde64s& h = code[j];
                const int hreg = h.modrm_reg | (h.rex_r ? 8 : 0);
                if (h.opcode == 0x89 && h.p_66 && h.modrm_mod != 3 && hreg == reg && disp(h) == 4) {
                    ids.insert(disp(load));
                    break;
                }
                // Anything that may write the register ends the run: an
                // instruction naming it other than a store, compare or test,
                // a call, and the forms that embed it in the opcode.
                const int hrm = h.modrm_rm | (h.rex_b ? 8 : 0);
                const int embedded = (h.opcode & 7) | (h.rex_b ? 8 : 0);
                const bool onlyReads = h.opcode == 0x88 || h.opcode == 0x89 || h.opcode == 0x38 || h.opcode == 0x39 || h.opcode == 0x3A ||
                                       h.opcode == 0x3B || h.opcode == 0x84 || h.opcode == 0x85;
                const bool names = (h.flags & F_MODRM) && (hreg == reg || (h.modrm_mod == 3 && hrm == reg));
                if ((names && !onlyReads) || h.opcode == 0xE8 || ((h.opcode & 0xF0) == 0xB0 && embedded == reg) ||
                    ((h.opcode & 0xF8) == 0x58 && embedded == reg) || ((h.opcode & 0xF8) == 0x90 && (embedded == reg || reg == 0)))
                    break;
            }
        }
    }
    if (ids.size() != 1) {
        out.why = std::to_string(ids.size()) + " fields of " + cls +
                  " are loaded as a word and stored into a column's handles, not one, so which pool is the screen's canvas's is not known";
        return out;
    }
    out.fn = found.front().first;
    out.resize = resizes.front();
    out.cleared = found.front().second;
    out.canvasIdAt = *ids.begin();
    return out;
}

namespace {

// The [base + disp] a lea r64 into register `into` (0 rax ... 15 r15) loads,
// when `h` is one with no index register and no rip base.
std::optional<std::pair<int, std::int32_t>> LeaSlot(const hde64s& h, int into) {
    if (h.opcode != 0x8D || !h.rex_w || !(h.flags & F_MODRM) || h.modrm_mod == 3) return std::nullopt;
    if ((h.modrm_reg | (h.rex_r ? 8 : 0)) != into) return std::nullopt;
    int base = h.modrm_rm;
    if (h.modrm_rm == 4) {
        if (!(h.flags & F_SIB) || h.sib_index != 4 || h.rex_x || (h.modrm_mod == 0 && h.sib_base == 5)) return std::nullopt;
        base = h.sib_base;
    } else if (h.modrm_mod == 0 && h.modrm_rm == 5) {
        return std::nullopt;
    }
    const std::int32_t disp = h.modrm_mod == 1   ? static_cast<std::int8_t>(h.disp.disp8)
                              : h.modrm_mod == 2 ? static_cast<std::int32_t>(h.disp.disp32)
                                                 : 0;
    return std::make_pair(base | (h.rex_b ? 8 : 0), disp);
}

// Whether `h` may write register `reg` (0 rax ... 15 r15): a call, which may
// change rcx and rdx, or an instruction with it as its destination (mov, lea,
// the arithmetic and logic group, movzx, movsx, movsxd, cmov, xchg, pop).
bool Overwrites(const hde64s& h, int reg) {
    if (h.opcode == 0xE8 || (h.opcode == 0xFF && (h.flags & F_MODRM) && h.modrm_reg == 2)) return true;
    const int inReg = h.modrm_reg | (h.rex_r ? 8 : 0);
    const int inRm = (h.flags & F_MODRM) && h.modrm_mod == 3 ? h.modrm_rm | (h.rex_b ? 8 : 0) : -1;
    if (h.opcode == 0x0F)
        return (h.flags & F_MODRM) && ((h.opcode2 >= 0x40 && h.opcode2 <= 0x4F) || h.opcode2 == 0xB6 || h.opcode2 == 0xB7 ||
                                       h.opcode2 == 0xBE || h.opcode2 == 0xBF || h.opcode2 == 0xAF) &&
               inReg == reg;
    if (h.opcode < 0x40 && (h.opcode & 7) <= 3 && (h.flags & F_MODRM)) {
        // 00-3F with ModRM: add, or, adc, sbb, and, sub, xor, cmp; bit 1 is
        // the direction, and cmp (38-3B) writes nothing.
        if (h.opcode >= 0x38) return false;
        return (h.opcode & 2) ? inReg == reg : inRm == reg;
    }
    if ((h.opcode == 0x81 || h.opcode == 0x83) && h.modrm_reg != 7) return inRm == reg;
    if (h.opcode == 0x8B || h.opcode == 0x8D || h.opcode == 0x63) return (h.flags & F_MODRM) && inReg == reg;
    if (h.opcode == 0x89 || h.opcode == 0xC7) return inRm == reg;
    if (h.opcode == 0x87) return (h.flags & F_MODRM) && (inReg == reg || inRm == reg);
    if (h.opcode >= 0xB8 && h.opcode <= 0xBF) return ((h.opcode & 7) | (h.rex_b ? 8 : 0)) == reg;
    if (h.opcode >= 0x58 && h.opcode <= 0x5F) return ((h.opcode & 7) | (h.rex_b ? 8 : 0)) == reg;
    if (h.opcode >= 0x90 && h.opcode <= 0x97 && h.opcode != 0x90) return ((h.opcode & 7) | (h.rex_b ? 8 : 0)) == reg || reg == 0;
    return false;
}

// Whether the next instruction is reached only by a jump from elsewhere.
bool EndsFlow(const hde64s& h) {
    return h.opcode == 0xC3 || h.opcode == 0xC2 || h.opcode == 0xE9 || h.opcode == 0xEB || (h.opcode == 0xFF && (h.flags & F_MODRM) && h.modrm_reg == 4);
}

}  // namespace

SwfDrawSize FindSwfDrawSize(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& code, std::uintptr_t renderSprite) {
    constexpr std::uint32_t k1920 = 0x44F00000, k1080 = 0x44870000;
    constexpr int kRcx = 1, kRdx = 2;
    constexpr std::size_t kMaxPart = 0x10000, kCtorHead = 0x80;
    SwfDrawSize out;
    std::set<std::int32_t> found;
    std::size_t built = 0;
    for (const idt::CallRef& call : idt::RelCallRefs(mem, map.code, {renderSprite})) {
        const std::uintptr_t root = code.RootOf(call.at);
        if (!root || root == renderSprite) continue;
        // The function is read from the start of the unbroken run of its
        // parts that holds the call: the compiler splits a long function's
        // unwind entries where its stack use changes, and DOOM Eternal's
        // Render builds the context in one part (0x183cd14) and hands it over
        // in the next (0x183d022).
        std::vector<cameraunlock::memory::Range> parts = code.Parts(root);
        std::sort(parts.begin(), parts.end(), [](const cameraunlock::memory::Range& x, const cameraunlock::memory::Range& y) { return x.begin < y.begin; });
        auto in = std::find_if(parts.begin(), parts.end(), [&call](const cameraunlock::memory::Range& r) { return r.Contains(call.at); });
        if (in == parts.end()) continue;
        std::uintptr_t start = in->begin;
        while (in != parts.begin() && std::prev(in)->end == in->begin) start = (--in)->begin;
        const cameraunlock::memory::Range part{start, call.at};
        if (call.at - part.begin > kMaxPart) continue;
        // Padded with int3 so the decoder never reads past the copy.
        std::vector<std::uint8_t> b(call.at - part.begin + 5 + 16, 0xCC);
        if (!mem.Read(part.begin, b.data(), call.at - part.begin + 5)) continue;
        // Constructors called on a lea rcx slot, and the slot in rdx at the call of RenderSprite.
        std::vector<std::pair<std::pair<int, std::int32_t>, std::uintptr_t>> ctors;
        std::optional<std::pair<int, std::int32_t>> rcx, rdx;
        bool reached = false;
        for (std::size_t at = 0; at <= call.at - part.begin;) {
            hde64s h{};
            const unsigned len = hde64_disasm(&b[at], &h);
            if (!len || (h.flags & F_ERROR)) break;
            const std::uintptr_t here = part.begin + at;
            at += len;
            if (here == call.at) {
                reached = true;
                break;
            }
            if (h.opcode == 0xE8 && rcx)
                ctors.emplace_back(*rcx, here + len + static_cast<std::intptr_t>(static_cast<std::int32_t>(h.imm.imm32)));
            if (Overwrites(h, kRcx) || EndsFlow(h)) rcx.reset();
            if (Overwrites(h, kRdx) || EndsFlow(h)) rdx.reset();
            if (auto s = LeaSlot(h, kRcx)) rcx = s;
            if (auto s = LeaSlot(h, kRdx)) rdx = s;
        }
        if (!reached || !rdx) continue;
        for (const auto& [slot, ctor] : ctors) {
            if (slot != *rdx || !map.InCode(ctor)) continue;
            std::uint8_t c[kCtorHead + 16];
            std::memset(c, 0xCC, sizeof c);
            ++built;
            if (!mem.Read(ctor, c, kCtorHead)) continue;
            // mov dword ptr [rcx + disp], imm32, as far as the first call or
            // return or the first write of rcx
            std::map<std::int32_t, std::uint32_t> stores;
            for (std::size_t at = 0; at < kCtorHead;) {
                hde64s h{};
                const unsigned len = hde64_disasm(&c[at], &h);
                if (!len || (h.flags & F_ERROR) || h.opcode == 0xE8 || EndsFlow(h)) break;
                at += len;
                if (Overwrites(h, kRcx)) break;
                if (h.opcode == 0xC7 && (h.flags & F_MODRM) && h.modrm_reg == 0 && h.modrm_rm == kRcx && !h.rex_b && !h.rex_w && !h.p_66 &&
                    (h.modrm_mod == 1 || h.modrm_mod == 2))
                    stores[h.modrm_mod == 1 ? static_cast<std::int8_t>(h.disp.disp8) : static_cast<std::int32_t>(h.disp.disp32)] = h.imm.imm32;
            }
            for (const auto& [disp, value] : stores) {
                const auto next = stores.find(disp + 4);
                if (value == k1920 && next != stores.end() && next->second == k1080) found.insert(disp);
            }
        }
    }
    if (found.size() == 1) {
        out.at = *found.begin();
        return out;
    }
    out.why = found.empty() ? std::to_string(built) + " draw contexts are built on the stack and handed to idSWF::RenderSprite, and none starts at 1920 by 1080"
                            : std::to_string(found.size()) + " places in the draw contexts handed to idSWF::RenderSprite start at 1920 by 1080, not one";
    return out;
}

}  // namespace uht::idtech
