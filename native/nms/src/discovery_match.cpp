// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "discovery_match.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <iterator>
#include <map>
#include <set>
#include <tuple>

#include "discovery_parts.h"

namespace uht::nms::discover {
namespace {

constexpr int kR8 = 8;
// xmm0 to xmm5 are the ones a call may change.
constexpr int kXmmVolatileEnd = 6;
// How many instructions before and after the "FSM_NOSTATE" read the slot's
// load and its test may sit.
constexpr std::size_t kNoStateWithin = 6;
// How many instructions after the FOV scale's load its multiply may come.
constexpr std::size_t kFovMulWithin = 4;

bool IsJump(const Insn& in) { return in.opcode == 0xE9 && in.relative; }

bool IsRet(const Insn& in) { return in.opcode == 0xC3 || in.opcode == 0xC2; }

// inc r64, add r64, 1 or lea r64, [r64 + 1]: what steps a loop's index on.
bool Increments(const Insn& in, int reg) {
    if (in.opcode == 0xFF && in.mod == 3 && (in.reg & 7) == 0 && in.rm == reg) return true;
    if ((in.opcode == 0x83 || in.opcode == 0x81) && in.mod == 3 && (in.reg & 7) == 0 && in.rm == reg && in.has_imm && in.imm == 1) return true;
    return insn::IsLea(in, reg) && in.base == reg && in.index == Insn::kNone && in.disp == 1;
}

// call or jmp through a register or memory (FF /2, FF /4)
bool IsIndirectBranch(const Insn& in) { return in.opcode == 0xFF && ((in.reg & 7) == 2 || (in.reg & 7) == 4); }

// add r64, imm (81 /0 or 83 /0)
bool AddsImm(const Insn& in, int reg, std::int64_t& imm) {
    if ((in.opcode != 0x81 && in.opcode != 0x83) || !in.rex_w || in.mod != 3 || in.rm != reg || (in.reg & 7) != 0 || !in.has_imm) return false;
    imm = in.imm;
    return true;
}

bool IsJcc(const Insn& in) { return in.relative && (in.opcode2 >= 0x80 && in.opcode2 <= 0x8F ? in.map == 1 : in.opcode >= 0x70 && in.opcode <= 0x7F); }

// A 0F-map instruction that may write the xmm its ModRM.reg names: any but the
// stores (movups, movaps, movdqa/movdqu, movntps to memory) and the moves out
// to a general register or memory (movd/movq r/m, xmm; movq m64, xmm). One
// that writes a general register is taken as writing the xmm of that number,
// which only ever refuses a shape.
bool WritesXmmReg(const Insn& in) {
    if (in.map != 1 || !in.has_modrm) return false;
    switch (in.opcode2) {
        case 0x11: case 0x13: case 0x17: case 0x29: case 0x2B: case 0x7F: case 0xD6: case 0xE7: return false;
        case 0x7E: return in.rep == 0xF3;
        default: return true;
    }
}

bool IsXmmStore(const Insn& in) {
    return in.map == 1 && !in.vex && in.has_modrm && in.HasMemory() && (in.opcode2 == 0x11 || in.opcode2 == 0x29 || in.opcode2 == 0x7F);
}

}  // namespace

bool IsMovRegToReg64(const Insn& in, int& dst, int& src) {
    if (!in.has_modrm || in.mod != 3 || !in.rex_w) return false;
    if (in.opcode == 0x8B) dst = in.reg, src = in.rm;
    else if (in.opcode == 0x89) dst = in.rm, src = in.reg;
    else return false;
    return true;
}

std::map<std::uint32_t, std::set<Field>> ReaderFields(const std::vector<Insn>& code) {
    std::map<std::uint32_t, std::set<Field>> out;
    std::set<int> holds{kRcx};  // registers holding the struct
    std::optional<std::int64_t> rcx = 0;  // where rcx points in the struct
    std::optional<std::uint32_t> name;    // what r8 names
    for (std::size_t i = 0; i < code.size(); ++i) {
        const Insn& in = code[i];
        if (i > 0 && in.rva != code[i - 1].rva + code[i - 1].len) {
            name.reset();
            rcx.reset();
            holds.clear();
        }
        if (insn::IsCall(in) || IsJump(in) || IsIndirectBranch(in)) {
            if (rcx && name && (insn::IsCall(in) || IsJump(in))) out[*name].insert({*rcx, in.target});
            name.reset();
            rcx.reset();
            std::erase_if(holds, [&](int r) { return insn::Clobbers(in, r); });
            if (IsJump(in) || IsIndirectBranch(in)) holds.clear();
            continue;
        }
        if (IsRet(in) || in.opcode == 0xEB) {
            name.reset();
            rcx.reset();
            holds.clear();
            continue;
        }
        int dst = -1, src = -1;
        std::int64_t imm = 0;
        if (insn::IsLea(in, kR8) && in.IsRipRelative()) name = in.RipTarget();
        else if (insn::Clobbers(in, kR8)) name.reset();
        if (insn::IsLea(in, kRcx) && in.HasMemory() && in.index == Insn::kNone && holds.count(in.base)) rcx = in.disp;
        else if (IsMovRegToReg64(in, dst, src) && dst == kRcx) rcx = holds.count(src) ? std::optional<std::int64_t>(0) : std::nullopt;
        else if (AddsImm(in, kRcx, imm)) rcx = rcx ? std::optional<std::int64_t>(*rcx + imm) : std::nullopt;
        else if (insn::Clobbers(in, kRcx)) rcx.reset();
        const bool copiesStruct = IsMovRegToReg64(in, dst, src) && dst != kRcx && holds.count(src);
        std::erase_if(holds, [&](int r) { return r != kRcx && insn::Clobbers(in, r); });
        if (copiesStruct) holds.insert(dst);
        if (!rcx || *rcx != 0) holds.erase(kRcx);
        else holds.insert(kRcx);
    }
    return out;
}

bool PassesOn(const std::vector<Insn>& from, std::uint32_t to) {
    std::set<int> holds{kRcx};
    bool passes = false;
    for (const Insn& in : from) {
        if ((insn::IsCall(in) || IsJump(in)) && in.target == to) {
            if (!holds.count(kRcx)) return false;
            passes = true;
        }
        int dst = -1, src = -1;
        const bool copies = IsMovRegToReg64(in, dst, src) && holds.count(src);
        std::erase_if(holds, [&](int r) { return insn::Clobbers(in, r); });
        if (copies) holds.insert(dst);
    }
    return passes;
}

std::optional<std::uint32_t> LookupCall(const std::vector<Insn>& code, std::uint32_t name, std::uint32_t gui) {
    using Place = std::pair<int, std::int64_t>;  // base register, displacement
    if (code.empty() || !code[0].IsRipRelative() || code[0].RipTarget() != name) return std::nullopt;
    const Insn& ref = code[0];
    bool rdxName = insn::IsLea(ref, kRdx);  // rdx at the name itself, or at what a call made of it
    std::optional<int> xmm;                  // the register the name was loaded into
    if (!rdxName && ref.map == 1 && !ref.vex && ref.has_modrm && (ref.opcode2 == 0x10 || ref.opcode2 == 0x28 || ref.opcode2 == 0x6F)) xmm = ref.reg;
    if (!rdxName && !xmm) return std::nullopt;
    std::optional<Place> stored;  // where the loaded name was stored
    std::optional<Place> rdxAt;   // the address lea put in rdx
    bool raxName = false, guiInRcx = false;
    const auto nameInRdx = [&] { return rdxName || (rdxAt && stored && *rdxAt == *stored); };
    for (std::size_t i = 1; i < code.size(); ++i) {
        const Insn& in = code[i];
        if (insn::IsCall(in)) {
            if (guiInRcx) return nameInRdx() ? std::optional<std::uint32_t>(in.target) : std::nullopt;
            // A call handed the name may turn it into the id the lookup takes
            // (the 2026-09-30 build does) and return that.
            raxName = nameInRdx();
            rdxName = false;
            rdxAt.reset();
            if (xmm && *xmm < kXmmVolatileEnd) xmm.reset();
            continue;
        }
        const bool storesHere = in.HasMemory() && in.index == Insn::kNone && stored && Place{in.base, in.disp} == *stored;
        if (IsXmmStore(in) && xmm && in.reg == *xmm && in.index == Insn::kNone && in.base != Insn::kRip) stored = Place{in.base, in.disp};
        else if (storesHere && (IsXmmStore(in) || in.opcode == 0x89 || in.opcode == 0x88 || in.opcode == 0xC7 || in.opcode == 0xC6)) stored.reset();
        if (xmm && (in.vex ? in.map == 1 && in.has_modrm && (in.reg == *xmm || in.vvvv == *xmm) : WritesXmmReg(in) && in.reg == *xmm)) xmm.reset();
        if (stored && insn::Clobbers(in, stored->first)) stored.reset();
        if (rdxAt && insn::Clobbers(in, rdxAt->first)) rdxAt.reset();
        int dst = -1, src = -1;
        if (insn::IsLea(in, kRdx)) {
            rdxName = in.IsRipRelative() && in.RipTarget() == name;
            rdxAt = !in.IsRipRelative() && in.index == Insn::kNone ? std::optional<Place>(Place{in.base, in.disp}) : std::nullopt;
        } else if (IsMovRegToReg64(in, dst, src) && dst == kRdx && src == kRax) {
            rdxName = raxName;
            rdxAt.reset();
        } else if (insn::Clobbers(in, kRdx)) {
            rdxName = false;
            rdxAt.reset();
        }
        if (insn::Clobbers(in, kRax)) raxName = false;
        if (insn::IsLea(in, kRcx))
            guiInRcx = in.HasMemory() && in.index == Insn::kNone && in.base != insn::kRsp && !in.IsRipRelative() && in.disp == static_cast<std::int64_t>(gui);
        else if (insn::Clobbers(in, kRcx)) guiInRcx = false;
    }
    return std::nullopt;
}

std::optional<Children> ChildrenOf(const std::vector<Insn>& lookup, std::int64_t name, std::string& why) {
    std::set<int> self{kRcx};
    std::map<int, std::int64_t> arrays, counts;   // register -> offset in the element
    std::map<int, std::pair<std::int64_t, int>> items;  // register -> (array, index register)
    std::map<int, int> scaled;                    // register -> the index it holds times 8
    std::map<int, std::pair<std::int64_t, std::int64_t>> datas;  // register -> (array, data offset)
    std::map<std::tuple<std::int64_t, std::int64_t>, int> nameReads;  // (array, data) -> 1 name, 2 name + 8, 3 both
    std::set<std::pair<std::int64_t, int>> indices;  // (array, index register)
    std::set<std::tuple<std::int64_t, std::int64_t, std::int64_t>> found;  // (count, array, data)
    std::set<std::pair<std::int64_t, std::int64_t>> bounded;  // (array, count)
    for (const Insn& in : lookup) {
        int dst = -1, src = -1;
        if (in.HasMemory() && in.index == Insn::kNone) {
            if (const auto d = datas.find(in.base); d != datas.end() && (in.disp == name || in.disp == name + 8))
                nameReads[{d->second.first, d->second.second}] |= in.disp == name ? 1 : 2;
        }
        // cmp index, count
        if ((in.opcode == 0x3B || in.opcode == 0x39) && in.rex_w && in.mod == 3)
            for (const auto& [reg, count] : counts)
                for (const auto& [array, index] : indices)
                    if ((in.reg == index && in.rm == reg) || (in.rm == index && in.reg == reg)) bounded.insert({array, count});
        std::optional<std::int64_t> array, count;
        std::optional<std::pair<std::int64_t, int>> item;
        std::optional<std::pair<std::int64_t, std::int64_t>> data;
        std::optional<int> scale;
        if (in.opcode == 0x8B && !in.opsize16 && in.HasMemory() && in.index == Insn::kNone && self.count(in.base)) {
            if (in.rex_w) array = in.disp;
            else count = in.disp;
        } else if (insn::IsMovRegFromMem(in, in.reg) && in.disp == 0 && arrays.count(in.base) && in.index != Insn::kNone) {
            if (in.scale == 8) item = {arrays[in.base], in.index};
            else if (in.scale == 1 && scaled.count(in.index)) item = {arrays[in.base], scaled[in.index]};
        } else if (insn::IsMovRegFromMem(in, in.reg) && in.index == Insn::kNone && items.count(in.base)) {
            data = {items[in.base].first, in.disp};
        } else if (insn::IsLea(in, in.reg) && in.base == Insn::kNone && in.index != Insn::kNone && in.scale == 8 && in.disp == 0) {
            scale = in.index;
        }
        const bool copiesSelf = IsMovRegToReg64(in, dst, src) && self.count(src);
        for (int r = 0; r < 16; ++r) {
            if (!insn::Clobbers(in, r)) continue;
            arrays.erase(r), counts.erase(r), items.erase(r), scaled.erase(r), datas.erase(r);
            self.erase(r);
            if (!Increments(in, r)) std::erase_if(indices, [&](const auto& ai) { return ai.second == r; });
        }
        if (copiesSelf) self.insert(dst);
        if (array) arrays[in.reg] = *array;
        if (count) counts[in.reg] = *count;
        if (item) {
            items[in.reg] = *item;
            indices.insert(*item);
        }
        if (data) datas[in.reg] = *data;
        if (scale) scaled[in.reg] = *scale;
    }
    for (const auto& [key, reads] : nameReads) {
        if (reads != 3) continue;
        const auto [array, data] = key;
        for (const auto& [a, count] : bounded)
            if (a == array) found.insert({count, array, data});
    }
    if (found.size() != 1) {
        why = Format("the child lookup walks %zu child arrays it bounds by a count and reads each child's name from, not one", found.size());
        return std::nullopt;
    }
    const auto [count, array, data] = *found.begin();
    return Children{static_cast<std::uint32_t>(count), static_cast<std::uint32_t>(array), static_cast<std::uint32_t>(data)};
}

void DividedSizes(const std::vector<Insn>& code, std::set<std::pair<std::uint32_t, std::uint32_t>>& out, std::set<std::uint32_t>* handed) {
    std::set<int> self{kRcx};
    std::map<int, std::uint32_t> converted;  // xmm register -> the int it holds
    for (const Insn& in : code) {
        if (in.vex && in.map == 1 && in.has_modrm && in.opcode2 != 0x11 && in.opcode2 != 0x29 && in.opcode2 != 0x2B) {
            converted.erase(in.reg);
            converted.erase(in.vvvv);
        }
        if (handed && insn::IsCall(in) && self.count(kRcx)) handed->insert(in.target);
        const bool sse = in.map == 1 && !in.vex && in.has_modrm;
        if (sse && in.opcode2 == 0x2A && in.rep == 0xF3 && !in.rex_w && in.HasMemory() && in.index == Insn::kNone && self.count(in.base) &&
            in.disp > 0) {
            converted[in.reg] = static_cast<std::uint32_t>(in.disp);
            continue;
        }
        if (sse && in.opcode2 == 0x5E && in.rep == 0xF3 && in.mod == 3 && converted.count(in.reg) && converted.count(in.rm))
            out.insert({converted[in.reg], converted[in.rm]});
        if (sse && in.opcode2 != 0x11 && in.opcode2 != 0x29 && in.opcode2 != 0x2B) converted.erase(in.reg);
        if (insn::IsCall(in) || (in.opcode == 0xFF && (in.reg & 7) == 2))
            for (int x = 0; x < kXmmVolatileEnd; ++x) converted.erase(x);
        const int dst = insn::RegRegDst(in);
        const bool copies = dst != Insn::kNone && in.rex_w && self.count(in.opcode == 0x8B ? in.rm : in.reg);
        std::erase_if(self, [&](int reg) { return insn::Clobbers(in, reg); });
        if (copies) self.insert(dst);
    }
}

std::optional<std::uint32_t> StateSlotRead(const std::vector<Insn>& code, std::size_t at, const Section& data) {
    const std::size_t lo = at > kNoStateWithin ? at - kNoStateWithin : 0, hi = std::min(code.size(), at + kNoStateWithin);
    for (std::size_t k = at; k-- > lo;) {
        std::uint32_t slot = 0;
        if (!RipLoad(code[k], code[k].reg, slot) || !data.Contains(slot, 8)) continue;
        const int reg = code[k].reg;
        const auto tests = [&](const Insn& t) { return t.opcode == 0x85 && t.rex_w && t.mod == 3 && t.reg == reg && t.rm == reg; };
        std::size_t t = k + 1;
        while (t < hi && !tests(code[t]) && !insn::Clobbers(code[t], reg)) ++t;
        if (t + 1 >= hi || !tests(code[t]) || !IsJcc(code[t + 1])) continue;
        return slot;
    }
    return std::nullopt;
}

FieldVotes CountFieldVotes(const std::map<std::int64_t, std::set<std::uint32_t>>& by, std::uint32_t mine) {
    FieldVotes v;
    for (const auto& [field, functions] : by) (field == static_cast<std::int64_t>(mine) ? v.mine : v.others) += functions.size();
    return v;
}

std::optional<std::int64_t> FovFieldBeside(const std::vector<Insn>& code, std::size_t at) {
    const Insn& load = code[at];
    if (load.map != 1 || load.vex || load.opcode2 != 0x10 || load.rep != 0xF3 || !load.IsRipRelative()) return std::nullopt;
    for (std::size_t i = at + 1; i < code.size() && i <= at + kFovMulWithin; ++i) {
        const Insn& in = code[i];
        const bool mulss = in.map == 1 && !in.vex && in.opcode2 == 0x59 && in.rep == 0xF3 && in.reg == load.reg;
        if (mulss) {
            if (!in.HasMemory() || in.IsRipRelative() || in.index != Insn::kNone || in.base == insn::kRsp) return std::nullopt;
            return in.disp;
        }
        if (insn::IsCall(in) || (in.vex ? in.map == 1 && in.has_modrm && (in.reg == load.reg || in.vvvv == load.reg) : WritesXmmReg(in) && in.reg == load.reg))
            return std::nullopt;
    }
    return std::nullopt;
}

std::optional<CanvasRule> CanvasRuleOf(const std::vector<Insn>& render, std::uint32_t globals, std::string& why) {
    int gui = Insn::kNone;
    bool globalsInRcx = false;
    std::set<int> zeroed;                 // registers cleared by xor r, r
    std::map<int, std::uint32_t> bytes;  // register: the gui byte movzx loaded into it
    std::optional<std::uint32_t> customFlag, customSize, screenFlag, sizeFn, sizeArg;
    std::optional<std::int64_t> buffer;  // where the size function writes, [rsp + buffer]
    std::map<std::int64_t, std::int64_t> stores;  // [rsp + d] = imm, after the size function's call
    std::size_t sizeCall = render.size();
    for (std::size_t i = 0; i < render.size(); ++i) {
        const Insn& in = render[i];
        if (IsRet(in)) break;
        if (sizeCall < i) {
            if (insn::IsCall(in)) break;
            if (insn::IsMovDwordImm(in) && in.IsMem(insn::kRsp)) stores[in.disp] = in.imm;
            continue;
        }
        int dst = 0, src = 0;
        if (gui == Insn::kNone) {
            if (IsMovRegToReg64(in, dst, src) && src == insn::kRcx && dst != insn::kRsp) gui = dst;
            continue;
        }
        std::uint32_t imm = 0;
        if (globalsInRcx && AddImm(in, insn::kRcx, imm) && i >= 2 && i + 2 < render.size() && insn::IsLea(render[i + 1], insn::kRdx) &&
            render[i + 1].IsMem(insn::kRsp) && insn::IsCall(render[i + 2])) {
            // test r8, r8 on a loaded gui byte, then the jump past this call
            const Insn& test = render[i - 2];
            if (!IsJcc(render[i - 1]) || test.opcode != 0x84 || test.mod != 3 || test.reg != test.rm || !bytes.count(test.reg))
                return why = "the size function's call is not taken on a gui byte's test", std::nullopt;
            screenFlag = bytes[test.reg];
            sizeArg = imm;
            sizeFn = render[i + 2].target;
            buffer = render[i + 1].disp;
            sizeCall = i + 2;
            i = sizeCall;
            continue;
        }
        // movsd xmm, [gui + customSize], just after a test of the byte customFlag for zero and a je past it
        if (in.map == 1 && in.opcode2 == 0x10 && in.rep == 0xF2 && in.IsMem(gui) && i >= 2) {
            const Insn& cmp = render[i - 2];
            const Insn& je = render[i - 1];
            const bool isJe = je.relative && ((je.map == 0 && je.opcode == 0x74) || (je.map == 1 && je.opcode2 == 0x84));
            const bool againstZero = (cmp.opcode == 0x38 && cmp.IsMem(gui) && zeroed.count(cmp.reg)) || (IsCmpByteMem(cmp, gui) && cmp.imm == 0);
            if (isJe && againstZero) {
                if (customSize) return why = "the render loads the gui's own size in two places", std::nullopt;
                customFlag = static_cast<std::uint32_t>(cmp.disp);
                customSize = static_cast<std::uint32_t>(in.disp);
            }
        }
        // What this instruction writes no longer holds what it held.
        if (insn::Clobbers(in, insn::kRcx)) globalsInRcx = false;
        for (auto it = bytes.begin(); it != bytes.end();) it = insn::Clobbers(in, it->first) ? bytes.erase(it) : std::next(it);
        for (auto it = zeroed.begin(); it != zeroed.end();) it = insn::Clobbers(in, *it) ? zeroed.erase(it) : std::next(it);
        // xor r32, r32
        if ((in.opcode == 0x33 || in.opcode == 0x31) && in.mod == 3 && in.reg == in.rm) zeroed.insert(in.reg);
        std::uint32_t target = 0;
        if (RipLoad(in, insn::kRcx, target)) globalsInRcx = target == globals;
        // movzx r32, byte [gui + flag]
        if (in.map == 1 && in.opcode2 == 0xB6 && in.IsMem(gui)) bytes[in.reg] = static_cast<std::uint32_t>(in.disp);
    }
    if (gui == Insn::kNone) return why = "the render does not keep the gui it is handed in rcx", std::nullopt;
    if (!customSize) return why = "the render has no test of the gui's own size byte before loading that size", std::nullopt;
    if (!sizeFn) return why = "the render does not hand the globals block, moved by a constant, to a size function", std::nullopt;
    const auto floatAt = [&](std::int64_t at) -> std::optional<float> {
        const auto it = stores.find(at);
        if (it == stores.end()) return std::nullopt;
        const std::uint32_t bits = static_cast<std::uint32_t>(it->second);
        float v = 0;
        std::memcpy(&v, &bits, sizeof(v));
        if (!std::isfinite(v) || v < 1.0f) return std::nullopt;
        return v;
    };
    const std::optional<float> width = floatAt(*buffer), height = floatAt(*buffer + 4);
    if (!width || !height) return why = "the render writes no fixed size where the size function writes its own", std::nullopt;
    return CanvasRule{*customFlag, *customSize, *screenFlag, *sizeFn, *sizeArg, *width, *height};
}

}  // namespace uht::nms::discover
