// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "creation_code_internal.h"

#include <array>
#include <cstring>
#include <map>
#include <set>
#include <tuple>
#include <utility>
#include <vector>

namespace uht::creation::code {
namespace {

// What a register holds on the way from a dword load to the gun state
// compare: the dword, the dword shifted down, the field, the field masked in
// place, or either less 6 (shifted up to the field).
enum class GunStep { Loaded, Shifted, Field, Masked, FieldLess6, MaskedLess6 };

// Where in the dword the field sits, as the compare read it.
struct GunRead {
    GunStep step = GunStep::Loaded;
    int shift = 0;
    std::uint32_t mask = 0;  // the field's mask, shifted down
};

bool IsGroup1Imm(const Insn& in, int ext, int reg) {
    return in.map == 0 && (in.opcode == 0x83 || in.opcode == 0x81) && in.has_modrm && in.mod == 3 && (in.reg & 7) == ext &&
           in.rm == reg && in.has_imm;
}

// A run of low bits wide enough to hold 8, the larger of the two values.
bool FieldMask(std::uint64_t m) { return m >= 0xF && m <= 0xFFFF && (m & (m + 1)) == 0; }

// `in` advances a gun state read in `reg`: true when it is the compare that
// ends one.
bool GunStateStep(const Insn& in, int reg, GunRead& r, bool& advanced) {
    advanced = false;
    const bool eax = reg == kRax && in.map == 0 && in.has_imm && !in.has_modrm;
    const bool andImm = IsGroup1Imm(in, 4, reg) || (eax && in.opcode == 0x25);
    const auto imm32 = static_cast<std::uint32_t>(in.imm);
    if (r.step == GunStep::Loaded && in.map == 0 && in.opcode == 0xC1 && in.has_modrm && in.mod == 3 && (in.reg & 7) == 5 &&
        in.rm == reg && in.imm > 0 && in.imm < 32) {
        r = {GunStep::Shifted, static_cast<int>(in.imm), 0};
        return advanced = true, false;
    }
    if (r.step == GunStep::Shifted && andImm && FieldMask(imm32) && (std::uint64_t{imm32} << r.shift) <= 0xFFFFFFFFu) {
        r.step = GunStep::Field;
        r.mask = imm32;
        return advanced = true, false;
    }
    if (r.step == GunStep::Loaded && andImm && imm32 != 0) {
        int shift = 0;
        while (((imm32 >> shift) & 1) == 0) ++shift;
        if (shift > 0 && FieldMask(imm32 >> shift)) {
            r = {GunStep::Masked, shift, imm32 >> shift};
            return advanced = true, false;
        }
    }
    const std::uint32_t unit = r.step == GunStep::Field || r.step == GunStep::FieldLess6 ? 1u : 1u << r.shift;
    // The two values tested at once, as the game's own code does: less 6, the
    // field is 0 or 2, so `test reg, ~2` (masked: less 6 << shift, ~(2 << shift)).
    const bool sub = IsGroup1Imm(in, 5, reg) || (eax && in.opcode == 0x2D);
    if (sub && (r.step == GunStep::Field || r.step == GunStep::Masked) && imm32 == 6 * unit) {
        r.step = r.step == GunStep::Field ? GunStep::FieldLess6 : GunStep::MaskedLess6;
        return advanced = true, false;
    }
    const bool test = (in.map == 0 && in.opcode == 0xF7 && in.has_modrm && in.mod == 3 && (in.reg & 7) == 0 && in.rm == reg &&
                       in.has_imm) ||
                      (eax && in.opcode == 0xA9);
    if (test && (r.step == GunStep::FieldLess6 || r.step == GunStep::MaskedLess6) && imm32 == ~(2 * unit)) return true;
    const bool cmp = IsGroup1Imm(in, 7, reg) || (eax && in.opcode == 0x3D);
    return cmp && (r.step == GunStep::Field || r.step == GunStep::Masked) && (imm32 == 6 * unit || imm32 == 8 * unit);
}

}  // namespace

bool FindGunState(const Image& img, const Analysis& an, const std::string& cls, GunState& out, Fail& fail) {
    std::uint32_t vtable = 0;
    if (!FindVtable(img, MangledClass(cls), vtable, fail)) return false;
    std::set<std::tuple<std::int64_t, int, std::uint32_t>> reads;
    for (std::uint32_t slot = 0; img.Rdata().Contains(vtable + slot * 8, 8); ++slot) {
        const std::uint64_t ptr = *reinterpret_cast<const std::uint64_t*>(img.At(vtable + slot * 8));
        if (ptr < img.PointerBase() || !img.Text().Contains(ptr - img.PointerBase())) break;
        const Insns body = an.Body(static_cast<std::uint32_t>(ptr - img.PointerBase()));
        for (std::size_t k = 0; k < body.size(); ++k) {
            const Insn& load = body[k];
            if (load.map != 0 || load.opcode != 0x8B || load.rex_w || load.opsize16 || !load.HasMemory() ||
                load.index != Insn::kNone || load.base < 0 || load.base >= 16 || load.disp <= 0)
                continue;
            GunRead r;
            for (std::size_t j = k + 1; j < body.size() && j <= k + 8; ++j) {
                bool advanced = false;
                if (GunStateStep(body[j], load.reg, r, advanced)) {
                    reads.emplace(load.disp, r.shift, r.mask);
                    break;
                }
                if (!advanced && (insn::Clobbers(body[j], load.reg) || EndsBlock(body[j]))) break;
            }
        }
    }
    if (reads.size() != 1) {
        std::string list;
        for (const auto& [at, shift, mask] : reads)
            list += (list.empty() ? "" : ", ") + Hex(static_cast<std::uint64_t>(at)) + " bits " + std::to_string(shift) + "+" + Hex(mask);
        return fail("gun state: expected one field of one member %s's virtuals compare as the gun state, found %zu (%s)", cls.c_str(),
                    reads.size(), list.c_str());
    }
    const auto& [at, shift, mask] = *reads.begin();
    out = {static_cast<std::uint64_t>(at), shift, mask};
    return true;
}

bool FindSightsChain(const Image& img, const Analysis& an, const std::string& cls, SightsChain& out, Fail& fail) {
    std::uint32_t vtable = 0;
    if (!FindVtable(img, MangledClass(cls), vtable, fail)) return false;
    // A qword load from [reg + disp], disp > 0, into a 64-bit register.
    const auto hop = [](const Insn& in, int from) {
        return in.map == 0 && in.opcode == 0x8B && in.rex_w && !in.opsize16 && in.IsMem(from) && in.disp > 0;
    };
    std::set<std::tuple<std::uint32_t, std::int64_t, std::int64_t, std::int64_t>> chains;
    for (std::uint32_t slot = 0; img.Rdata().Contains(vtable + slot * 8, 8); ++slot) {
        const std::uint64_t ptr = *reinterpret_cast<const std::uint64_t*>(img.At(vtable + slot * 8));
        if (ptr < img.PointerBase() || !img.Text().Contains(ptr - img.PointerBase())) break;
        const Insns body = an.Body(static_cast<std::uint32_t>(ptr - img.PointerBase()));
        for (std::size_t k = 0; k < body.size(); ++k) {
            const Insn& load = body[k];
            if (load.map != 0 || load.opcode != 0x8B || !load.rex_w || !load.IsRipRelative() || !img.Data().Contains(load.RipTarget(), 8))
                continue;
            int reg = load.reg;
            std::int64_t hops[2] = {};
            int taken = 0;
            for (std::size_t j = k + 1; j < body.size() && j <= k + 12; ++j) {
                const Insn& in = body[j];
                if (taken < 2 && hop(in, reg)) {
                    hops[taken++] = in.disp;
                    reg = in.reg;
                    continue;
                }
                if (taken == 2 && insn::IsCmpDwordImm8(in) && in.IsMem(reg) && in.disp > 0 && in.imm == 0) {
                    chains.emplace(load.RipTarget(), hops[0], hops[1], in.disp);
                    break;
                }
                if (insn::Clobbers(in, reg) || EndsBlock(in) || insn::IsCall(in)) break;
            }
        }
    }
    if (chains.size() != 1) {
        std::string list;
        for (const auto& [g, a, b, c] : chains)
            list += (list.empty() ? "" : ", ") + Hex(g) + " +" + Hex(a) + " +" + Hex(b) + " +" + Hex(c);
        return fail("sights: expected one global, two pointers and a dword %s's virtuals compare with 0, found %zu (%s)", cls.c_str(),
                    chains.size(), list.c_str());
    }
    const auto& [g, a, b, c] = *chains.begin();
    out = {g, static_cast<std::uint64_t>(a), static_cast<std::uint64_t>(b), static_cast<std::uint64_t>(c)};
    return true;
}

bool FindEventSink(const Image& img, const Analysis& an, const std::string& cls, const std::string& event, EventSink& out,
                   Fail& fail) {
    // Type descriptors are found by their names; a template's is MSVC's
    // ".?AV?$BSTEventSink@VTESHitEvent@@@@".
    const auto descriptor = [&](const std::string& mangled, std::uint32_t& td) {
        const std::size_t n = mangled.size() + 1;
        std::vector<std::uint32_t> names = img.Find(img.Data(), mangled.c_str(), n);
        for (std::uint32_t r : img.Find(img.Rdata(), mangled.c_str(), n)) names.push_back(r);
        if (names.size() != 1) return fail("sink: expected one type descriptor named %s, found %zu", mangled.c_str(), names.size());
        if (names[0] < 16) return fail("sink: %s's name sits too early to be a type descriptor's", mangled.c_str());
        td = names[0] - 16;
        return true;
    };
    const std::string inner = MangledClass(event).substr(4);  // "TESHitEvent@@"
    std::uint32_t classTd = 0, sinkTd = 0;
    if (!descriptor(MangledClass(cls), classTd) || !descriptor(".?AV?$BSTEventSink@V" + inner + "@@", sinkTd)) return false;
    // The class's locators for its base subobjects: the one whose offset is
    // where its hierarchy places the sink.
    std::vector<std::uint32_t> locators;
    for (std::uint32_t hit : img.Find(img.Rdata(), &classTd, 4, 4)) {
        const std::uint32_t col = hit - 12;
        if (!img.Rdata().Contains(col, 24) || img.U32(col) != 1 || img.U32(col + 20) != col || img.U32(col + 4) == 0 ||
            img.U32(col + 8) != 0)
            continue;
        const std::uint32_t offset = img.U32(col + 4), chd = img.U32(col + 16);
        if (!img.Has(chd, 16)) continue;
        const std::uint32_t count = img.U32(chd + 8), bases = img.U32(chd + 12);
        if (count > 512 || !img.Has(bases, count * 4)) continue;
        for (std::uint32_t k = 0; k < count; ++k) {
            const std::uint32_t bcd = img.U32(bases + k * 4);
            if (img.Has(bcd, 12) && img.U32(bcd) == sinkTd && img.U32(bcd + 8) == offset) {
                locators.push_back(col);
                out.offset = offset;
                break;
            }
        }
    }
    if (locators.size() != 1)
        return fail("sink: expected one locator placing %s's sink for %s, found %zu", cls.c_str(), event.c_str(), locators.size());
    const std::uint64_t colPtr = img.PointerBase() + locators[0];
    const std::vector<std::uint32_t> metas = img.Find(img.Rdata(), &colPtr, 8, 8);
    if (metas.size() != 1) return fail("sink: expected one vtable after the sink's locator, found %zu", metas.size());
    if (!img.Rdata().Contains(metas[0] + 16, 8)) return fail("sink: the sink's vtable runs off .rdata");
    // BSTEventSink declares a destructor and ProcessEvent and nothing else, so
    // the sink's vtable holds two functions and ProcessEvent is the second.
    if (const std::size_t n = Virtuals(img, metas[0] + 8).size(); n != 2)
        return fail("sink: expected the sink's vtable to hold a destructor and ProcessEvent, found %zu functions", n);
    const std::uint64_t process = *reinterpret_cast<const std::uint64_t*>(img.At(metas[0] + 16));
    if (process < img.PointerBase() || !img.Text().Contains(process - img.PointerBase()))
        return fail("sink: the sink's ProcessEvent slot is not code");
    out.process = static_cast<std::uint32_t>(process - img.PointerBase());
    // The event's cause: the call, handed the event in rcx, whose result is
    // compared with the class's own object, `this` less the sink's offset.
    // The event comes in rdx; the registers it is copied to are followed.
    const Insns body = an.Body(out.process);
    int self = Insn::kNone;
    std::set<std::uint32_t> causes;
    bool holds[16] = {};
    holds[kRdx] = true;
    for (std::size_t k = 0; k < body.size(); ++k) {
        const Insn& in = body[k];
        if (in.rex_w && IsGroup1Imm(in, 0, in.rm) && in.imm == -static_cast<std::int64_t>(out.offset)) self = in.rm;
        const bool eventInRcx = holds[kRcx];
        if (insn::IsCall(in)) {
            // rcx, rdx, r8-r11 and rax are the callee's to change.
            for (const int r : {kRax, kRcx, kRdx, kR8, kR9, 10, 11}) holds[r] = false;
        } else {
            int src = Insn::kNone, dst = Insn::kNone;
            for (int r = 0; r < 16 && dst == Insn::kNone; ++r)
                for (int q = 0; q < 16; ++q)
                    if (r != q && insn::IsMovRegReg(in, r, q)) {
                        dst = r;
                        src = q;
                        break;
                    }
            if (dst != Insn::kNone) holds[dst] = holds[src];
            else
                for (int r = 0; r < 16; ++r)
                    if (insn::Clobbers(in, r)) holds[r] = false;
        }
        if (self == Insn::kNone || !insn::IsCall(in) || !eventInRcx || k + 1 >= body.size()) continue;
        const Insn& cmp = body[k + 1];
        const bool compares = cmp.map == 0 && cmp.rex_w && cmp.has_modrm && cmp.mod == 3 && (cmp.opcode == 0x3B || cmp.opcode == 0x39) &&
                              ((cmp.reg == self && cmp.rm == kRax) || (cmp.reg == kRax && cmp.rm == self));
        if (compares) causes.insert(in.target);
    }
    if (causes.size() != 1)
        return fail("sink: expected one call in %s's ProcessEvent for %s whose result is compared with the %s, found %zu (%s)",
                    cls.c_str(), event.c_str(), cls.c_str(), causes.size(), List(causes).c_str());
    out.cause = *causes.begin();
    return true;
}

bool FindPlayerLight(const Image& img, const Analysis& an, const std::vector<std::string>& reads, std::uint64_t& at, Fail& fail) {
    std::uint32_t fn = 0;
    if (!SettingReader(img, an, reads, fn, fail)) return false;
    const Insns& body = an.Function(fn);
    std::set<std::int64_t> members;
    Regs regs = Regs::Entry();
    for (std::size_t k = 0; k < body.size(); ++k) {
        const Insn& in = body[k];
        if (in.opcode == 0x8D && in.rex_w && Nonvolatile(in.reg) && in.index == Insn::kNone && in.base >= 0 && in.base < 16 &&
            regs.off[in.base] && *regs.off[in.base] + in.disp > 0) {
            const std::int64_t member = *regs.off[in.base] + in.disp;
            for (std::size_t j = k + 1; j < body.size(); ++j) {
                const Insn& use = body[j];
                if (use.HasMemory() && use.base == in.reg) {
                    const bool qwordRead = use.rex_w && use.disp == 0 && use.index == Insn::kNone &&
                                           ((use.opcode == 0x8B) || (use.opcode == 0x39 || use.opcode == 0x3B));
                    if (qwordRead) members.insert(member);
                    break;
                }
                if (insn::Clobbers(use, in.reg)) break;
            }
        }
        regs.Step(in);
    }
    if (members.size() != 1)
        return fail("light: expected one member the light reader holds by address and reads as a pointer, found %zu (%s)",
                    members.size(), List(members).c_str());
    at = static_cast<std::uint64_t>(*members.begin());
    return true;
}

namespace {

// The dword a light type setter keeps the type in: it compares [rcx + d] with
// edx and then stores edx there, rcx and edx untouched before; 0 otherwise.
std::int64_t TypeSetterField(const Analysis& an, std::uint32_t fn) {
    std::int64_t compared = 0;
    std::size_t n = 0;
    for (const Insn& in : an.Body(fn)) {
        if (++n > 16) break;
        const bool field = !in.rex_w && in.map == 0 && in.reg == kRdx && in.IsMem(kRcx) && in.disp > 0;
        if (field && in.opcode == 0x39) compared = in.disp;
        else if (field && in.opcode == 0x89) return compared == in.disp ? compared : 0;
        else if (insn::Clobbers(in, kRcx) || insn::Clobbers(in, kRdx) || insn::IsCall(in)) return 0;
    }
    return 0;
}

}  // namespace

bool FindSpotLight(const Image& img, const Analysis& an, const std::vector<std::string>& reads, SpotLight& out, Fail& fail) {
    std::uint32_t reader = 0;
    if (!SettingReader(img, an, reads, reader, fail)) return false;
    const auto callees = [&](std::uint32_t fn) {
        std::set<std::uint32_t> out;
        for (const Insn& in : an.Body(fn))
            if (in.map == 0 && in.opcode == 0xE8 && in.relative && img.Text().Contains(in.target)) out.insert(in.target);
        return out;
    };
    std::set<std::uint32_t> fns = callees(reader);
    for (const std::uint32_t f : std::set<std::uint32_t>(fns)) {
        const std::set<std::uint32_t> next = callees(f);
        fns.insert(next.begin(), next.end());
    }
    std::set<std::tuple<std::int64_t, std::int64_t, std::int64_t>> found;
    for (const std::uint32_t f : fns) {
        const Insns& body = an.Body(f);
        for (const auto& [k, site] : Calls(body)) {
            const Insn& call = body[k];
            if (call.opcode != 0xE8) continue;
            const Insn* type = site.writer[kRdx];
            const Insn* light = site.writer[kRcx];
            if (!type || type->map != 0 || type->opcode != 0xBA || type->rex_b || !light) continue;
            const int held = insn::RegRegDst(*light) == kRcx && light->rex_w ? (light->opcode == 0x8B ? light->rm : light->reg) : Insn::kNone;
            if (held == Insn::kNone || !Nonvolatile(held)) continue;
            const std::int64_t typeAt = TypeSetterField(an, call.target);
            if (!typeAt) continue;
            for (std::size_t j = k + 1; j + 1 < body.size(); ++j) {
                if (insn::Clobbers(body[j], held)) break;
                if (!insn::IsCall(body[j])) continue;
                const Insn& store = body[j + 1];
                if (IsFloatStore(store) && store.reg == 0 && store.IsMem(held) && store.disp > 0)
                    found.emplace(typeAt, type->imm, store.disp);
                break;
            }
        }
    }
    if (found.size() != 1) {
        std::string list;
        for (const auto& [t, v, c] : found)
            list += (list.empty() ? "" : ", ") + Hex(static_cast<std::uint64_t>(t)) + "=" + std::to_string(v) + " cone " + Hex(static_cast<std::uint64_t>(c));
        return fail("spot light: expected one light type setter call handed a constant type and then a cone the next call works out, "
                    "within two calls of the light reader at RVA 0x%X; found %zu (%s)",
                    reader, found.size(), list.c_str());
    }
    const auto& [t, v, c] = *found.begin();
    out.typeAt = static_cast<std::uint64_t>(t);
    out.spotType = static_cast<std::uint32_t>(v);
    out.coneAt = static_cast<std::uint64_t>(c);
    return true;
}

namespace {

// The virtuals `cls` overrides from `base` that hand back a member of the
// object in one branch and tail-jump to `base`'s own function in the other:
// the slot, the member and `base`'s function.
struct Get3D {
    int slot;
    std::int64_t member;
    std::uint32_t inherited;
};

bool Get3DOverrides(const Image& img, const Analysis& an, const char* what, const std::string& cls, const std::string& base,
                    std::vector<Get3D>& found, Fail& fail) {
    std::uint32_t own = 0, inherited = 0;
    if (!FindVtable(img, MangledClass(cls), own, fail) ||
        !FindVtable(img, MangledClass(base), inherited, fail))
        return false;
    const auto slot = [&](std::uint32_t vtable, int s) -> std::uint32_t {
        const std::uint32_t entry = vtable + 8 * static_cast<std::uint32_t>(s);
        if (!img.Rdata().Contains(entry, 8)) return 0;
        std::uint64_t q = 0;
        std::memcpy(&q, img.At(entry), 8);
        if (q < img.PointerBase()) return 0;
        const std::uint64_t rva = q - img.PointerBase();
        return rva <= 0xFFFFFFFFu && img.Text().Contains(rva) ? static_cast<std::uint32_t>(rva) : 0;
    };
    for (int s = 0; s < 2048; ++s) {
        const std::uint32_t mine = slot(own, s), theirs = slot(inherited, s);
        if (!mine || !theirs) break;
        if (mine == theirs) continue;
        // The override hands back a member of the object in one branch and
        // the base class's own function's answer, by a tail jump, in the other.
        bool tail = false;
        std::set<std::int64_t> members;
        std::array<bool, 16> self{};
        self[kRcx] = true;
        for (const Insn& in : an.Body(mine)) {
            if (in.opcode == 0xE9 && in.relative && in.target == theirs) tail = true;
            if (insn::IsMovRegFromMem(in, kRax) && in.index == Insn::kNone && in.base >= 0 && in.base < 16 && self[in.base] && in.disp > 0)
                members.insert(in.disp);
            const int to = insn::RegRegDst(in);
            const bool copy = to != Insn::kNone && in.rex_w && self[in.opcode == 0x8B ? in.rm : in.reg];
            for (int r = 0; r < 16; ++r)
                if (insn::Clobbers(in, r)) self[r] = false;
            if (copy) self[to] = true;
        }
        if (tail && members.size() == 1) found.push_back({s, *members.begin(), theirs});
    }
    if (found.size() != 1) {
        std::string list;
        for (const Get3D& g : found)
            list += (list.empty() ? "" : ", ") + std::to_string(g.slot) + ":" + Hex(static_cast<std::uint64_t>(g.member));
        return fail("%s: expected one %s virtual handing back a member in place of %s's own, found %zu (%s)", what, cls.c_str(),
                    base.c_str(), found.size(), list.c_str());
    }
    return true;
}

}  // namespace

bool FindFirstPersonRoot(const Image& img, const Analysis& an, const std::string& cls, const std::string& base, std::uint64_t& at,
                         Fail& fail) {
    std::vector<Get3D> found;
    if (!Get3DOverrides(img, an, "first-person root", cls, base, found, fail)) return false;
    at = static_cast<std::uint64_t>(found.front().member);
    return true;
}

bool FindLoaded3D(const Image& img, const Analysis& an, const std::string& cls, const std::string& base, Loaded3D& out, Fail& fail) {
    std::vector<Get3D> found;
    if (!Get3DOverrides(img, an, "loaded 3D", cls, base, found, fail)) return false;
    // `base`'s own has no unwind data of its own, so its paths are walked here
    // from its start, each conditional branch taken both ways.
    struct Path {
        std::uint32_t at;
        Regs regs;
        std::array<std::optional<std::int64_t>, 16> holds;  // the member of the object a register was loaded from
    };
    std::vector<Path> todo{{found.front().inherited, Regs::Entry(), {}}};
    std::set<std::uint32_t> seen;
    std::set<std::pair<std::int64_t, std::int64_t>> chains;
    const auto& text = img.Text();
    constexpr std::size_t kBudget = 64;
    std::size_t walked = 0;
    bool cut = false;
    while (!todo.empty() && !cut) {
        Path p = todo.back();
        todo.pop_back();
        std::optional<std::pair<std::int64_t, std::int64_t>> pending;
        while (seen.insert(p.at).second && text.Contains(p.at, 1)) {
            if (walked++ == kBudget) {
                cut = true;
                break;
            }
            Insn in;
            const std::size_t avail = static_cast<std::size_t>(text.rva) + text.size - p.at;
            if (!cameraunlock::memory::DecodeX64(img.At(p.at), avail, p.at, in)) break;
            if (insn::IsRet(in)) {
                if (pending) chains.insert(*pending);
                break;
            }
            if (in.map == 0 && in.opcode == 0xFF && in.has_modrm && (in.reg & 7) == 4) break;  // jmp through a pointer
            if (in.map == 0 && in.opcode == 0xEB && in.relative) {
                p.at = in.target;
                continue;
            }
            // An epilogue between the load and the ret: pop r, or add rsp, imm.
            const bool pop = in.map == 0 && in.opcode >= 0x58 && in.opcode <= 0x5F && ((in.opcode & 7) + (in.rex_b ? 8 : 0)) != kRax;
            const bool unwind = in.map == 0 && (in.opcode == 0x83 || in.opcode == 0x81) && in.rex_w && in.has_modrm && in.mod == 3 &&
                                (in.reg & 7) == 0 && in.rm == kRsp;
            if (pop || unwind) {
                p.regs.Step(in);
                p.at += in.len;
                continue;
            }
            pending.reset();
            const bool qwordLoad = in.map == 0 && in.opcode == 0x8B && in.rex_w && in.HasMemory() && in.index == Insn::kNone &&
                                   in.base >= 0 && in.base < 16 && in.disp > 0;
            if (qwordLoad && in.reg == kRax && p.holds[in.base]) pending = std::make_pair(*p.holds[in.base], in.disp);
            const std::optional<std::int64_t> loaded =
                qwordLoad && p.regs.off[in.base] && *p.regs.off[in.base] == 0 ? std::optional<std::int64_t>(in.disp) : std::nullopt;
            for (int r = 0; r < 16; ++r)
                if (insn::Clobbers(in, r)) p.holds[r].reset();
            p.regs.Step(in);
            if (loaded) p.holds[in.reg] = loaded;
            if (in.map == 0 && in.opcode == 0xE9) break;  // a tail call leaves the function
            const bool jcc = in.relative && ((in.map == 0 && in.opcode >= 0x70 && in.opcode <= 0x7F) ||
                                             (in.map == 1 && in.opcode2 >= 0x80 && in.opcode2 <= 0x8F));
            if (jcc) todo.push_back({in.target, p.regs, p.holds});
            p.at += in.len;
        }
    }
    if (cut)
        return fail("loaded 3D: %s's own function at RVA 0x%X has more than %zu instructions on its paths", base.c_str(),
                    found.front().inherited, kBudget);
    if (chains.size() != 1) {
        std::string list;
        for (const auto& [a, b] : chains) list += (list.empty() ? "" : ", ") + Hex(static_cast<std::uint64_t>(a)) + " +" + Hex(static_cast<std::uint64_t>(b));
        return fail("loaded 3D: expected %s's own function at RVA 0x%X to hand back one member of what one member of the object holds, "
                    "found %zu (%s)",
                    base.c_str(), found.front().inherited, chains.size(), list.c_str());
    }
    out.loadedAt = static_cast<std::uint64_t>(chains.begin()->first);
    out.data3DAt = static_cast<std::uint64_t>(chains.begin()->second);
    return true;
}

bool FindChildList(const Image& img, const Analysis& an, const std::string& cls, const std::string& base, ChildList& out, Fail& fail) {
    std::uint32_t own = 0, inherited = 0;
    if (!FindVtable(img, MangledClass(cls), own, fail) ||
        !FindVtable(img, MangledClass(base), inherited, fail))
        return false;
    const std::vector<std::uint32_t> mine = Virtuals(img, own), theirs = Virtuals(img, inherited);
    std::set<std::tuple<std::int64_t, std::int64_t, std::int64_t>> found;
    for (std::size_t s = 0; s < mine.size(); ++s) {
        if (s < theirs.size() && theirs[s] == mine[s]) continue;
        Regs regs = Regs::Entry();
        std::array<std::optional<std::int64_t>, 16> array{};  // the member of the node a register was loaded from
        std::set<std::pair<int, std::int64_t>> counts;            // (index register, word compared with it)
        std::set<std::tuple<std::int64_t, int, std::int64_t>> reads;  // (array member, index register, scale)
        for (const Insn& in : an.Body(mine[s])) {
            const bool self = in.HasMemory() && in.index == Insn::kNone && in.base >= 0 && in.base < 16 && regs.off[in.base] &&
                              *regs.off[in.base] == 0 && in.disp > 0;
            if (self && in.map == 0 && in.opsize16 && (in.opcode == 0x39 || in.opcode == 0x3B)) counts.emplace(in.reg, in.disp);
            if (in.map == 0 && in.opcode == 0x8B && in.rex_w && in.HasMemory() && in.base >= 0 && in.base < 16 && array[in.base] &&
                in.index != Insn::kNone && in.disp == 0)
                reads.emplace(*array[in.base], in.index, in.scale);
            const std::optional<std::int64_t> loaded =
                self && in.map == 0 && in.opcode == 0x8B && in.rex_w ? std::optional<std::int64_t>(in.disp) : std::nullopt;
            for (int r = 0; r < 16; ++r)
                if (insn::Clobbers(in, r)) array[r].reset();
            if (loaded) array[in.reg] = loaded;
            regs.Step(in);
        }
        for (const auto& [member, index, scale] : reads)
            for (const auto& [reg, count] : counts)
                if (reg == index) found.emplace(member, count, scale);
    }
    if (found.size() != 1) {
        std::string list;
        for (const auto& [m, c, st] : found)
            list += (list.empty() ? "" : ", ") + Hex(static_cast<std::uint64_t>(m)) + " count " + Hex(static_cast<std::uint64_t>(c)) +
                    " stride " + std::to_string(st);
        return fail("children: expected one array %s's own virtuals loop over by an index compared with a word of the node, found %zu (%s)",
                    cls.c_str(), found.size(), list.c_str());
    }
    const auto& [m, c, st] = *found.begin();
    out.childrenAt = static_cast<std::uint64_t>(m);
    out.countAt = static_cast<std::uint64_t>(c);
    out.stride = static_cast<std::uint64_t>(st);
    return true;
}

namespace {

// What `fn` multiplies, called as Multiply(parent in rcx, result in rdx, local
// in r8) with all three still in their registers: a float of the local
// (movss from r8), multiplied by the same float of the parent (mulss from
// rcx), stored at the same offset of the result (movss to rdx), the scale of
// rows of three floats; or the parent's 16-byte row at the same offset as
// three more rows below it, its top lane spread across a register
// (shufps x, x, 0xFF of that row), the scale in the fourth lane of rows of
// four. Each as {padded, the row or float's offset}.
void Multiplies(const Insns& body, std::set<std::pair<bool, std::int64_t>>& out) {
    std::array<bool, 16> arg{};
    arg[kRcx] = arg[kRdx] = arg[kR8] = true;
    std::array<std::optional<std::int64_t>, 16> local{}, product{}, row{};
    std::set<std::int64_t> rows;
    const auto at = [&](const Insn& in, int reg) {
        return in.HasMemory() && in.base == reg && in.index == Insn::kNone && arg[reg] ? std::optional<std::int64_t>(in.disp) : std::nullopt;
    };
    for (const Insn& in : body) {
        if (insn::IsCall(in) || IsIndirectCall(in)) break;
        int written = Insn::kNone;
        std::optional<std::int64_t> l, pr, r;
        if (in.map == 1 && in.has_modrm) {
            const bool scalar = in.rep == 0xF3, packed = in.rep == 0 && !in.opsize16 && !in.vex66;
            const int x = in.reg & 15;
            const bool store = (in.opcode2 == 0x11 || in.opcode2 == 0x29 || in.opcode2 == 0x2B) && in.HasMemory();
            if (scalar && in.opcode2 == 0x11 && in.HasMemory()) {
                if (const auto d = at(in, kRdx); d && product[x] == d) out.emplace(false, *d);
            } else if (store) {
            } else if (in.mod == 3 && (in.opcode2 == 0x11 || in.opcode2 == 0x29)) {
                written = in.rm & 15;
                if (packed) r = row[x];
            } else {
                written = x;
                if (scalar && in.opcode2 == 0x10) l = at(in, kR8);
                if (scalar && in.opcode2 == 0x59) {
                    const auto d = at(in, kRcx);
                    if (d && local[in.vex ? in.vvvv & 15 : x] == d) pr = d;
                }
                if (packed && (in.opcode2 == 0x28 || in.opcode2 == 0x10)) {
                    if (in.HasMemory()) {
                        r = at(in, kRcx);
                        if (r) rows.insert(*r);
                    } else {
                        r = row[in.rm & 15];
                    }
                }
                if (packed && in.opcode2 == 0xC6 && in.mod == 3 && in.has_imm && (in.imm & 0xFF) == 0xFF) {
                    const auto first = row[in.vex ? in.vvvv & 15 : x], second = row[in.rm & 15];
                    if (first && first == second && rows.count(*first - 0x10) && rows.count(*first - 0x20) && rows.count(*first - 0x30))
                        out.emplace(true, *first);
                }
            }
        } else if (in.map == 2 || in.map == 3) {
            written = in.reg & 15;
        }
        if (written != Insn::kNone) {
            local[written] = l;
            product[written] = pr;
            row[written] = r;
        }
        for (const int reg : {kRcx, kRdx, kR8})
            if (insn::Clobbers(in, reg)) arg[reg] = false;
    }
}

// The (parent, world, local) members each call in `body` to one of
// `multiplies` is handed: the local's address in r8 and, in rcx, the address
// of the world in the node a member of the object (its parent) points at, set
// by lea, add or sub on the loaded pointer. A block laid out after a ret or
// jmp starts with the registers as the first forward branch to it left them
// (Fallout 4's and Starfield's world update calls the multiply in a block
// after the epilogue that pops the register holding the object).
void ComposeCalls(const Insns& body, const std::set<std::uint32_t>& multiplies, std::set<std::tuple<std::int64_t, std::int64_t, std::int64_t>>& out) {
    using Held = std::array<std::optional<std::pair<std::int64_t, std::int64_t>>, 16>;  // (the member loaded, bytes added to it)
    Regs regs = Regs::Entry();
    Held held{};
    std::map<std::uint32_t, std::pair<Regs, Held>> branched;
    bool ended = false;
    for (const Insn& in : body) {
        if (ended) {
            const auto at = branched.find(in.rva);
            if (at != branched.end()) std::tie(regs, held) = at->second;
            ended = false;
        }
        if (in.map == 0 && in.opcode == 0xE8 && in.relative && multiplies.count(in.target) && held[kRcx] && held[kRcx]->second > 0 &&
            regs.off[kR8] && *regs.off[kR8] > 0)
            out.emplace(held[kRcx]->first, held[kRcx]->second, *regs.off[kR8]);
        const bool jump =
            in.relative && ((in.map == 0 && ((in.opcode >= 0x70 && in.opcode <= 0x7F) || in.opcode == 0xE9 || in.opcode == 0xEB)) ||
                            (in.map == 1 && in.opcode2 >= 0x80 && in.opcode2 <= 0x8F));
        if (jump && in.target > in.rva) branched.emplace(in.target, std::make_pair(regs, held));
        if (EndsBlock(in)) {
            ended = true;
            continue;
        }
        std::optional<std::pair<std::int64_t, std::int64_t>> next;
        int dst = Insn::kNone;
        const bool plainBase = in.HasMemory() && in.index == Insn::kNone && in.base >= 0 && in.base < 16;
        if (in.map == 0 && in.opcode == 0x8B && in.rex_w && plainBase && regs.off[in.base]) {
            dst = in.reg;
            next = std::make_pair(*regs.off[in.base] + in.disp, std::int64_t{0});
        } else if (in.map == 0 && in.opcode == 0x8D && in.rex_w && plainBase && held[in.base]) {
            dst = in.reg;
            next = std::make_pair(held[in.base]->first, held[in.base]->second + in.disp);
        } else if (in.map == 0 && (in.opcode == 0x81 || in.opcode == 0x83) && in.rex_w && in.has_modrm && in.mod == 3 && in.has_imm &&
                   ((in.reg & 7) == 0 || (in.reg & 7) == 5) && held[in.rm]) {
            dst = in.rm;
            next = std::make_pair(held[in.rm]->first, held[in.rm]->second + ((in.reg & 7) == 0 ? in.imm : -in.imm));
        } else if (const int to = insn::RegRegDst(in); to != Insn::kNone && in.rex_w) {
            dst = to;
            next = held[in.opcode == 0x8B ? in.rm : in.reg];
        }
        for (int r = 0; r < 16; ++r)
            if (insn::Clobbers(in, r)) held[r].reset();
        if (dst != Insn::kNone) held[dst] = next;
        regs.Step(in);
    }
}

}  // namespace

bool FindTransform(const Image& img, const Analysis& an, const std::string& cls, TransformShape& out, Fail& fail) {
    std::uint32_t vtable = 0;
    if (!FindVtable(img, MangledClass(cls), vtable, fail)) return false;
    const std::vector<std::uint32_t> virtuals = Virtuals(img, vtable);
    std::set<std::uint32_t> callees;
    for (const std::uint32_t v : virtuals)
        for (const Insn& in : an.Body(v))
            if (in.relative && in.map == 0 && in.opcode == 0xE8 && img.Text().Contains(in.target)) callees.insert(in.target);
    std::set<std::pair<bool, std::int64_t>> found;
    std::set<std::uint32_t> multiplies;
    for (const std::uint32_t fn : callees) {
        std::set<std::pair<bool, std::int64_t>> one;
        Multiplies(an.Body(fn), one);
        if (one.empty()) continue;
        multiplies.insert(fn);
        found.insert(one.begin(), one.end());
    }
    if (found.size() != 1) {
        std::string list;
        for (const auto& [padded, d] : found)
            list += (list.empty() ? "" : ", ") + std::string(padded ? "row " : "float ") + Hex(static_cast<std::uint64_t>(d));
        return fail("transform: expected one transform multiply among the functions %s's virtuals call, found %zu (%s)", cls.c_str(),
                    found.size(), list.c_str());
    }
    std::set<std::tuple<std::int64_t, std::int64_t, std::int64_t>> composed;
    for (const std::uint32_t v : virtuals) ComposeCalls(an.Body(v), multiplies, composed);
    if (composed.size() != 1) {
        std::string list;
        for (const auto& [p, w, l] : composed)
            list += (list.empty() ? "" : ", ") + std::string("parent ") + Hex(static_cast<std::uint64_t>(p)) + " world " +
                    Hex(static_cast<std::uint64_t>(w)) + " local " + Hex(static_cast<std::uint64_t>(l));
        return fail("transform: expected %s's virtuals to hand the multiply (%s) one parent's world and the node's own local, found %zu (%s)",
                    cls.c_str(), List(multiplies).c_str(), composed.size(), list.c_str());
    }
    const auto& [padded, d] = *found.begin();
    const auto& [parent, world, local] = *composed.begin();
    out.padded = padded;
    out.scaleAt = static_cast<std::uint64_t>(padded ? d + 12 : d);
    out.size = static_cast<std::uint64_t>(padded ? d + 16 : d + 4);
    out.parentAt = static_cast<std::uint64_t>(parent);
    out.worldAt = static_cast<std::uint64_t>(world);
    out.localAt = static_cast<std::uint64_t>(local);
    return true;
}

bool FindNodeName(const Image& img, const Analysis& an, const std::string& cls, std::uint64_t& at, Fail& fail) {
    std::uint32_t vtable = 0;
    if (!FindVtable(img, MangledClass(cls), vtable, fail)) return false;
    std::set<std::int64_t> found;
    for (const std::uint32_t v : Virtuals(img, vtable)) {
        Regs regs = Regs::Entry();
        std::array<bool, 16> name{};  // holds the qword the pointer handed in rdx points at
        bool rdxHanded = true;
        std::optional<std::int64_t> compared;
        for (const Insn& in : an.Body(v)) {
            if (insn::IsCall(in) || IsIndirectCall(in) || EndsBlock(in)) break;
            const bool plain = in.HasMemory() && in.index == Insn::kNone && in.base >= 0 && in.base < 16;
            const bool loadsName = in.map == 0 && in.opcode == 0x8B && in.rex_w && plain && in.base == kRdx && rdxHanded && in.disp == 0;
            if (in.map == 0 && (in.opcode == 0x39 || in.opcode == 0x3B) && in.rex_w && plain && regs.off[in.base] &&
                *regs.off[in.base] == 0 && in.disp > 0 && name[in.reg])
                compared = in.disp;
            // cmove r64, r64: the object handed back when the compare held.
            if (compared && in.map == 1 && in.opcode2 == 0x44 && in.rex_w && in.mod == 3 && in.reg == kRax && regs.off[in.rm] &&
                *regs.off[in.rm] == 0)
                found.insert(*compared);
            for (int r = 0; r < 16; ++r)
                if (insn::Clobbers(in, r)) name[r] = false;
            if (insn::Clobbers(in, kRdx)) rdxHanded = false;
            if (loadsName) name[in.reg] = true;
            regs.Step(in);
        }
    }
    if (found.size() != 1)
        return fail("node name: expected one member %s's virtuals compare with the name they are handed and hand back the object "
                    "when it matches, found %zu (%s)",
                    cls.c_str(), found.size(), List(found).c_str());
    at = static_cast<std::uint64_t>(*found.begin());
    return true;
}

namespace {

// Where a call to `fn` lands once jump thunks, and forwarders that hand rcx on
// unchanged to their one call, are passed through (Skyrim SE's BSFixedString
// destructor forwards to the release; Fallout 4's jumps to it).
std::uint32_t PassThrough(const Image& img, const Analysis& an, std::uint32_t fn) {
    for (int hop = 0; hop < 4; ++hop) {
        const Insns& body = an.Body(fn);
        if (body.empty()) break;
        if (body[0].relative && (body[0].opcode == 0xE9 || body[0].opcode == 0xEB) && img.Text().Contains(body[0].target)) {
            fn = body[0].target;
            continue;
        }
        if (body.size() > 8) break;
        std::optional<std::uint32_t> to;
        bool forwards = true;
        for (const Insn& in : body) {
            const bool epilogue = in.opcode == 0xC3 || in.opcode == 0x90 || (in.map == 1 && in.opcode2 == 0x1F) ||
                                  (in.map == 0 && (in.opcode == 0x83 || in.opcode == 0x81) && in.mod == 3 && in.rm == kRsp) ||
                                  (in.map == 0 && in.opcode >= 0x58 && in.opcode <= 0x5F);
            if (in.relative && in.opcode == 0xE8) {
                forwards = forwards && !to;
                to = in.target;
            } else if (IsIndirectCall(in) || (!to && insn::Clobbers(in, kRcx)) || (to && !epilogue)) {
                forwards = false;
            }
        }
        if (!to || !forwards || !img.Text().Contains(*to)) break;
        fn = *to;
    }
    return fn;
}

// What a pooled string's release reads off the pointer it is handed the
// address of: the dwords and qwords it loads from the entry, counted from
// that pointer, whether it reads or steps back to anything before it, and
// whether it touches anything at or after it.
struct PoolRelease {
    bool behind = false;
    bool ahead = false;
    std::set<std::int64_t> dwords, qwords;
};

PoolRelease ReadRelease(const Insns& body) {
    PoolRelease out;
    std::array<bool, 16> slot{};  // holds the address handed in rcx
    slot[kRcx] = true;
    std::array<std::optional<std::int64_t>, 16> held{};  // the pointer at that address, plus this
    for (const Insn& in : body) {
        const bool plain = in.HasMemory() && in.index == Insn::kNone && in.base >= 0 && in.base < 16;
        if (plain && held[in.base] && !(in.map == 0 && in.opcode == 0x8D)) {
            const std::int64_t at = *held[in.base] + in.disp;
            (at < 0 ? out.behind : out.ahead) = true;
            if (in.map == 0 && in.opcode == 0x8B && !in.opsize16) (in.rex_w ? out.qwords : out.dwords).insert(at);
        }
        int dst = Insn::kNone;
        std::optional<std::int64_t> next;
        bool nextSlot = false;
        if (in.map == 0 && in.opcode == 0x8B && in.rex_w && plain && slot[in.base] && in.disp == 0) {
            dst = in.reg;
            next = 0;
        } else if (in.map == 0 && in.opcode == 0x8D && in.rex_w && plain && held[in.base]) {
            dst = in.reg;
            next = *held[in.base] + in.disp;
            if (*next < 0) out.behind = true;
        } else if (const int to = insn::RegRegDst(in); to != Insn::kNone && in.rex_w) {
            const int from = in.opcode == 0x8B ? in.rm : in.reg;
            dst = to;
            next = held[from];
            nextSlot = slot[from];
        }
        for (int r = 0; r < 16; ++r)
            if (insn::Clobbers(in, r)) {
                slot[r] = false;
                held[r].reset();
            }
        if (dst != Insn::kNone) {
            held[dst] = next;
            slot[dst] = nextSlot;
        }
    }
    return out;
}

// A string pool's text getter: while a bit of the entry's flags dword is set
// the entry is a proxy for another, so it follows the proxy and asks again,
// and otherwise hands back entry + text.
struct TextGetter {
    std::uint32_t rva;
    std::int64_t flags, proxy, text;
};

// The getter starting at `start` whose lea rax, [rcx + text] is at `leaAt`:
// it loads a flags dword off rcx, shifts or masks it at most twice and tests
// it, branches to the lea, and otherwise loads the proxy into rcx and jumps
// back to `start`.
std::optional<TextGetter> ReadTextGetter(const Image& img, std::uint32_t start, std::uint32_t leaAt) {
    Insns seq;
    for (std::uint32_t at = start; at <= leaAt;) {
        Insn in;
        if (!cameraunlock::memory::DecodeX64(img.At(at), leaAt + 5 - at, at, in)) return std::nullopt;
        seq.push_back(in);
        at += in.len;
    }
    if (seq.size() < 6 || seq.back().rva != leaAt) return std::nullopt;
    const Insn& load = seq[0];
    if (load.map != 0 || load.opcode != 0x8B || load.rex_w || load.opsize16 || !load.IsMem(kRcx) || load.reg == kRcx) return std::nullopt;
    const int flags = load.reg;
    std::size_t k = 1;
    const auto onFlags = [&](const Insn& in) { return in.has_modrm && in.mod == 3 && in.rm == flags; };
    while (k < 3 && k < seq.size() && seq[k].map == 0 &&
           ((seq[k].opcode == 0xC1 || seq[k].opcode == 0xD1) || ((seq[k].opcode == 0x81 || seq[k].opcode == 0x83) && (seq[k].reg & 7) == 4)) &&
           onFlags(seq[k]))
        ++k;
    if (seq.size() != k + 5) return std::nullopt;
    const Insn& test = seq[k];
    const bool tests = (test.map == 0 && (test.opcode == 0xA8 || test.opcode == 0xA9) && flags == kRax) ||
                       (test.map == 0 && (test.opcode == 0xF6 || test.opcode == 0xF7) && (test.reg & 7) == 0 && onFlags(test)) ||
                       (test.map == 1 && test.opcode2 == 0xBA && (test.reg & 7) == 4 && onFlags(test));
    const Insn& branch = seq[k + 1];
    const bool branches = branch.relative && branch.target == leaAt &&
                          ((branch.map == 0 && branch.opcode >= 0x70 && branch.opcode <= 0x7F) ||
                           (branch.map == 1 && branch.opcode2 >= 0x80 && branch.opcode2 <= 0x8F));
    const Insn& follow = seq[k + 2];
    const bool follows = follow.map == 0 && follow.opcode == 0x8B && follow.rex_w && follow.reg == kRcx && follow.IsMem(kRcx);
    const Insn& again = seq[k + 3];
    const bool asks = again.relative && (again.opcode == 0xE9 || again.opcode == 0xEB) && again.target == start;
    const Insn& lea = seq[k + 4];
    if (!tests || !branches || !follows || !asks || !insn::IsLea(lea, kRax) || !lea.IsMem(kRcx) || lea.disp <= 0) return std::nullopt;
    return TextGetter{start, load.disp, follow.disp, lea.disp};
}

// Every text getter in .text, found by its tail: a jump back to its start,
// then lea rax, [rcx + disp8]; ret.
std::vector<TextGetter> TextGetters(const Image& img) {
    std::vector<TextGetter> out;
    const cameraunlock::memory::pe::Section& t = img.Text();
    for (std::uint32_t at = t.rva + 2; at + 5 <= t.rva + t.size; ++at) {
        const std::uint8_t* p = img.At(at);
        if (p[0] != 0x48 || p[1] != 0x8D || p[2] != 0x41 || p[4] != 0xC3) continue;
        std::vector<std::int64_t> starts;
        if (at >= t.rva + 5 && img.U8(at - 5) == 0xE9) starts.push_back(static_cast<std::int64_t>(at) + static_cast<std::int32_t>(img.U32(at - 4)));
        if (img.U8(at - 2) == 0xEB) starts.push_back(static_cast<std::int64_t>(at) + static_cast<std::int8_t>(img.U8(at - 1)));
        for (const std::int64_t start : starts) {
            if (start >= at || at - start > 0x40 || !t.Contains(static_cast<std::uint64_t>(start))) continue;
            if (const auto g = ReadTextGetter(img, static_cast<std::uint32_t>(start), at)) out.push_back(*g);
        }
    }
    return out;
}

}  // namespace

bool FindNameText(const Image& img, const Analysis& an, const std::string& cls, std::uint64_t nameAt, std::uint64_t& at, Fail& fail) {
    std::uint32_t vtable = 0;
    if (!FindVtable(img, MangledClass(cls), vtable, fail)) return false;
    const std::vector<std::uint32_t> virtuals = Virtuals(img, vtable);
    if (virtuals.empty()) return fail("name text: %s's vtable has no destructor", cls.c_str());
    std::set<std::uint32_t> releases;
    std::set<std::uint32_t> handedThis;
    const auto handsName = [&](std::uint32_t fn, bool deeper) {
        const Insns& body = an.Body(fn);
        for (const auto& [k, site] : Calls(body)) {
            const Insn& call = body[k];
            if (!call.relative || !img.Text().Contains(call.target) || !site.regs.off[kRcx]) continue;
            if (*site.regs.off[kRcx] == static_cast<std::int64_t>(nameAt)) releases.insert(PassThrough(img, an, call.target));
            else if (deeper && *site.regs.off[kRcx] == 0) handedThis.insert(call.target);
        }
    };
    handsName(PassThrough(img, an, virtuals[0]), true);
    for (const std::uint32_t fn : handedThis) handsName(fn, false);
    if (releases.size() != 1)
        return fail("name text: expected %s's destructor to hand the address of its name at +%s to one release, found %zu (%s)", cls.c_str(),
                    Hex(nameAt).c_str(), releases.size(), List(releases).c_str());
    const std::uint32_t release = *releases.begin();
    const PoolRelease read = ReadRelease(an.Body(release));
    if (read.behind && read.ahead)
        return fail("name text: the release %s reads the entry both before and after the pointer it is handed, so where the "
                    "characters start is not told",
                    Hex(release).c_str());
    if (read.behind) {
        at = 0;
        return true;
    }
    std::set<std::int64_t> texts;
    std::vector<std::uint32_t> getters;
    for (const TextGetter& g : TextGetters(img)) {
        if (!read.dwords.count(g.flags) || !read.qwords.count(g.proxy)) continue;
        texts.insert(g.text);
        getters.push_back(g.rva);
    }
    if (texts.size() != 1)
        return fail("name text: the release %s reads the entry from the pointer it is handed (dwords %s, qwords %s); expected the text "
                    "getters following a proxy it also reads to agree on one text offset, found %zu (%s at %s)",
                    Hex(release).c_str(), List(read.dwords).c_str(), List(read.qwords).c_str(), texts.size(), List(texts).c_str(),
                    List(getters).c_str());
    at = static_cast<std::uint64_t>(*texts.begin());
    return true;
}

bool FindFlatBones(const Image& img, const Analysis& an, const std::string& cls, FlatBones& out, Fail& fail) {
    std::uint32_t vtable = 0;
    if (!FindVtable(img, MangledClass(cls), vtable, fail)) return false;
    std::set<std::uint32_t> fns;
    for (const std::uint32_t v : Virtuals(img, vtable)) {
        fns.insert(v);
        for (const Insn& in : an.Body(v))
            if (in.relative && in.map == 0 && (in.opcode == 0xE8 || in.opcode == 0xE9) && img.Text().Contains(in.target)) fns.insert(in.target);
    }
    struct Hit {
        std::uint32_t fn;
        FlatBones bones;
    };
    std::vector<Hit> hits;
    for (const std::uint32_t fn : fns) {
        const Insns& body = an.Body(fn);
        Regs regs = Regs::Entry();
        // The member of the object a register's pointer was loaded from, kept
        // through the lea, mov and add that index into what it points at.
        std::array<std::optional<std::int64_t>, 16> table{};
        std::set<std::int64_t> counts, strides;
        std::map<std::int64_t, std::set<std::int64_t>> stores;  // by member, the dword offsets stored into what it points at
        for (const Insn& in : body) {
            const bool fromObject = in.HasMemory() && in.index == Insn::kNone && in.base >= 0 && in.base < 16 && regs.off[in.base] &&
                                    *regs.off[in.base] == 0 && in.disp > 0;
            if (fromObject && in.map == 0 && !in.rex_w && !in.opsize16 && (in.opcode == 0x8B || in.opcode == 0x39 || in.opcode == 0x3B))
                counts.insert(in.disp);
            const bool dwordStore = in.HasMemory() && ((in.map == 0 && in.opcode == 0x89 && !in.rex_w && !in.opsize16) || IsFloatStore(in));
            const auto tagged = [&](int r) { return r >= 0 && r < 16 ? table[r] : std::nullopt; };
            if (dwordStore) {
                if (const auto t = tagged(in.base) ? tagged(in.base) : tagged(in.index)) stores[*t].insert(in.disp);
            }
            if (in.map == 0 && (in.opcode == 0x81 || in.opcode == 0x83) && in.rex_w && in.has_modrm && in.mod == 3 && (in.reg & 7) == 0 &&
                in.rm != kRsp && in.has_imm && in.imm > 0)
                strides.insert(in.imm);
            std::optional<std::int64_t> next;
            int dst = Insn::kNone;
            if (fromObject && in.map == 0 && in.opcode == 0x8B && in.rex_w) {
                dst = in.reg;
                next = in.disp;
            } else if (in.map == 0 && in.opcode == 0x8D && in.rex_w && in.HasMemory()) {
                dst = in.reg;
                next = tagged(in.base) ? tagged(in.base) : tagged(in.index);
            } else if (const int to = insn::RegRegDst(in); to != Insn::kNone && in.rex_w) {
                dst = to;
                next = tagged(in.opcode == 0x8B ? in.rm : in.reg);
            } else if (in.map == 0 && (in.opcode == 0x01 || in.opcode == 0x03) && in.rex_w && in.has_modrm && in.mod == 3) {
                const int sum = in.opcode == 0x01 ? in.rm : in.reg, added = in.opcode == 0x01 ? in.reg : in.rm;
                dst = sum;
                next = tagged(sum) ? tagged(sum) : tagged(added);
            }
            for (int r = 0; r < 16; ++r)
                if (insn::Clobbers(in, r)) table[r].reset();
            if (dst != Insn::kNone) table[dst] = next;
            regs.Step(in);
        }
        // A bone's world: sixteen dwords stored one after another, and no
        // more, so a local and a world stored back to back is no match.
        std::set<std::pair<std::int64_t, std::int64_t>> worlds;  // member, offset in the entry
        for (const auto& [member, offsets] : stores)
            for (const std::int64_t first : offsets) {
                bool run = !offsets.count(first - 4) && !offsets.count(first + 0x40);
                for (int k = 1; k < 16 && run; ++k) run = offsets.count(first + 4 * k) != 0;
                if (run) worlds.emplace(member, first);
            }
        if (worlds.size() != 1 || counts.size() != 1) continue;
        const auto [member, world] = *worlds.begin();
        std::vector<std::int64_t> fit;
        for (const std::int64_t stride : strides)
            if (stride >= world + 0x40 && stride <= 0x1000 && stride % 16 == 0) fit.push_back(stride);
        if (fit.size() != 1) continue;
        hits.push_back({fn, {static_cast<std::uint64_t>(*counts.begin()), static_cast<std::uint64_t>(member),
                             static_cast<std::uint64_t>(fit[0]), static_cast<std::uint64_t>(world)}});
    }
    if (hits.size() != 1) {
        std::string list;
        for (const Hit& h : hits) list += (list.empty() ? "" : ", ") + Hex(h.fn);
        return fail("flat bones: expected one function of %s's that walks a table of entries and stores a world of sixteen floats into "
                    "each, found %zu (%s)",
                    cls.c_str(), hits.size(), list.c_str());
    }
    out = hits[0].bones;
    return true;
}

bool FindLightObject(const Image& img, const Analysis& an, const std::string& cls, std::uint64_t& at, Fail& fail) {
    std::uint32_t vtable = 0;
    if (!FindVtable(img, MangledClass(cls), vtable, fail)) return false;
    std::set<std::int64_t> members;
    for (const std::uint32_t v : Virtuals(img, vtable)) {
        Regs regs = Regs::Entry();
        std::array<bool, 16> handed{};
        handed[kRdx] = true;
        for (const Insn& in : an.Body(v)) {
            if (in.map == 0 && in.opcode == 0x89 && in.rex_w && in.HasMemory() && in.index == Insn::kNone && in.base >= 0 && in.base < 16 &&
                regs.off[in.base] && *regs.off[in.base] == 0 && in.disp > 0 && handed[in.reg])
                members.insert(in.disp);
            const int to = insn::RegRegDst(in);
            const bool copy = to != Insn::kNone && in.rex_w && handed[in.opcode == 0x8B ? in.rm : in.reg];
            for (int r = 0; r < 16; ++r)
                if (insn::Clobbers(in, r)) handed[r] = false;
            if (copy) handed[to] = true;
            regs.Step(in);
            if (insn::IsCall(in)) break;
        }
    }
    if (members.size() != 1)
        return fail("light object: expected one member a %s virtual stores the pointer it is handed into, found %zu (%s)", cls.c_str(),
                    members.size(), List(members).c_str());
    at = static_cast<std::uint64_t>(*members.begin());
    return true;
}

bool FindWorldBound(const Image& img, const Analysis& an, const std::string& cls, std::uint64_t& at, Fail& fail) {
    std::uint32_t vtable = 0;
    if (!FindVtable(img, MangledClass(cls), vtable, fail)) return false;
    std::set<std::int64_t> bounds;
    for (const std::uint32_t v : Virtuals(img, vtable))
        for (const auto& [k, site] : Calls(an.Body(v))) {
            if (an.Body(v)[k].opcode != 0xE8 || !site.regs.off[kRcx] || *site.regs.off[kRcx] <= 0 || site.regs.off[kRdx]) continue;
            // rdx: a child, moved on to the same member.
            const Insn* w = site.writer[kRdx];
            std::optional<std::int64_t> child;
            if (w && w->map == 0 && (w->opcode == 0x81 || w->opcode == 0x83) && w->rex_w && w->has_modrm && w->mod == 3 &&
                (w->reg & 7) == 0 && w->rm == kRdx && w->has_imm)
                child = w->imm;
            else if (w && insn::IsLea(*w, kRdx) && w->index == Insn::kNone && w->base >= 0 && w->base < 16 && w->base != kRdx &&
                     w->base != kRsp && w->base != kRbp)  // not a local
                child = w->disp;
            if (child && *child == *site.regs.off[kRcx]) bounds.insert(*child);
        }
    if (bounds.size() != 1)
        return fail("world bound: expected one member a %s virtual hands a call of its own and of another node's, found %zu (%s)", cls.c_str(),
                    bounds.size(), List(bounds).c_str());
    at = static_cast<std::uint64_t>(*bounds.begin());
    return true;
}

}  // namespace uht::creation::code
