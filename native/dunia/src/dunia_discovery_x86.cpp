// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

// The render camera builder in the 32-bit Dunia builds: Far Cry 2's Dunia.dll
// (0x39e200 and 0x33a650, TimeDateStamp 0x4aae9636) and Far Cry 3 Blood
// Dragon's FC3.dll (0xeb494, 0x5da84291) and FC3_d3d11.dll. It is the 64-bit
// builder's function compiled for x86 as cdecl: its arguments come on the
// stack, through esp or an ebp frame, in an order that differs between
// builders, so the decoder follows the stack to tell which argument each
// register holds, and every offset is read off the code.

#include <algorithm>
#include <array>
#include <cstdio>
#include <cstring>
#include <map>
#include <set>
#include <unordered_map>
#include <vector>

#include "dunia_discovery.h"
#include "hde/hde32.h"

namespace uht::dunia {
namespace {

constexpr unsigned kEsp = 4, kEbp = 5;
// The registers a builder may take an argument in (dunia_discovery.h
// kRegisterArg): every general register but esp and ebp.
constexpr std::array<unsigned, 6> kArgRegisters{0, 1, 2, 3, 6, 7};

// `setne r8` and, within a few bytes, `mov [r32+0x20], r32`: the builder
// storing whether the source camera is anything but a perspective one. Far
// Cry 2 has `setne al; mov ecx, esi` before `mov [r+0x20], eax`, Blood Dragon
// `setne al; push ecx; push ecx`, Far Cry 3's own FC3.dll `setne cl; mov
// [esi+0x20], ecx`.
constexpr std::size_t kSetneSize = 3;
constexpr std::size_t kStoreReach = 12;
constexpr std::size_t kAnchorWindow = kSetneSize + kStoreReach + 3;

bool StoreKindAt(const std::uint8_t* p) { return p[0] == 0x89 && (p[1] & 0xC0) == 0x40 && (p[1] & 7) != 4 && p[2] == 0x20; }

bool AnchorAt(const std::uint8_t* p, std::size_t avail) {
    if (avail < kSetneSize || p[0] != 0x0F || p[1] != 0x95 || (p[2] & 0xC4) != 0xC0) return false;
    for (std::size_t i = kSetneSize; i + 3 <= avail && i <= kSetneSize + kStoreReach; ++i)
        if (StoreKindAt(p + i)) return true;
    return false;
}

// How far before the anchor the function may start (0x0f in Blood Dragon,
// 0x14 in Far Cry 3's own FC3.dll, 0x11 and 0x10 in Far Cry 2) and how much of
// it is read: the builder runs about 0x110 bytes where it calls the setters
// and 0x2d0 in Far Cry 3's own FC3.dll, which copies forward and up itself.
constexpr std::size_t kMaxPrologue = 0x60;
constexpr std::size_t kBodyBytes = 0x380;

struct Operand {
    bool memory = false;
    unsigned base = 0;
    std::int32_t disp = 0;
};

// The r/m operand as a plain [base + disp]; anything with an index register
// or an absolute address counts as not memory here.
Operand RmOperand(const hde32s& hs) {
    Operand o;
    if (!(hs.flags & F_MODRM) || hs.modrm_mod == 3) return o;
    unsigned base = hs.modrm_rm;
    if (base == 4) {
        if (!(hs.flags & F_SIB) || hs.sib_index != 4) return o;
        base = hs.sib_base;
        if (hs.modrm_mod == 0 && base == 5) return o;  // [disp32]
    } else if (hs.modrm_mod == 0 && base == 5) {
        return o;  // [disp32]
    }
    o.memory = true;
    o.base = base;
    if (hs.flags & F_DISP8) o.disp = static_cast<std::int8_t>(hs.disp.disp8);
    else if (hs.flags & F_DISP32) o.disp = static_cast<std::int32_t>(hs.disp.disp32);
    return o;
}

bool Decode(const std::uint8_t* p, hde32s& hs) { return hde32_disasm(p, &hs) != 0 && !(hs.flags & F_ERROR); }

}  // namespace

namespace {

// How many bytes an instruction's memory operand reads: a dword for the
// integer, x87 single and scalar-single forms, 8 for the double and 64-bit
// forms, 16 for anything else (an xmm load). Over-counting only copies more.
std::int32_t ReadWidth(const hde32s& hs) {
    if (hs.opcode != 0x0F) {
        if (hs.opcode == 0xD9 || hs.opcode == 0xD8 || hs.opcode == 0xDB) return 4;
        if (hs.opcode == 0xDD || hs.opcode == 0xDC) return 8;
        if (hs.opcode == 0x8A || hs.opcode == 0x88 || hs.opcode == 0x38 || hs.opcode == 0x3A || hs.opcode == 0xF6 || hs.opcode == 0xC6 ||
            hs.opcode == 0x80)
            return 1;
        return hs.p_66 ? 2 : 4;
    }
    if (hs.p_rep == 0xF3) return hs.opcode2 == 0x7E ? 8 : 4;
    if (hs.p_rep == 0xF2) return 8;
    if (hs.opcode2 == 0xB6 || hs.opcode2 == 0xBE) return 1;
    if (hs.opcode2 == 0xB7 || hs.opcode2 == 0xBF) return 2;
    return 16;
}

// A store into the render camera at `disp` of `from`, the source field last
// loaded onto the x87 stack or into the stored xmm register: the eye at
// kRenderEye and, where the build copies them itself, forward and up after
// it. False when such a store is not of a source field, which no builder does.
bool RenderStore(std::int32_t disp, const std::optional<std::int32_t>& from, std::optional<std::int32_t>& eye,
                 std::optional<std::int32_t>& forward, std::optional<std::int32_t>& up) {
    std::optional<std::int32_t>* field = nullptr;
    if (disp == static_cast<std::int32_t>(kRenderEye)) field = &eye;
    else if (disp == static_cast<std::int32_t>(kRenderForward)) field = &forward;
    else if (disp == static_cast<std::int32_t>(kRenderUp)) field = &up;
    if (!field || field->has_value()) return true;
    if (!from || *from <= 0 || (field != &eye && !eye)) return false;
    *field = from;
    return true;
}

}  // namespace

std::optional<Discovery> ReadBuilderX86(const cameraunlock::memory::Memory& mem, std::uintptr_t start) {
    std::vector<std::uint8_t> body(kBodyBytes + 16, 0xCC);
    if (!mem.Read(start, body.data(), kBodyBytes)) return std::nullopt;

    // Which argument each register holds (-1: none): a stack argument's
    // number, or kRegisterArg + the register for one handed in a register,
    // which every register but esp and ebp may be at entry. And the stack:
    // bytes pushed since entry, and that count when ebp was set to esp. After
    // a call esp is no longer followed (the callee may pop its own arguments),
    // so only an ebp frame reads arguments from then on.
    std::array<int, 8> arg;
    arg.fill(-1);
    for (const unsigned r : kArgRegisters) arg[r] = static_cast<int>(kRegisterArg + r);
    std::int32_t depth = 0;
    bool espKnown = true;
    std::optional<std::int32_t> frame;
    int highestArg = -1;
    const auto argSlot = [&](const Operand& o) -> int {
        std::int32_t d = 0;
        if (o.base == kEsp && espKnown) d = o.disp - depth - 4;
        else if (o.base == kEbp && frame) d = o.disp - *frame - 4;
        else return -1;
        if (d < 0 || d % 4) return -1;
        highestArg = std::max(highestArg, static_cast<int>(d / 4));
        return d / 4;
    };

    struct Compare {
        int arg;
        std::int32_t disp;
    };
    std::optional<Compare> compare;
    std::optional<int> src, render, viewport;
    bool viewportInts = false, viewportHeight = false;
    std::optional<std::int32_t> kind, eye, fov;
    // The register setne wrote the kind into, which the store into
    // [render + 0x20] names the render camera by.
    std::optional<unsigned> kindReg;
    // Forward and up as the builder copies them into the render camera
    // itself (Far Cry 3's own FC3.dll); Blood Dragon and Far Cry 2 hand
    // pointers to them to two setters instead (`leas` below).
    std::optional<std::int32_t> forward, up;
    // The source field last loaded onto the x87 stack, and into each xmm register.
    std::optional<std::int32_t> x87;
    std::array<std::optional<std::int32_t>, 8> xmm;
    std::vector<std::int32_t> leas;
    const auto haveUp = [&] { return leas.size() >= 2 || up.has_value(); };
    std::int32_t srcEnd = 0;  // one past the last source byte the builder reads
    const auto fromSrc = [&](const Operand& o) { return src && o.memory && arg[o.base] == *src; };
    const auto noteRead = [&](std::int32_t disp, std::int32_t size) { srcEnd = std::max(srcEnd, disp + size); };
    const auto isSrc = [&](unsigned reg) { return src && arg[reg] == *src; };

    // The scan has to reach the builder's end (its ret or the tail jump): a
    // body longer than the window would read source bytes the copy misses.
    bool ended = false;
    for (std::size_t pos = 0; pos < kBodyBytes;) {
        hde32s hs{};
        if (!Decode(body.data() + pos, hs)) return std::nullopt;
        pos += hs.len;
        const std::uint8_t op = hs.opcode;
        const bool twoByte = op == 0x0F;
        const Operand rm = RmOperand(hs);

        // Whatever the instruction, a memory operand on the source camera (lea
        // aside) is a read the copy has to hold.
        if (fromSrc(rm) && !(!twoByte && op == 0x8D)) noteRead(rm.disp, ReadWidth(hs));
        // The source camera handed on whole (pushed, or in ecx at a call)
        // would be read past what the copy holds.
        if (!twoByte && ((op >= 0x50 && op <= 0x57 && isSrc(op - 0x50)) || (op == 0xFF && hs.modrm_reg == 6 && rm.memory && argSlot(rm) >= 0 && src && argSlot(rm) == *src)))
            return std::nullopt;
        if (!twoByte && (op == 0xE8 || op == 0xE9 || (op == 0xFF && (hs.modrm_reg == 2 || hs.modrm_reg == 4))) && isSrc(1)) return std::nullopt;
        // ... or stored into an outgoing argument slot.
        if (!twoByte && op == 0x89 && rm.memory && rm.base == 4 && isSrc(hs.modrm_reg)) return std::nullopt;

        if (!twoByte) {
            if (op == 0xC3) {
                ended = true;
                break;
            }
            if (op == 0xC2) return std::nullopt;  // pops its own arguments: not the cdecl builder
            if (op == 0xE9 && haveUp()) {  // the tail call that finishes the render camera
                ended = true;
                break;
            }
            if (op >= 0x50 && op <= 0x57) { depth += 4; continue; }
            if (op == 0x6A || op == 0x68 || (op == 0xFF && hs.modrm_reg == 6)) { depth += 4; continue; }
            if (op >= 0x58 && op <= 0x5F) { depth -= 4; arg[op - 0x58] = -1; continue; }
            if (op == 0x8F) { depth -= 4; continue; }  // pop [m]
            if (op == 0xC9) { espKnown = false; arg[kEbp] = -1; frame.reset(); continue; }  // leave
            if (op == 0xE8 || (op == 0xFF && hs.modrm_reg == 2)) {
                arg[0] = arg[1] = arg[2] = -1;  // eax, ecx, edx do not survive a call
                espKnown = false;
                continue;
            }
            if ((op == 0x83 || op == 0x81) && hs.modrm_mod == 3) {
                if (hs.modrm_rm == kEsp) {
                    const std::int32_t imm = op == 0x83 ? static_cast<std::int8_t>(hs.imm.imm8) : static_cast<std::int32_t>(hs.imm.imm32);
                    if (hs.modrm_reg == 5) depth += imm;
                    else if (hs.modrm_reg == 0) depth -= imm;
                    else espKnown = false;  // and esp, -16
                } else if (hs.modrm_reg != 7) {
                    arg[hs.modrm_rm] = -1;
                } else {
                    compare.reset();
                }
                continue;
            }
            // mov ebp, esp
            if ((op == 0x8B && hs.modrm_mod == 3 && hs.modrm_reg == kEbp && hs.modrm_rm == kEsp) ||
                (op == 0x89 && hs.modrm_mod == 3 && hs.modrm_rm == kEbp && hs.modrm_reg == kEsp)) {
                if (!espKnown) return std::nullopt;
                frame = depth;
                continue;
            }
            // Register copies carry the arguments along; one into esp leaves it unfollowed.
            if ((op == 0x8B || op == 0x89) && hs.modrm_mod == 3) {
                const unsigned dst = op == 0x8B ? hs.modrm_reg : hs.modrm_rm;
                const unsigned from = op == 0x8B ? hs.modrm_rm : hs.modrm_reg;
                if (dst == kEsp) espKnown = false;
                arg[dst] = arg[from];
                continue;
            }
            if (op == 0x8B && rm.memory) {
                arg[hs.modrm_reg] = argSlot(rm);
                continue;
            }
            if (op == 0x8B) {  // a load from an absolute or indexed address
                if (hs.modrm_reg == kEsp) espKnown = false;
                arg[hs.modrm_reg] = -1;
                continue;
            }
            if (op == 0x8D && rm.memory) {
                if (fromSrc(rm) && eye) {
                    leas.push_back(rm.disp);
                    noteRead(rm.disp, 0xc);
                }
                if (hs.modrm_reg == kEsp) espKnown = false;
                arg[hs.modrm_reg] = -1;
                continue;
            }
            // cmp dword [arg + d], r32 / imm: the kind, if setne follows. Any
            // other compare or test is the one setne would read.
            if (op == 0x39 || op == 0x3B || ((op == 0x83 || op == 0x81) && hs.modrm_reg == 7) || op == 0x38 || op == 0x3A ||
                op == 0x3C || op == 0x3D || op == 0x84 || op == 0x85 || op == 0xA8 || op == 0xA9 ||
                ((op == 0xF6 || op == 0xF7) && hs.modrm_reg == 0)) {
                const bool kindCompare = (op == 0x39 || op == 0x3B || op == 0x83 || op == 0x81) && rm.memory && arg[rm.base] >= 0;
                if (kindCompare) compare = Compare{arg[rm.base], rm.disp};
                else compare.reset();
                continue;
            }
            if (op == 0x89 && rm.memory && kindReg && hs.modrm_reg == *kindReg && rm.disp == 0x20 && src && !render) {
                if (arg[rm.base] >= 0 && arg[rm.base] != *src) render = arg[rm.base];
                continue;
            }
            // fld dword [src + d]; fst/fstp dword [render + 0x1f0]
            if (op == 0xD9 && rm.memory) {
                if (hs.modrm_reg == 0) {
                    x87 = fromSrc(rm) ? std::optional<std::int32_t>(rm.disp) : std::nullopt;
                } else if ((hs.modrm_reg == 2 || hs.modrm_reg == 3) && render && arg[rm.base] == *render) {
                    if (!RenderStore(rm.disp, x87, eye, forward, up)) return std::nullopt;
                }
                continue;
            }
            if ((op == 0xD8 || op == 0xDC || op == 0xDD || op == 0xDB) && rm.memory) {
                if (op == 0xDD && hs.modrm_reg == 0) x87.reset();  // fld qword
                continue;
            }
            // Anything else that writes a general register drops what it held.
            if (hs.flags & F_MODRM) {
                const bool toReg = op == 0x03 || op == 0x0B || op == 0x13 || op == 0x1B || op == 0x23 || op == 0x2B || op == 0x33 ||
                                   op == 0x69 || op == 0x6B || op == 0x8A || op == 0x8C;
                const bool toRm = hs.modrm_mod == 3 &&
                                  (op == 0x01 || op == 0x09 || op == 0x11 || op == 0x19 || op == 0x21 || op == 0x29 || op == 0x31 ||
                                   op == 0x88 || op == 0xC0 || op == 0xC1 || op == 0xD0 || op == 0xD1 || op == 0xD2 || op == 0xD3 ||
                                   op == 0xC6 || op == 0xC7 || ((op == 0xF6 || op == 0xF7) && hs.modrm_reg >= 2) || op == 0xFE ||
                                   (op == 0xFF && hs.modrm_reg <= 1));
                if (toReg) arg[hs.modrm_reg & 7] = -1;
                if (toRm) arg[hs.modrm_rm & 7] = -1;
                if (op == 0x86 || op == 0x87) {
                    arg[hs.modrm_reg] = -1;
                    if (hs.modrm_mod == 3) arg[hs.modrm_rm] = -1;
                }
                if (toReg && (hs.modrm_reg & 7) == kEsp) espKnown = false;
                if (toRm && hs.modrm_rm == kEsp && op != 0xC7) espKnown = false;
            }
            // The short forms that write eax: mov eax, [abs]; op eax, imm32 or
            // al, imm8; cwde.
            if (op == 0xA1 || op == 0x98 || (op < 0x38 && ((op & 7) == 4 || (op & 7) == 5))) arg[0] = -1;
            if (op >= 0x40 && op <= 0x4F) arg[op & 7] = -1;
            else if (op >= 0x91 && op <= 0x97) { arg[0] = -1; arg[op & 7] = -1; }
            else if (op == 0x99) arg[2] = -1;  // cdq
            if ((op == 0xF6 || op == 0xF7) && hs.modrm_reg >= 4) arg[0] = arg[2] = -1;  // mul, div
            else if (op >= 0xB0 && op <= 0xB3) arg[op & 3] = -1;
            else if (op >= 0xB8 && op <= 0xBF) arg[op & 7] = -1;
            continue;
        }

        // setne r8: al, cl, dl or bl
        if (hs.opcode2 == 0x95 && hs.modrm_mod == 3) {
            arg[hs.modrm_rm & 3] = -1;  // ah to bh are part of eax to ebx too
            if (hs.modrm_rm > 3) continue;
            if (compare && !src) {
                src = compare->arg;
                kind = compare->disp;
                kindReg = hs.modrm_rm;
                noteRead(compare->disp, 4);
            }
            continue;
        }
        if (hs.opcode2 >= 0xC8 && hs.opcode2 <= 0xCF) {  // bswap
            arg[hs.opcode2 & 7] = -1;
            continue;
        }
        if ((hs.opcode2 >= 0x90 && hs.opcode2 <= 0x9F) && hs.modrm_mod == 3) {
            arg[hs.modrm_rm & 3] = -1;  // other setcc
            continue;
        }
        if (hs.opcode2 == 0xB6 || hs.opcode2 == 0xB7 || hs.opcode2 == 0xBE || hs.opcode2 == 0xBF || hs.opcode2 == 0xAF ||
            (hs.opcode2 >= 0x40 && hs.opcode2 <= 0x4F) || (hs.p_rep == 0xF3 && (hs.opcode2 == 0x2C || hs.opcode2 == 0x2D)) ||
            (hs.p_66 && hs.opcode2 == 0x7E) || hs.opcode2 == 0x50 || hs.opcode2 == 0xC5 || hs.opcode2 == 0xD7) {
            if (hs.p_66 && hs.opcode2 == 0x7E) arg[hs.modrm_rm & 7] = -1;  // movd r32, xmm
            else arg[hs.modrm_reg & 7] = -1;
            continue;
        }
        // The viewport's height: any scalar operation on its second element
        // (divss in Far Cry 3 and Far Cry 2's float builder, cvtsi2ss in the other).
        if (hs.p_rep == 0xF3 && rm.memory && viewport && arg[rm.base] == *viewport && rm.disp == 4) viewportHeight = true;
        // movss xmm, [m] and cvtsi2ss xmm, [m]: the viewport's size, a source
        // field or (after up) the FOV; movss [render + 0x1f0], xmm: the eye.
        if (hs.p_rep == 0xF3 && rm.memory && (hs.opcode2 == 0x10 || hs.opcode2 == 0x2A)) {
            const int a = arg[rm.base];
            xmm[hs.modrm_reg & 7] = std::nullopt;
            if (fromSrc(rm)) {
                xmm[hs.modrm_reg & 7] = rm.disp;
                if (hs.opcode2 == 0x10 && haveUp() && !fov) fov = rm.disp;
            } else if (a >= 0 && render && a != *render && src && a != *src) {
                if (rm.disp == 0 && !viewport) {
                    viewport = a;
                    viewportInts = hs.opcode2 == 0x2A;
                }
            }
            continue;
        }
        if (hs.p_rep == 0xF3 && hs.opcode2 == 0x11 && rm.memory && render && arg[rm.base] == *render) {
            if (!RenderStore(rm.disp, xmm[hs.modrm_reg & 7], eye, forward, up)) return std::nullopt;
            continue;
        }
        // Any other write to an xmm register drops the source field it held.
        if (hs.flags & F_MODRM) {
            const bool storeForm = hs.opcode2 == 0x11 || hs.opcode2 == 0x29 || hs.opcode2 == 0x13 || hs.opcode2 == 0x17 ||
                                   hs.opcode2 == 0x2B || hs.opcode2 == 0x7F || (hs.p_66 && hs.opcode2 == 0xD6) ||
                                   (hs.p_66 && hs.opcode2 == 0x7E);
            if (!storeForm) xmm[hs.modrm_reg & 7] = std::nullopt;
            else if (hs.modrm_mod == 3) xmm[hs.modrm_rm & 7] = std::nullopt;
        }
    }
    if (!ended) return std::nullopt;
    // Forward and up both handed to setters and copied: not a builder read.
    if (leas.size() >= 2 && (forward || up)) return std::nullopt;
    if (leas.size() >= 2) {
        forward = leas[0];
        up = leas[1];
    }
    if (!src || !kind || !render || !eye || !viewport || !viewportHeight || !fov || !forward || !up) return std::nullopt;
    if (*up != *forward + 0xc || *eye + 0xc > *forward || *kind < 0 || *fov < 0) return std::nullopt;
    // The detour forwards six stack arguments and indexes them by these.
    const auto beyond = [](int a) { return !IsRegisterArg(static_cast<unsigned>(a)) && a >= static_cast<int>(kMaxBuilderArgsX86); };
    if (highestArg >= static_cast<int>(kMaxBuilderArgsX86) || beyond(*src) || beyond(*render) || beyond(*viewport)) return std::nullopt;
    Discovery d;
    d.builder = start;
    d.x86 = true;
    d.layout.eye = static_cast<std::uint32_t>(*eye);
    d.layout.forwardAt = static_cast<std::uint32_t>(*forward);
    d.layout.upAt = static_cast<std::uint32_t>(*up);
    d.layout.kind = static_cast<std::uint32_t>(*kind);
    d.layout.fov = static_cast<std::uint32_t>(*fov);
    d.layout.copied = static_cast<std::uint32_t>(srcEnd);
    d.args = {static_cast<unsigned>(*src), static_cast<unsigned>(*render), static_cast<unsigned>(*viewport), viewportInts};
    return d;
}

namespace {

// The function starts the anchor may belong to, closest first: after a ret,
// a `ret n` or int3 padding (Far Cry 2 pads with int3s, Far Cry 3 lays
// functions end to end), from where the instructions land on the anchor.
std::vector<std::uintptr_t> StartsBefore(const cameraunlock::memory::Memory& mem, std::uintptr_t anchor) {
    // The window back from the anchor, cut to what reads: a function near the
    // start of a section has less before it.
    std::size_t span = kMaxPrologue + 3;
    std::vector<std::uint8_t> bytes(span);
    while (span > 3 && !mem.Read(anchor - span, bytes.data(), span)) span = span > 19 ? span - 16 : 3;
    if (span <= 3) return {};
    bytes.resize(span);
    const std::size_t maxBack = span - 3;
    const std::uintptr_t from = anchor - span;
    std::vector<std::uintptr_t> starts;
    for (std::size_t back = 1; back <= maxBack; ++back) {
        const std::size_t at = bytes.size() - back;
        const bool afterRet = bytes[at - 1] == 0xC3 || bytes[at - 1] == 0xCC || (bytes[at - 3] == 0xC2 && bytes[at - 1] == 0x00);
        if (!afterRet) continue;
        std::size_t pos = at;
        while (pos < bytes.size()) {
            std::array<std::uint8_t, 16> ins{};
            hde32s hs{};
            if (!mem.Read(from + pos, ins.data(), ins.size()) || !Decode(ins.data(), hs)) break;
            pos += hs.len;
        }
        if (pos == bytes.size()) starts.push_back(from + at);
    }
    return starts;
}

// Every `call rel32` in the module's code followed by `add esp, n`: the
// functions called as cdecl, whose callers clear the arguments. A start the
// shape alone found (a stray C3 inside an instruction reads like a ret before
// it) is a function only if the module calls it, and a builder the hook calls
// as cdecl has to be one its callers clear the stack after: Far Cry 3's six
// callers of 0xeb494 `add esp, 0x14`, Far Cry 2's of 0x39e200 0x10 and 0x18,
// of 0x33a650 0xc.
// Each target maps to the most any of its callers clears, which bounds how many
// arguments it can be handed.
std::unordered_map<std::uintptr_t, unsigned> CdeclCallTargets(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module) {
    constexpr std::size_t kChunk = 0x400000, kCallAndAdd = 8;
    std::unordered_map<std::uintptr_t, unsigned> targets;
    std::vector<std::uint8_t> buffer(kChunk + kCallAndAdd);
    for (const cameraunlock::memory::Range& r : module.code) {
        for (std::uintptr_t at = r.begin; at < r.end; at += kChunk) {
            const std::size_t want = std::min<std::size_t>(kChunk + kCallAndAdd, r.end - at);
            if (want < kCallAndAdd || !mem.Read(at, buffer.data(), want)) continue;
            const std::size_t limit = std::min<std::size_t>(kChunk, want - kCallAndAdd + 1);
            for (std::size_t i = 0; i < limit; ++i) {
                const std::uint8_t* p = buffer.data() + i;
                if (p[0] != 0xE8 || p[5] != 0x83 || p[6] != 0xC4 || p[7] == 0 || (p[7] & 3) || p[7] >= 0x80) continue;
                std::int32_t rel = 0;
                std::memcpy(&rel, p + 1, sizeof(rel));
                const std::uintptr_t to = static_cast<std::uintptr_t>(static_cast<std::intptr_t>(at + i + 5) + rel);
                if (module.InCode(to)) targets[to] = std::max(targets[to], static_cast<unsigned>(p[7]));
            }
        }
    }
    return targets;
}

// The most any caller of `target` clears when its callers do not clear it
// straight after the call, as whole-program optimisation lays some out (Far
// Cry 3's own FC3.dll: `call builder; mov eax, [esp + 0x28]; add esp, 8`):
// `add esp, n` within a few instructions of the call, with nothing between
// that moves esp, calls, jumps or returns. Nothing when no caller does.
std::optional<unsigned> ClearedLater(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, std::uintptr_t target) {
    constexpr std::size_t kChunk = 0x400000, kTail = 5 + 4 * 15;
    constexpr int kMaxBetween = 3;
    std::optional<unsigned> most;
    std::vector<std::uint8_t> buffer(kChunk + kTail);
    for (const cameraunlock::memory::Range& r : module.code) {
        for (std::uintptr_t at = r.begin; at < r.end; at += kChunk) {
            const std::size_t want = std::min<std::size_t>(kChunk + kTail, r.end - at);
            if (want < kTail || !mem.Read(at, buffer.data(), want)) continue;
            const std::size_t limit = std::min<std::size_t>(kChunk, want - kTail + 1);
            for (std::size_t i = 0; i < limit; ++i) {
                const std::uint8_t* p = buffer.data() + i;
                if (p[0] != 0xE8) continue;
                std::int32_t rel = 0;
                std::memcpy(&rel, p + 1, sizeof(rel));
                if (static_cast<std::uintptr_t>(static_cast<std::intptr_t>(at + i + 5) + rel) != target) continue;
                std::size_t pos = 5;
                for (int n = 0; n <= kMaxBetween; ++n) {
                    hde32s hs{};
                    if (!Decode(p + pos, hs)) break;
                    pos += hs.len;
                    const std::uint8_t op = hs.opcode;
                    if (op == 0x83 && hs.modrm_mod == 3 && hs.modrm_rm == kEsp && hs.modrm_reg == 0) {
                        const auto n8 = static_cast<std::int8_t>(hs.imm.imm8);
                        if (n8 > 0 && !(n8 & 3)) most = std::max(most.value_or(0u), static_cast<unsigned>(n8));
                        break;
                    }
                    // Only moves, lea, compares and inc or dec may lie between, none into esp.
                    const bool toEsp = ((op == 0x8B || op == 0x8D) && hs.modrm_reg == kEsp) || (op == 0x89 && hs.modrm_mod == 3 && hs.modrm_rm == kEsp) ||
                                       (op >= 0x40 && op <= 0x4F && (op & 7) == kEsp);
                    const bool plain = op == 0x8B || op == 0x8D || op == 0x89 || op == 0x39 || op == 0x3B || op == 0x85 || (op >= 0x40 && op <= 0x4F);
                    if (!plain || toEsp) break;
                }
            }
        }
    }
    return most;
}

}  // namespace

ResultX86 DiscoverX86(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module) {
    constexpr std::size_t kChunk = 0x400000;
    std::vector<std::uint8_t> buffer(kChunk + kAnchorWindow);
    std::set<std::uintptr_t> starts;
    std::map<std::uintptr_t, Discovery> builders;
    std::size_t anchors = 0, uncalled = 0;
    // Built the first time a start has the builder's shape: every function
    // the module calls directly and then clears the arguments of.
    std::optional<std::unordered_map<std::uintptr_t, unsigned>> cleared;
    const auto onAnchor = [&](std::uintptr_t anchor) {
        ++anchors;
        for (const std::uintptr_t s : StartsBefore(mem, anchor)) {
            starts.insert(s);
            const auto d = ReadBuilderX86(mem, s);
            if (!d) continue;
            if (!cleared) cleared = CdeclCallTargets(mem, module);
            const auto called = cleared->find(s);
            const std::optional<unsigned> clears =
                called != cleared->end() ? std::optional<unsigned>(called->second) : ClearedLater(mem, module, s);
            if (!clears) {
                ++uncalled;
                continue;
            }
            // A caller that clears more than the six dwords the detour forwards
            // may have pushed an argument the builder reads past them.
            if (*clears > kMaxBuilderArgsX86 * 4) {
                ++uncalled;
                continue;
            }
            builders.emplace(d->builder, *d);
            return;
        }
    };
    const auto scan = [&](const std::uint8_t* data, std::size_t n, std::size_t limit, std::uintptr_t at) {
        for (std::size_t i = 0; i < limit && i < n; ++i)
            if (data[i] == 0x0F && AnchorAt(data + i, n - i)) onAnchor(at + i);
    };
    for (const cameraunlock::memory::Range& r : module.code) {
        for (std::uintptr_t at = r.begin; at < r.end; at += kChunk) {
            const std::size_t limit = std::min<std::size_t>(kChunk, r.end - at);
            const std::size_t want = std::min<std::size_t>(kChunk + kAnchorWindow, r.end - at);
            if (!mem.Read(at, buffer.data(), want)) {
                for (std::uintptr_t page = at; page < at + limit; page += 0x1000) {
                    std::size_t n = std::min<std::size_t>(0x1000 + kAnchorWindow, r.end - page);
                    std::vector<std::uint8_t> p(n);
                    if (!mem.Read(page, p.data(), n)) {
                        // The next page may be the one that fails.
                        n = std::min<std::size_t>(0x1000, r.end - page);
                        if (!mem.Read(page, p.data(), n)) continue;
                    }
                    scan(p.data(), n, std::min<std::size_t>(0x1000, n), page);
                }
                continue;
            }
            scan(buffer.data(), want, limit, at);
        }
    }
    ResultX86 result;
    for (const auto& [start, d] : builders) result.found.push_back(d);
    if (result.found.empty()) {
        char why[256];
        std::snprintf(why, sizeof(why),
                      "no 32-bit render camera builder (%zu anchors, %zu function starts, none with its shape and a caller that clears its "
                      "arguments; %zu with the shape and no such caller)",
                      anchors, starts.size(), uncalled);
        result.why = why;
    }
    return result;
}

}  // namespace uht::dunia
