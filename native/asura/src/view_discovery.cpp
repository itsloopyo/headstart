// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "view_discovery.h"

#include <cstring>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <string>
#include <vector>

#include "function_entry.h"

namespace uht::asura::view {
namespace {

using code::Insn;

constexpr int kStack = 4;  // esp or rsp

// mov reg, [global]: 8B /r with no register in the memory operand (A1, the
// eax form, in the 32-bit build too).
std::optional<std::pair<int, Va>> GlobalLoad(const Insn& i) {
    if (i.opcode == 0xA1 && !i.modrm) {
#ifndef _WIN64
        return std::make_pair(0, static_cast<Va>(i.imm));
#else
        return std::nullopt;
#endif
    }
    if (i.opcode != 0x8B || !i.Memory()) return std::nullopt;
#ifdef _WIN64
    if (!i.rexW) return std::nullopt;
#endif
    const std::optional<Va> at = i.Absolute();
    if (!at) return std::nullopt;
    return std::make_pair(i.reg, *at);
}

// Whether `i` may leave general register `r` holding something else. What it
// does not know to leave `r` alone counts as writing it, and a byte form's
// register 4..7 (ah..bh in the 32-bit build) counts as 0..3 too.
bool MayWrite(const Insn& i, int r) {
    const std::uint8_t o = i.opcode;
    const auto names = [&](int x) { return x == r || (r < 4 && x == r + 4); };
    const bool regNames = i.modrm && names(i.reg);
    const bool rmNames = i.modrm && i.mod == 3 && names(i.rm);
    if (o == 0x0F) {
        const std::uint8_t t = i.opcode2;
        // Jumps, hints and the SSE forms whose ModRM names only xmm registers.
        if ((t >= 0x80 && t <= 0x8F) || (t >= 0x18 && t <= 0x1F) || (t >= 0x10 && t <= 0x17) || (t >= 0x28 && t <= 0x2B) || t == 0x2E ||
            t == 0x2F || (t >= 0x51 && t <= 0x6F) || (t >= 0x74 && t <= 0x7D) || t == 0x7F || t == 0xC2 || t == 0xC6 || (t >= 0xD0 && t != 0xD7))
            return false;
        return !i.modrm || regNames || rmNames;
    }
    if (o >= 0xD8 && o <= 0xDF) return o == 0xDF && i.mod == 3 && i.reg == 4 && r == 0;  // fnstsw ax
    if ((o >= 0x38 && o <= 0x3D) || o == 0x84 || o == 0x85 || o == 0xA8 || o == 0xA9 || (o >= 0x50 && o <= 0x57) || o == 0x68 || o == 0x6A ||
        (o >= 0x70 && o <= 0x7F) || o == 0x90 || o == 0xCC)
        return false;
    const bool group = o == 0x80 || o == 0x81 || o == 0x83 || o == 0x8F || o == 0xC0 || o == 0xC1 || o == 0xC6 || o == 0xC7 ||
                       (o >= 0xD0 && o <= 0xD3) || o == 0xF6 || o == 0xF7 || o == 0xFE || o == 0xFF;
    if (group) {
        if ((o == 0x80 || o == 0x81 || o == 0x83) && i.reg == 7) return false;
        if (o == 0xF6 || o == 0xF7) return i.reg >= 4 ? r == 0 || r == 2 : i.reg >= 2 && rmNames;
        if (o == 0xFF) return i.reg <= 1 ? rmNames : i.reg <= 3;  // inc, dec; a call may change any register
        return rmNames;
    }
    const bool regIsSource = o == 0x88 || o == 0x89 || (o < 0x40 && (o & 7) <= 1);
    if (i.modrm) {
        if (regIsSource) return rmNames;
        if (o == 0x86 || o == 0x87) return regNames || rmNames;
        return regNames;
    }
    if ((o >= 0xB0 && o <= 0xBF) || (o >= 0x58 && o <= 0x5F) || (o >= 0x40 && o <= 0x4F)) return names(i.reg);
    if (o >= 0x91 && o <= 0x97) return r == 0 || names(i.reg);
    return true;
}

// Where a value came from: read off `base` at `at`.
struct Read {
    int base;
    std::int32_t at;
    bool operator==(const Read&) const = default;
};

struct RotationCopy {
    int base;                // the register the nine floats are read through
    std::uint32_t rotation;  // where in the view they are stored
};

// The register the instructions after the load at `at` of the view pointer
// into `reg` copy nine floats from, and where in the view they go: each float
// is followed from its read (fld, movss or mov off a register other than the
// view's) to its store through the view's register, and the floats read at
// +4 to +0x20 of one register must land at +4 to +0x20 of one place in the
// view, which is the rotation. (The float at +0 may be read before the view
// pointer is loaded.) Nothing when no one place takes them, or two do.
std::optional<RotationCopy> CopiesRotation(const Image& image, Va at, int reg) {
    std::int64_t shift = 0;
    std::map<std::int64_t, Read> copied;  // the view's offset, and where its value was read
    std::optional<Read> x87Top;
    std::map<int, Read> gpr, xmm;
    for (int n = 0; n < 45; ++n) {
        const std::optional<Insn> i = code::TryDecode(image, at);
        if (!i) return std::nullopt;
        at = i->next;
        if ((i->opcode == 0x83 || i->opcode == 0x81) && i->mod == 3 && i->rm == reg) {
            // 66 81 adds a word, which is not widened.
            const std::int64_t imm = i->opcode == 0x81 && i->prefix66 ? static_cast<std::int64_t>(i->immRaw) : i->imm;
            if (i->reg == 0) {  // add reg, imm
                shift += imm;
                continue;
            }
            if (i->reg == 5) {  // sub reg, imm
                shift -= imm;
                continue;
            }
            break;
        }
        if (i->CallRel() || i->JmpRel() || i->opcode == 0xEB || i->Ret() || i->opcode == 0xFF) break;
        const bool viaView = i->Memory() && i->base == reg && i->index == Insn::kNone;
        const bool movss = i->opcode == 0x0F && i->prefixF3 && !i->prefix66 && !i->prefixF2;
        if (viaView) {
            std::optional<Read> from;
            if (i->opcode == 0x89 && gpr.count(i->reg)) from = gpr.at(i->reg);
            if (i->opcode == 0xD9 && i->reg == 3) from = x87Top;
            if (movss && i->opcode2 == 0x11 && xmm.count(i->reg)) from = xmm.at(i->reg);
            if (from) copied[shift + i->disp] = *from;
        }
        const bool readable = i->Memory() && i->index == Insn::kNone && i->base != Insn::kNone && i->base != Insn::kRip && i->base != reg &&
                              i->base != kStack;
        std::optional<int> gprLoaded, xmmLoaded;
        if (i->opcode >= 0xD8 && i->opcode <= 0xDF) {
            if (i->opcode == 0xD9 && i->reg == 0 && readable) x87Top = Read{i->base, i->disp};
            else x87Top.reset();
        }
        if (movss) {
            if (i->opcode2 == 0x10 && readable) xmmLoaded = i->reg;
            else if (i->opcode2 != 0x11) xmm.erase(i->reg);
        } else if (i->opcode == 0x0F && i->modrm && i->opcode2 != 0x11 && i->opcode2 != 0x29) {
            xmm.erase(i->reg);
        }
        if (i->opcode == 0x8B && readable) gprLoaded = i->reg;
        for (auto it = gpr.begin(); it != gpr.end();) it = MayWrite(*i, it->first) ? gpr.erase(it) : std::next(it);
        if (gprLoaded) gpr[*gprLoaded] = Read{i->base, i->disp};
        if (xmmLoaded) xmm[*xmmLoaded] = Read{i->base, i->disp};
        // Anything else written to the view's register ends the copy.
        if (MayWrite(*i, reg)) break;
    }
    std::vector<RotationCopy> found;
    for (const auto& [to, from] : copied) {
        if (from.at != 4 || to < 4) continue;
        bool all = true;
        for (std::int32_t d = 4; d < 36 && all; d += 4) {
            const auto it = copied.find(to - 4 + d);
            all = it != copied.end() && it->second == Read{from.base, d};
        }
        if (all) found.push_back({from.base, static_cast<std::uint32_t>(to - 4)});
    }
    if (found.size() != 1) return std::nullopt;
    return found[0];
}

// Where the instructions after the load at `at` of the view pointer into
// `reg` subtract three floats in a row of the view from something (subss, or
// fsub and fsubr of a float off the x87), up to the first call, jump or
// return or the first write to `reg`. Every such start.
std::vector<std::uint32_t> SubtractsThree(const Image& image, Va at, int reg) {
    std::set<std::int64_t> subtracted;
    for (int n = 0; n < 60; ++n) {
        const std::optional<Insn> i = code::TryDecode(image, at);
        if (!i) break;
        at = i->next;
        if (i->CallRel() || i->JmpRel() || i->opcode == 0xEB || i->Ret() || i->opcode == 0xFF) break;
        const bool through = i->Memory() && i->base == reg && i->index == Insn::kNone;
        const bool subss = i->opcode == 0x0F && i->opcode2 == 0x5C && i->prefixF3 && !i->prefix66 && !i->prefixF2;
        const bool fsub = i->opcode == 0xD8 && (i->reg == 4 || i->reg == 5);
        if (through && (subss || fsub)) subtracted.insert(i->disp);
        if (MayWrite(*i, reg)) break;
    }
    std::vector<std::uint32_t> out;
    for (const std::int64_t p : subtracted)
        if (p >= 0 && p % 4 == 0 && subtracted.count(p + 4) && subtracted.count(p + 8)) out.push_back(static_cast<std::uint32_t>(p));
    return out;
}

// Every load of `pointer` into a register: the register, and where the next instruction is.
std::vector<std::pair<int, Va>> PointerLoads(const Image& image, Va pointer) {
    std::vector<std::pair<int, Va>> out;
    for (Va at = image.Base(); at < image.End(); ++at) {
        if (!image.InCode(at) || !image.InImage(at, 16)) continue;
        const auto b = image.Read<std::uint8_t>(at);
#ifdef _WIN64
        if (b != 0x48 && b != 0x4C) continue;
#else
        if (b != 0x8B && b != 0xA1) continue;
#endif
        const std::optional<Insn> i = code::TryDecode(image, at);
        if (!i) continue;
        const std::optional<std::pair<int, Va>> load = GlobalLoad(*i);
        if (load && load->second == pointer) out.push_back({load->first, i->next});
    }
    return out;
}

// Throws unless the setter at `entry` writes `reg` before it reads it, up to
// its first call, jump or return: an argument register the backend leaves
// empty when it calls the setter must be one the setter does not take.
void LeavesUnread(const Image& image, Va entry, int reg, const char* name) {
    Va at = entry;
    for (int n = 0; n < 64; ++n) {
        const Insn i = code::Decode(image, at);
        at = i.next;
        if (i.CallRel() || i.JmpRel() || i.Ret() || i.opcode == 0xFF) return;
        const bool uses = i.base == reg || i.index == reg;
        const bool writes = !uses && ((i.modrm && i.reg == reg && (i.opcode == 0x8B || i.opcode == 0x8D)) ||
                                      (i.opcode == 0x89 && i.mod == 3 && i.rm == reg && i.reg != reg) ||
                                      (i.opcode >= 0xB8 && i.opcode <= 0xBF && i.reg == reg) ||
                                      ((i.opcode == 0x33 || i.opcode == 0x31) && i.mod == 3 && i.reg == reg && i.rm == reg));
        if (writes) return;
        // A two-byte or x87 opcode's ModRM registers are xmm or x87 ones.
        const bool gprModrm = i.modrm && i.opcode != 0x0F && (i.opcode < 0xD8 || i.opcode > 0xDF);
        // In these, ModRM.reg extends the opcode instead of naming a register.
        const bool group = i.opcode == 0x80 || i.opcode == 0x81 || i.opcode == 0x83 || i.opcode == 0x8F || i.opcode == 0xC0 ||
                           i.opcode == 0xC1 || i.opcode == 0xC6 || i.opcode == 0xC7 || (i.opcode >= 0xD0 && i.opcode <= 0xD3) ||
                           i.opcode == 0xF6 || i.opcode == 0xF7 || i.opcode == 0xFE;
        const bool reads = uses || (gprModrm && ((!group && i.reg == reg) || (i.mod == 3 && i.rm == reg))) ||
                           (!i.modrm && (i.opcode & 0xF8) == 0x50 && i.reg == reg);
        if (reads)
            throw std::runtime_error("the view's rotation setter " + source::Hex(entry) + " reads " + name + " at " + source::Hex(i.at) +
                                     " before it writes it, so it takes an argument the backend does not know");
    }
}

// The register a function reads its rotation through, as its caller hands it:
// on x64 rcx or rdx straight, or a register it copied one of them into first.
int RotationArgument(const Image& image, Va entry, int base) {
#ifdef _WIN64
    int arg = 0;
    if (base == 1 || base == 2) arg = base;
    Va at = entry;
    for (int n = 0; n < 16 && !arg; ++n) {
        const Insn i = code::Decode(image, at);
        at = i.next;
        if (i.opcode == 0x8B && i.modrm && i.mod == 3 && i.rexW && i.reg == base && (i.rm == 1 || i.rm == 2)) arg = i.rm;
    }
    if (!arg) throw std::runtime_error("the view's rotation setter " + source::Hex(entry) + " reads the rotation through a register no argument is in");
    if (arg == 2) LeavesUnread(image, entry, 1, "rcx");
    return arg;
#else
    (void)base;
    // The argument is on the stack. MSVC may pop several calls' arguments at
    // once, so one caller popping straight after the call is what shows cdecl.
    std::size_t calls = 0, popped = 0;
    for (Va at = image.Base(); at + 8 < image.End(); ++at) {
        if (!image.InCode(at) || image.Read<std::uint8_t>(at) != 0xE8) continue;
        const std::optional<Insn> i = code::TryDecode(image, at);
        if (!i || i->target != entry) continue;
        ++calls;
        const std::optional<Insn> after = code::TryDecode(image, i->next);
        // add esp, 4 or pop ecx: one argument
        if (after && ((after->opcode == 0x83 && after->mod == 3 && after->rm == 4 && after->reg == 0 && after->imm == 4) || after->opcode == 0x59))
            ++popped;
    }
    if (!calls) throw std::runtime_error("nothing calls the view's rotation setter " + source::Hex(entry) + " directly");
    if (!popped)
        throw std::runtime_error("no call to the view's rotation setter " + source::Hex(entry) +
                                 " pops one argument straight after it, so it is not a cdecl function of the rotation alone");
    LeavesUnread(image, entry, 1, "ecx");
    return 0;
#endif
}

}  // namespace

ViewFound FindView(const Image& image) {
    std::vector<ViewFound> found;
    for (Va at = image.Base(); at < image.End(); ++at) {
        if (!image.InCode(at) || !image.InImage(at, 16)) continue;
        const auto b = image.Read<std::uint8_t>(at);
#ifdef _WIN64
        if (b != 0x48 && b != 0x4C) continue;
#else
        if (b != 0x8B && b != 0xA1) continue;
#endif
        const std::optional<Insn> i = code::TryDecode(image, at);
        if (!i) continue;
        const std::optional<std::pair<int, Va>> load = GlobalLoad(*i);
        if (!load || !image.InWritable(load->second, sizeof(Va))) continue;
        const std::optional<RotationCopy> copy = CopiesRotation(image, i->next, load->first);
        if (!copy) continue;
        ViewFound f;
        f.pointer = load->second;
        f.setRotation = FunctionEntry(image, at);
        f.rotationArg = copy->base;
        f.rotation = copy->rotation;
        found.push_back(f);
    }
    if (found.empty())
        throw std::runtime_error("no function in the game's code copies a rotation into a view struct behind a pointer; this is no Asura view");
    if (found.size() > 1) {
        std::string list;
        for (const ViewFound& f : found) list += " " + source::Hex(f.setRotation) + " (pointer " + source::Hex(f.pointer) + ")";
        throw std::runtime_error("more than one function sets a view's rotation the Asura way:" + list);
    }
    ViewFound f = found.front();
    f.rotationArg = RotationArgument(image, f.setRotation, f.rotationArg);
    f.mainView = FindMainView(image, f.pointer);
    if (f.rotation % 4 != 0 || !image.InWritable(f.mainView + f.rotation, 36))
        throw std::runtime_error("the view's rotation at +" + source::Hex(f.rotation) + " is not nine aligned floats inside the main view at " +
                                 source::Hex(f.mainView));
    f.position = FindPosition(image, f.pointer, f.rotation, f.positionWhy);
    if (f.position && !image.InWritable(f.mainView + *f.position, 12)) {
        f.positionWhy = "the view's position at +" + source::Hex(*f.position) + " runs past the main view's memory";
        f.position.reset();
    }
    return f;
}

std::optional<std::uint32_t> FindPosition(const Image& image, Va pointer, std::uint32_t rotation, std::string& why) {
    std::set<std::uint32_t> places;
    for (const auto& [reg, next] : PointerLoads(image, pointer))
        for (const std::uint32_t p : SubtractsThree(image, next, reg)) places.insert(p);
    if (places.size() != 1) {
        why = std::to_string(places.size()) + " places in the view have three floats in a row subtracted through the view pointer " +
              source::Hex(pointer) + ", not one position";
        return std::nullopt;
    }
    const std::uint32_t p = *places.begin();
    if (p < rotation + 36 && rotation < p + 12) {
        why = "the three floats subtracted through the view pointer at +" + source::Hex(p) + " overlap the rotation at +" + source::Hex(rotation);
        return std::nullopt;
    }
    return p;
}

Va FindMainView(const Image& image, Va pointer) {
    std::map<Va, int> stored;
#ifdef _WIN64
    // lea reg, [rip + view] ... mov [rip + pointer], reg, read through each
    // function that refers to the pointer.
    for (Va fn : image.FunctionsReferring(pointer)) {
        std::map<int, Va> lea;
        Va at = fn;
        for (int n = 0; n < 4096; ++n) {
            const std::optional<Insn> i = code::TryDecode(image, at);
            if (!i || i->opcode == 0xCC) break;
            at = i->next;
            if (i->opcode == 0x8D && i->Memory()) {
                if (const std::optional<Va> a = i->Absolute()) lea[i->reg] = *a;
                else lea.erase(i->reg);
                continue;
            }
            if (i->opcode == 0x89 && i->rexW && i->Absolute() == pointer) {
                if (const auto l = lea.find(i->reg); l != lea.end() && image.InWritable(l->second, 4)) ++stored[l->second];
                continue;
            }
            if (i->modrm && i->mod == 3 && (i->opcode == 0x8B || i->opcode == 0x33)) lea.erase(i->reg);
            if (i->CallRel()) lea.clear();
            if (image.FunctionOf(at) != fn) break;
        }
    }
#else
    // mov dword [pointer], imm32
    std::uint8_t pattern[6] = {0xC7, 0x05};
    const auto p = static_cast<std::uint32_t>(pointer);
    std::memcpy(pattern + 2, &p, sizeof(p));
    for (Va at : image.FindAll(pattern, sizeof(pattern))) {
        if (!image.InCode(at)) continue;
        const Va value = image.Read<std::uint32_t>(at + 6);
        if (image.InWritable(value, 4)) ++stored[value];
    }
#endif
    if (stored.empty()) throw std::runtime_error("the code never stores a view in its data in the view pointer " + source::Hex(pointer));
    Va best = 0;
    int most = 0;
    bool tie = false;
    for (const auto& [view, n] : stored) {
        if (n > most) best = view, most = n, tie = false;
        else if (n == most) tie = true;
    }
    if (tie) throw std::runtime_error("two views are stored in the view pointer " + source::Hex(pointer) + " equally often");
    return best;
}

}  // namespace uht::asura::view
