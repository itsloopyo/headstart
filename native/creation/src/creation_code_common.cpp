// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "creation_code_internal.h"

#include <array>
#include <cstdio>
#include <cstring>
#include <iterator>
#include <set>
#include <utility>
#include <vector>

namespace uht::creation::code {

bool Nonvolatile(int r) { return r == 3 || r == 5 || r == 6 || r == 7 || r >= 12; }

bool ReadsMemory(const Insn& in) {
    if (!in.HasMemory()) return false;
    if (in.map == 0) return in.opcode != 0x8D && in.opcode != 0x88 && in.opcode != 0x89 && in.opcode != 0xC6 && in.opcode != 0xC7;
    if (in.map == 1) {
        switch (in.opcode2) {
            case 0x11: case 0x13: case 0x17: case 0x29: case 0x2B: case 0x7F: case 0xD6: case 0xE7:
                return false;
            case 0x7E:
                return in.rep == 0xF3;  // 66 0F 7E is movd/movq r/m, xmm, a store
            default:
                return true;
        }
    }
    return true;
}

bool ChangesInPlace(const Insn& in) {
    if (!in.HasMemory()) return false;
    const int ext = in.reg & 7;
    if (in.map == 0) {
        const std::uint8_t op = in.opcode;
        if (op < 0x38 && (op & 7) < 2) return true;
        if (op == 0x80 || op == 0x81 || op == 0x83) return ext != 7;
        if (op == 0xFE || op == 0xFF) return ext < 2;
        if (op == 0xF6 || op == 0xF7) return ext == 2 || ext == 3;
        if (op == 0x86 || op == 0x87 || op == 0xC0 || op == 0xC1 || (op >= 0xD0 && op <= 0xD3)) return true;
        return false;
    }
    if (in.map == 1) {
        const std::uint8_t op = in.opcode2;
        return (op >= 0x90 && op <= 0x9F) || op == 0xAB || op == 0xB3 || op == 0xBB || op == 0xB0 || op == 0xB1 || op == 0xC0 ||
               op == 0xC1 || (op == 0xBA && ext >= 5);
    }
    return false;
}

bool IsFloatLoad(const Insn& in) { return in.map == 1 && in.opcode2 == 0x10 && in.rep == 0xF3 && in.HasMemory(); }
bool IsFloatStore(const Insn& in) { return in.map == 1 && in.opcode2 == 0x11 && in.rep == 0xF3 && in.HasMemory(); }

std::string Hex(std::uint64_t v) {
    char b[24];
    std::snprintf(b, sizeof(b), "0x%llX", static_cast<unsigned long long>(v));
    return b;
}

std::vector<std::uint32_t> Strings(const Image& img, const std::string& text) {
    std::vector<std::uint32_t> out;
    for (const cameraunlock::memory::pe::Section* sec : {&img.Rdata(), &img.Data()})
        for (std::uint32_t at : img.Find(*sec, text.c_str(), text.size() + 1))
            if (at == sec->rva || img.U8(at - 1) == 0) out.push_back(at);
    return out;
}

std::vector<std::pair<std::size_t, CallSite>> Calls(const Insns& body) {
    std::vector<std::pair<std::size_t, CallSite>> out;
    CallSite cur;
    cur.regs = Regs::Entry();
    for (std::size_t k = 0; k < body.size(); ++k) {
        const Insn& in = body[k];
        if (in.opcode == 0xE8 || (in.opcode == 0xE9 && in.relative)) {
            out.emplace_back(k, cur);
            cur.writer.fill(nullptr);
            cur.stack.clear();
        } else {
            for (int r = 0; r < 16; ++r)
                if (insn::Clobbers(in, r)) cur.writer[r] = &in;
            if (in.IsMem(kRsp) && in.opcode != 0x8D && !ReadsMemory(in)) cur.stack[in.disp] = &in;
        }
        cur.regs.Step(in);
    }
    return out;
}

bool LeaOf(const Insn* in, int reg, int base) {
    return in && in->opcode == 0x8D && in->rex_w && in->reg == reg && in->IsMem(base);
}

std::pair<std::uint32_t, std::uint32_t> StaticArgs(const CallSite& site) {
    const auto lea = [&](int reg) -> std::uint32_t {
        const Insn* w = site.writer[reg];
        return w && insn::IsLea(*w, reg) && w->IsRipRelative() ? w->RipTarget() : 0;
    };
    return {lea(kRcx), lea(kRdx)};
}

bool SettingObject(const Image& img, const Analysis& an, const std::string& name, std::uint32_t& object, Fail& fail) {
    std::set<std::uint32_t> objects;
    for (std::uint32_t text : Strings(img, name)) {
        const std::uint64_t ptr = img.PointerBase() + text;
        for (std::uint32_t slot : img.Find(img.Data(), &ptr, 8, 8)) {
            if (!img.Data().Contains(slot - 0x10, 0x18)) continue;
            const std::uint64_t vtable = *reinterpret_cast<const std::uint64_t*>(img.At(slot - 0x10));
            if (vtable >= img.PointerBase() && img.Rdata().Contains(vtable - img.PointerBase(), 8)) objects.insert(slot - 0x10);
        }
        for (const cameraunlock::memory::x64::Ref& r : an.RipTo(text)) {
            const std::uint32_t fn = an.PrimaryOf(r.site);
            if (!fn) continue;
            const Insns& body = an.Function(fn);
            const std::size_t at = Analysis::IndexOf(body, r.site);
            if (at == SIZE_MAX || !insn::IsLea(body[at], kRdx)) continue;
            for (const auto& [k, site] : Calls(body)) {
                if (k < at || !insn::IsCall(body[k])) continue;
                const auto [self, named] = StaticArgs(site);
                if (site.writer[kRdx] == &body[at] && self && img.Data().Contains(self, 0x18)) objects.insert(self);
                break;
            }
        }
    }
    for (auto it = objects.begin(); it != objects.end();) {
        bool shared = false;
        for (const cameraunlock::memory::x64::Ref& r : an.RipTo(*it)) {
            const std::uint32_t fn = an.PrimaryOf(r.site);
            if (!fn) continue;
            const Insns& body = an.Function(fn);
            const std::size_t at = Analysis::IndexOf(body, r.site);
            if (at == SIZE_MAX || !insn::IsLea(body[at], kRcx)) continue;
            for (const auto& [k, site] : Calls(body)) {
                if (k < at || !insn::IsCall(body[k])) continue;
                const auto [self, named] = StaticArgs(site);
                if (site.writer[kRcx] == &body[at] && named && img.Rdata().Contains(named, name.size() + 1) &&
                    std::memcmp(img.At(named), name.c_str(), name.size() + 1) != 0)
                    shared = true;
                break;
            }
        }
        it = shared ? objects.erase(it) : std::next(it);
    }
    if (objects.size() != 1)
        return fail("setting %s: expected one setting object, found %zu (%s)", name.c_str(), objects.size(), List(objects).c_str());
    object = *objects.begin();
    return true;
}

bool SettingReaders(const Image& img, const Analysis& an, const std::string& name, std::set<std::uint32_t>& out, Fail& fail) {
    std::uint32_t object = 0;
    if (!SettingObject(img, an, name, object, fail)) return false;
    for (const cameraunlock::memory::x64::Ref& r : an.RipTo(object + 8)) {
        const std::uint32_t fn = an.PrimaryOf(r.site);
        if (!fn) continue;
        const Insns& body = an.Function(fn);
        const std::size_t k = Analysis::IndexOf(body, r.site);
        if (k != SIZE_MAX && ReadsMemory(body[k])) out.insert(fn);
    }
    if (out.empty()) return fail("setting %s: nothing reads its value", name.c_str());
    return true;
}

bool Singleton(const Image& img, const Analysis& an, const std::string& cls, std::uint32_t& out, Fail& fail) {
    std::uint32_t vtable = 0;
    if (!FindVtable(img, MangledClass(cls), vtable, fail)) return false;
    std::set<std::uint32_t> globals;
    for (const cameraunlock::memory::x64::Ref& r : an.RipTo(vtable)) {
        const std::uint32_t fn = an.PrimaryOf(r.site);
        if (!fn) continue;
        std::array<bool, 16> holdsVtable{};
        for (const Insn& in : an.Function(fn)) {
            if (in.opcode == 0x89 && in.rex_w && in.IsRipRelative() && img.Data().Contains(in.RipTarget(), 8) && !holdsVtable[in.reg])
                globals.insert(in.RipTarget());
            const bool lea = insn::IsLea(in, in.reg) && in.IsRipRelative() && in.RipTarget() == vtable;
            for (int reg = 0; reg < 16; ++reg)
                if (insn::Clobbers(in, reg)) holdsVtable[reg] = lea;
        }
    }
    if (globals.size() != 1)
        return fail("singleton: expected one global %s's code stores it in, found %zu (%s)", cls.c_str(), globals.size(),
                    List(globals).c_str());
    out = *globals.begin();
    return true;
}

bool SettingReader(const Image& img, const Analysis& an, const std::vector<std::string>& names, std::uint32_t& fn, Fail& fail) {
    if (names.empty()) return fail("no setting named to find its reader by");
    std::set<std::uint32_t> common;
    for (std::size_t i = 0; i < names.size(); ++i) {
        std::set<std::uint32_t> readers;
        if (!SettingReaders(img, an, names[i], readers, fail)) return false;
        if (i == 0) {
            common = readers;
            continue;
        }
        std::set<std::uint32_t> both;
        for (std::uint32_t f : readers)
            if (common.count(f)) both.insert(f);
        common.swap(both);
    }
    if (common.size() != 1) {
        std::string all;
        for (const std::string& n : names) all += (all.empty() ? "" : ", ") + n;
        return fail("expected one function reading %s, found %zu (%s)", all.c_str(), common.size(), List(common).c_str());
    }
    fn = *common.begin();
    return true;
}

bool FindMember(const Image& img, const Analysis& an, const std::string& cls, const std::string& member, std::uint64_t& at,
                Fail& fail) {
    std::uint32_t owner = 0, held = 0;
    if (!FindVtable(img, MangledClass(cls), owner, fail) ||
        !FindVtable(img, MangledClass(member), held, fail))
        return false;

    // Where a function stores the vtable at `vtable`, as offsets into its rcx.
    const auto stores = [&](std::uint32_t fn, std::uint32_t vtable) {
        std::set<std::int64_t> out;
        Regs regs = Regs::Entry();
        int vtableIn = Insn::kNone;
        for (const Insn& in : an.Function(fn)) {
            if (in.opcode == 0x89 && in.rex_w && in.reg == vtableIn && in.index == Insn::kNone && in.base >= 0 && in.base < 16 &&
                regs.off[in.base])
                out.insert(*regs.off[in.base] + in.disp);
            const bool loads = in.opcode == 0x8D && in.rex_w && in.IsRipRelative() && in.RipTarget() == vtable;
            if (vtableIn != Insn::kNone && insn::Clobbers(in, vtableIn)) vtableIn = Insn::kNone;
            if (loads) vtableIn = in.reg;
            regs.Step(in);
        }
        return out;
    };
    std::set<std::uint32_t> memberCtors;
    for (const cameraunlock::memory::x64::Ref& r : an.RipTo(held))
        if (const std::uint32_t fn = an.PrimaryOf(r.site); fn && stores(fn, held).count(0)) memberCtors.insert(fn);

    std::set<std::int64_t> offsets;
    for (const cameraunlock::memory::x64::Ref& r : an.RipTo(owner)) {
        const std::uint32_t fn = an.PrimaryOf(r.site);
        if (!fn || !stores(fn, owner).count(0)) continue;
        for (std::int64_t d : stores(fn, held))
            if (d > 0) offsets.insert(d);
        const Insns& body = an.Function(fn);
        for (const auto& [k, site] : Calls(body))
            if (insn::IsCall(body[k]) && memberCtors.count(body[k].target) && site.regs.off[kRcx] && *site.regs.off[kRcx] > 0)
                offsets.insert(*site.regs.off[kRcx]);
    }
    if (offsets.size() != 1)
        return fail("member: expected one place %s's code puts its %s, found %zu (%s)", cls.c_str(), member.c_str(), offsets.size(),
                    List(offsets).c_str());
    at = static_cast<std::uint64_t>(*offsets.begin());
    return true;
}

std::vector<std::uint32_t> Virtuals(const Image& img, std::uint32_t vtable) {
    std::vector<std::uint32_t> out;
    for (std::uint32_t entry = vtable; img.Rdata().Contains(entry, 8); entry += 8) {
        std::uint64_t q = 0;
        std::memcpy(&q, img.At(entry), 8);
        if (q < img.PointerBase() || q - img.PointerBase() > 0xFFFFFFFFu || !img.Text().Contains(q - img.PointerBase())) break;
        out.push_back(static_cast<std::uint32_t>(q - img.PointerBase()));
    }
    return out;
}

bool EndsBlock(const Insn& in) {
    return in.opcode == 0xC3 || in.opcode == 0xC2 || in.opcode == 0xEB || (in.opcode == 0xE9 && in.relative) ||
           (in.map == 0 && in.opcode == 0xFF && in.has_modrm && (in.reg & 7) == 4);
}

bool IsIndirectCall(const Insn& in) { return in.map == 0 && in.opcode == 0xFF && in.has_modrm && (in.reg & 7) == 2; }

}  // namespace uht::creation::code
