// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "creation_code_internal.h"

#include <algorithm>
#include <array>
#include <bit>
#include <cstring>
#include <set>
#include <string>
#include <tuple>
#include <vector>

namespace uht::creation::code {

namespace {

// or dword [rcx + x], imm (ext 1) or and dword [rcx + x], imm (ext 4), on a
// dword: the flag store a menu's stack virtuals make.
bool FlagOp(const Insn& in, int ext, std::int64_t& at, std::uint32_t& imm) {
    if (in.map != 0 || (in.opcode != 0x81 && in.opcode != 0x83) || !in.has_imm || in.rex_w || in.opsize16 || !in.IsMem(kRcx) ||
        (in.reg & 7) != ext || in.disp <= 0)
        return false;
    at = in.disp;
    imm = static_cast<std::uint32_t>(in.imm);
    return true;
}

// The bit the function sets (or clears, `set` false) at [rcx + at] before it
// calls anything or returns; 0 for none.
std::uint32_t FlagBit(const Insns& body, bool set, std::int64_t& at) {
    for (const Insn& in : body) {
        std::uint32_t imm = 0;
        if (FlagOp(in, set ? 1 : 4, at, imm)) {
            const std::uint32_t bit = set ? imm : ~imm;
            return std::popcount(bit) == 1 ? bit : 0;
        }
        if (insn::IsCall(in) || IsIndirectCall(in) || EndsBlock(in)) return 0;
    }
    return 0;
}

// The complete object locator before a primary vtable, and in its class
// hierarchy the type descriptor of each base, the class itself first, with
// its displacement in the object.
struct Base {
    std::uint32_t typeDescriptor = 0;
    std::int32_t mdisp = 0;
    std::int32_t pdisp = 0;
};

bool Bases(const Image& img, std::uint32_t vtable, std::vector<Base>& out, Fail& fail) {
    if (!img.Rdata().Contains(vtable - 8, 8)) return fail("rtti: the vtable at 0x%X has no locator before it", vtable);
    std::uint64_t colPtr = 0;
    std::memcpy(&colPtr, img.At(vtable - 8), 8);
    const std::uint64_t col = colPtr - img.PointerBase();
    if (colPtr < img.PointerBase() || !img.Rdata().Contains(col, 24) || img.U32(static_cast<std::uint32_t>(col)) != 1)
        return fail("rtti: the vtable at 0x%X has no complete object locator before it", vtable);
    const std::uint32_t chd = img.U32(static_cast<std::uint32_t>(col) + 16);
    if (!img.Has(chd, 16)) return fail("rtti: the vtable at 0x%X names no class hierarchy", vtable);
    const std::uint32_t count = img.U32(chd + 8), array = img.U32(chd + 12);
    if (count == 0 || count > 512 || !img.Has(array, count * 4ull))
        return fail("rtti: the class hierarchy at 0x%X lists %u bases", chd, count);
    out.clear();
    for (std::uint32_t k = 0; k < count; ++k) {
        const std::uint32_t bcd = img.U32(array + k * 4);
        if (!img.Has(bcd, 16)) return fail("rtti: base %u of the class hierarchy at 0x%X does not read", k, chd);
        out.push_back({img.U32(bcd), static_cast<std::int32_t>(img.U32(bcd + 8)), static_cast<std::int32_t>(img.U32(bcd + 12))});
    }
    return true;
}

std::string NameOf(const Image& img, std::uint32_t typeDescriptor) {
    std::string name;
    for (std::uint32_t at = typeDescriptor + 16; img.Has(at, 1) && img.U8(at) != 0 && name.size() < 512; ++at)
        name.push_back(static_cast<char>(img.U8(at)));
    return name;
}

bool CallsOrJumpsTo(const Insns& body, std::uint32_t target) {
    for (const Insn& in : body)
        if ((insn::IsCall(in) || (in.opcode == 0xE9 && in.relative)) && in.target == target) return true;
    return false;
}

bool CallsScope(const Insns& body, const Scope& scope) {
    bool init = false, apply = false;
    for (const Insn& in : body) {
        if (!insn::IsCall(in)) continue;
        init = init || in.target == scope.init;
        apply = apply || in.target == scope.apply;
    }
    return init && apply;
}

// Whether an SSE or AVX instruction is seen to leave xmm`reg` changed: the
// 0F-map moves, conversions and float arithmetic that write their ModRM.reg
// operand, and the register forms of the stores that write their ModRM.rm one.
// A subset: the integer forms and the 0F 38 and 0F 3A maps (FMA, insertps)
// are not counted, so a time written only by those is not seen and the finder
// refuses rather than guesses.
bool WritesXmm(const Insn& in, int reg) {
    if (in.map != 1 || !in.has_modrm) return false;
    const std::uint8_t op = in.opcode2;
    if ((op == 0x11 || op == 0x29) && in.mod == 3) return in.rm == reg;
    const bool writesReg = op == 0x10 || op == 0x12 || op == 0x14 || op == 0x15 || op == 0x16 || op == 0x28 || op == 0x2A ||
                           (op >= 0x51 && op <= 0x5F) || op == 0xC2 || op == 0xC6;
    return writesReg && in.reg == reg;
}

// mov dl, 1 or mov edx, 1.
bool SetsDlToOne(const Insn& in) {
    if (in.map != 0 || !in.has_imm || in.imm != 1) return false;
    const int r = (in.opcode & 7) | (in.rex_b ? 8 : 0);
    return (in.opcode == 0xB2 || in.opcode == 0xBA) && r == kRdx;
}

// test byte [m + disp], imm8 or test dword [m + disp], imm32, with no index.
bool TestsFlag(const Insn& in, std::int64_t at, std::uint32_t flag) {
    if (in.map != 0 || (in.opcode != 0xF6 && in.opcode != 0xF7) || !in.HasMemory() || (in.reg & 7) != 0 || in.index != Insn::kNone ||
        in.base == Insn::kRip || !in.has_imm)
        return false;
    if (in.opcode == 0xF7) return !in.opsize16 && in.disp == at && static_cast<std::uint32_t>(in.imm) == flag;
    const int bit = std::countr_zero(flag);
    return in.disp == at + bit / 8 && static_cast<std::uint8_t>(in.imm) == (1u << (bit % 8));
}

}  // namespace

bool FindMenuStack(const Image& img, const Analysis& an, const std::string& cls, MenuStack& out, Fail& fail) {
    std::uint32_t vtable = 0;
    if (!FindVtable(img, MangledClass(cls), vtable, fail)) return false;
    const std::vector<std::uint32_t> virtuals = Virtuals(img, vtable);
    std::set<std::tuple<int, std::int64_t, std::uint32_t>> pairs;
    for (std::size_t s = 0; s + 1 < virtuals.size(); ++s) {
        std::int64_t setAt = 0, clearAt = 0;
        const std::uint32_t set = FlagBit(an.Body(virtuals[s]), true, setAt);
        if (!set) continue;
        const std::uint32_t clear = FlagBit(an.Body(virtuals[s + 1]), false, clearAt);
        if (clear == set && clearAt == setAt) pairs.emplace(static_cast<int>(s), setAt, set);
    }
    if (pairs.size() != 1) {
        std::string list;
        for (const auto& [s, at, bit] : pairs) list += (list.empty() ? "" : ", ") + std::to_string(s) + " (+" + Hex(at) + " bit " + Hex(bit) + ")";
        return fail("menu stack: expected one pair of %s's slots setting and then clearing one bit of the menu, found %zu%s%s", cls.c_str(),
                    pairs.size(), list.empty() ? "" : ": ", list.c_str());
    }
    out.opened = std::get<0>(*pairs.begin());
    out.closed = out.opened + 1;
    out.flagAt = std::get<1>(*pairs.begin());
    out.flag = std::get<2>(*pairs.begin());
    return true;
}

bool FindMenuFrame(const Image& img, const Analysis& an, const MenuStack& stack, const std::string& movieClass, MenuFrame& out,
                   Fail& fail) {
    std::uint32_t movieVtable = 0, menuVtable = 0;
    if (!FindVtable(img, MangledClass(movieClass), movieVtable, fail) ||
        !FindVtable(img, MangledClass("IMenu"), menuVtable, fail))
        return false;
    const std::size_t movieSlots = Virtuals(img, movieVtable).size(), menuSlots = Virtuals(img, menuVtable).size();

    // The functions holding a test of the flag, found by the bytes that end
    // the instruction (its displacement and immediate) and read back whole.
    const int bit = std::countr_zero(stack.flag);
    const std::int64_t byteAt = stack.flagAt + bit / 8;
    std::set<std::uint32_t> fns;
    const auto collect = [&](std::int64_t disp, const std::vector<std::uint8_t>& imm, std::uint8_t opcode) {
        std::vector<std::uint8_t> needle;
        const bool short8 = disp >= -0x80 && disp < 0x80;
        for (int k = 0; k < (short8 ? 1 : 4); ++k) needle.push_back(static_cast<std::uint8_t>(static_cast<std::uint64_t>(disp) >> (8 * k)));
        needle.insert(needle.end(), imm.begin(), imm.end());
        const auto isModrm = [&](std::uint8_t m) { return (m >> 6) == (short8 ? 1 : 2) && ((m >> 3) & 7) == 0; };
        for (const std::uint32_t at : img.Find(img.Text(), needle.data(), needle.size())) {
            if (at < img.Text().rva + 3) continue;
            // F6 modrm disp imm, or F6 modrm sib disp imm with a base of
            // rsp or r12 and no index.
            const std::uint8_t m = img.U8(at - 1), sib = img.U8(at - 1), sibModrm = img.U8(at - 2);
            const bool plain = img.U8(at - 2) == opcode && isModrm(m) && (m & 7) != 4;
            const bool withSib = img.U8(at - 3) == opcode && isModrm(sibModrm) && (sibModrm & 7) == 4 && ((sib >> 3) & 7) == 4;
            if (!plain && !withSib) continue;
            if (const std::uint32_t fn = an.PrimaryOf(at)) fns.insert(fn);
        }
    };
    collect(byteAt, {static_cast<std::uint8_t>(1u << (bit % 8))}, 0xF6);
    collect(stack.flagAt,
            {static_cast<std::uint8_t>(stack.flag), static_cast<std::uint8_t>(stack.flag >> 8), static_cast<std::uint8_t>(stack.flag >> 16),
             static_cast<std::uint8_t>(stack.flag >> 24)},
            0xF7);

    std::set<int> updates;
    std::set<std::uint32_t> advancers;
    std::size_t testers = 0;
    for (const std::uint32_t fn : fns) {
        const Insns& body = an.Function(fn);
        if (std::none_of(body.begin(), body.end(), [&](const Insn& in) { return TestsFlag(in, stack.flagAt, stack.flag); })) continue;
        ++testers;
        // Which registers hold a vtable loaded off the object in rcx, and
        // whether xmm1 was written since the call before.
        std::array<bool, 16> vtable{};
        bool time = false;
        for (const Insn& in : body) {
            if (insn::IsCall(in) || IsIndirectCall(in)) {
                if (time && insn::IsCall(in)) advancers.insert(in.target);
                if (time && IsIndirectCall(in) && in.HasMemory() && in.index == Insn::kNone && in.base >= 0 && in.base < 16 &&
                    vtable[in.base] && in.disp >= 0 && in.disp % 8 == 0)
                    updates.insert(static_cast<int>(in.disp / 8));
                time = false;
            }
            if (EndsBlock(in)) time = false;
            if (WritesXmm(in, 1)) time = true;
            const bool loads = insn::IsMovRegFromMem(in, in.reg) && in.IsMem(kRcx) && in.disp == 0;
            for (int r = 0; r < 16; ++r)
                if (insn::Clobbers(in, r)) vtable[r] = false;
            if (loads) vtable[in.reg] = true;
        }
    }
    if (updates.size() == 1 && static_cast<std::size_t>(*updates.begin()) >= menuSlots)
        return fail("menu frame: the update's slot %d lies past IMenu's %zu virtuals", *updates.begin(), menuSlots);
    if (updates.size() != 1 || advancers.size() != 1)
        return fail("menu frame: expected one menu virtual and one direct call handed the frame's time in xmm1 in the %zu functions "
                    "testing the menu's flag at +%s bit %s, found %zu (%s) and %zu (%s)",
                    testers, Hex(static_cast<std::uint64_t>(stack.flagAt)).c_str(), Hex(stack.flag).c_str(), updates.size(),
                    List(updates).c_str(), advancers.size(), List(advancers).c_str());

    const std::uint32_t advance = *advancers.begin();
    std::set<int> advances, captures;
    bool time = false, one = false;
    std::array<bool, 16> vtable{};
    for (const Insn& in : an.Body(advance)) {
        if (insn::IsCall(in) || IsIndirectCall(in)) {
            if (IsIndirectCall(in) && in.HasMemory() && in.index == Insn::kNone && in.base >= 0 && in.base < 16 && vtable[in.base] &&
                in.disp >= 0 && in.disp % 8 == 0) {
                const int slot = static_cast<int>(in.disp / 8);
                if (time) advances.insert(slot);
                else if (one && !advances.empty()) captures.insert(slot);
            }
            time = one = false;
        }
        if (EndsBlock(in)) time = one = false;
        if (WritesXmm(in, 1)) time = true;
        if (SetsDlToOne(in)) one = true;
        else if (insn::Clobbers(in, kRdx)) one = false;
        const bool loads = insn::IsMovRegFromMem(in, in.reg) && in.IsMem(kRcx) && in.disp == 0;
        for (int r = 0; r < 16; ++r)
            if (insn::Clobbers(in, r)) vtable[r] = false;
        if (loads) vtable[in.reg] = true;
    }
    if (advances.size() != 1 || captures.size() != 1)
        return fail("menu frame: expected the movie's advance (time in xmm1) and then one capture (dl = 1) in 0x%X, found %zu (%s) "
                    "and %zu (%s)",
                    advance, advances.size(), List(advances).c_str(), captures.size(), List(captures).c_str());
    if (static_cast<std::size_t>(*advances.begin()) >= movieSlots || static_cast<std::size_t>(*captures.begin()) >= movieSlots)
        return fail("menu frame: the advance's slot %d or the capture's slot %d lies past %s's %zu virtuals", *advances.begin(),
                    *captures.begin(), movieClass.c_str(), movieSlots);
    out.update = *updates.begin();
    out.capture = *captures.begin();
    return true;
}

bool FindMenuMessage(const Image& img, const Analysis& an, const std::string& cls, std::uint64_t movieAt, int& slot, Fail& fail) {
    std::uint32_t vtable = 0;
    if (!FindVtable(img, MangledClass(cls), vtable, fail)) return false;
    const std::vector<std::uint32_t> virtuals = Virtuals(img, vtable);
    std::set<int> found;
    for (std::size_t s = 0; s < virtuals.size(); ++s) {
        bool message = false, movie = false, rdxIsMessage = true;
        Regs regs = Regs::Entry();
        for (const Insn& in : an.Body(virtuals[s])) {
            if (insn::IsCall(in) || IsIndirectCall(in) || EndsBlock(in)) break;
            // mov r32, [rdx + d] or cmp dword [rdx + d], imm: the message's type.
            const bool dword = !in.rex_w && !in.opsize16 && in.map == 0 &&
                               (in.opcode == 0x8B || ((in.opcode == 0x81 || in.opcode == 0x83) && (in.reg & 7) == 7));
            if (rdxIsMessage && dword && in.IsMem(kRdx) && in.disp > 0) message = true;
            if (insn::IsMovRegFromMem(in, in.reg) && in.index == Insn::kNone && in.base >= 0 && in.base < 16 && regs.off[in.base] &&
                *regs.off[in.base] + in.disp == static_cast<std::int64_t>(movieAt))
                movie = true;
            if (insn::Clobbers(in, kRdx)) rdxIsMessage = false;
            regs.Step(in);
        }
        if (message && movie) found.insert(static_cast<int>(s));
    }
    if (found.size() != 1)
        return fail("menu message: expected one %s virtual reading a dword of the message in rdx and the movie at +%s before it calls "
                    "anything, found %zu (%s)",
                    cls.c_str(), Hex(movieAt).c_str(), found.size(), List(found).c_str());
    slot = *found.begin();
    return true;
}

bool FindComponentUpdate(const Image& img, const Analysis& an, const std::string& cls, const Scope& scope, ComponentUpdate& out,
                         Fail& fail) {
    std::uint32_t vtable = 0;
    if (!FindVtable(img, MangledClass(cls), vtable, fail)) return false;
    std::vector<Base> bases;
    if (!Bases(img, vtable, bases, fail)) return false;
    if (bases.size() < 2) return fail("component update: %s's RTTI hierarchy lists no base", cls.c_str());
    if (bases[1].mdisp != 0 || bases[1].pdisp != -1)
        return fail("component update: %s's first base does not sit at the start of the object", cls.c_str());
    const std::string base = NameOf(img, bases[1].typeDescriptor);
    std::uint32_t baseVtable = 0;
    if (!FindVtable(img, base, baseVtable, fail)) return false;
    const std::vector<std::uint32_t> own = Virtuals(img, vtable), inherited = Virtuals(img, baseVtable);
    std::vector<int> slots;
    for (std::size_t s = 0; s < own.size() && s < inherited.size(); ++s)
        if (own[s] != inherited[s] && CallsOrJumpsTo(an.Body(own[s]), inherited[s]) && CallsScope(an.Body(inherited[s]), scope))
            slots.push_back(static_cast<int>(s));
    if (slots.size() != 1) {
        std::string list;
        for (int s : slots) list += (list.empty() ? "" : ", ") + std::to_string(s);
        return fail("component update: expected one slot where %s's override calls %s's own, which moves it through the DisplayInfo "
                    "scope, found %zu%s%s",
                    cls.c_str(), base.c_str(), slots.size(), list.empty() ? "" : ": ", list.c_str());
    }
    out.slot = slots[0];
    out.base = base;
    return true;
}

bool UpdatesLike(const Image& img, const Analysis& an, const std::string& cls, const ComponentUpdate& update, Fail& fail) {
    std::uint32_t vtable = 0, baseVtable = 0;
    if (!FindVtable(img, MangledClass(cls), vtable, fail) || !FindVtable(img, update.base, baseVtable, fail))
        return false;
    std::vector<Base> bases;
    if (!Bases(img, vtable, bases, fail)) return false;
    bool derives = false;
    for (std::size_t k = 1; k < bases.size(); ++k)
        derives = derives || (bases[k].mdisp == 0 && bases[k].pdisp == -1 && NameOf(img, bases[k].typeDescriptor) == update.base);
    if (!derives)
        return fail("component update: %s's RTTI hierarchy does not list %s at the start of the object", cls.c_str(), update.base.c_str());
    const std::vector<std::uint32_t> own = Virtuals(img, vtable), inherited = Virtuals(img, baseVtable);
    const auto s = static_cast<std::size_t>(update.slot);
    if (s >= own.size() || s >= inherited.size()) return fail("component update: %s has no slot %d", cls.c_str(), update.slot);
    if (own[s] != inherited[s] && !CallsOrJumpsTo(an.Body(own[s]), inherited[s]))
        return fail("component update: %s's slot %d neither is %s's nor calls it", cls.c_str(), update.slot, update.base.c_str());
    return true;
}

}  // namespace uht::creation::code
