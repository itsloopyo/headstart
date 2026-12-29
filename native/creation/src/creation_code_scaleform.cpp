// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "creation_code_internal.h"

#include <algorithm>
#include <array>
#include <cctype>
#include <map>
#include <optional>
#include <set>
#include <tuple>
#include <utility>
#include <vector>

namespace uht::creation::code {

bool FindDisplayFields(const Analysis& an, const Scope& scope, DisplayFields& out, Fail& fail) {
    if (scope.flagsAt <= scope.pendingAt) return fail("display fields: the scope's flags at +0x%llX do not follow its pending DisplayInfo",
                                                      static_cast<unsigned long long>(scope.flagsAt));
    const std::int64_t flagsAt = static_cast<std::int64_t>(scope.flagsAt - scope.pendingAt);
    const std::uint32_t set = scope.set;
    const Insns& body = an.Body(set);
    // A register holding the flags, from the DisplayInfo in `base`, shifted
    // down by `shift`.
    struct Flags {
        int base;
        int shift;
    };
    std::array<std::optional<Flags>, 16> flags{};
    std::map<std::uint32_t, std::set<std::int64_t>> guarded;
    const auto singleBit = [](std::int64_t v) { return v > 0 && v <= 0x80 && (v & (v - 1)) == 0; };
    const auto flagsByte = [&](const Insn& in) { return in.HasMemory() && in.index == Insn::kNone && in.base >= 0 && in.base < 16 &&
                                                         (in.disp == flagsAt || in.disp == flagsAt + 1); };
    for (std::size_t k = 0; k < body.size(); ++k) {
        const Insn& in = body[k];
        // A byte operand in rm 4 to 7 with no REX is ah, ch, dh or bh: bits 8
        // to 15 of register rm - 4, which no flag register is tracked as.
        const bool byteOp = in.map == 0 ? (in.opcode == 0xF6 || in.opcode == 0xC0 || in.opcode == 0xD0)
                                        : (in.map == 1 && in.opcode2 == 0xB6);
        const bool high = byteOp && in.has_modrm && in.mod == 3 && !in.rex && in.rm >= 4 && in.rm < 8;
        if (high) flags[in.rm - 4].reset();
        std::optional<std::pair<std::uint32_t, int>> tested;  // the bit and the DisplayInfo's register
        if (in.map == 0 && in.opcode == 0xF6 && (in.reg & 7) == 0 && in.has_imm && singleBit(in.imm)) {
            if (flagsByte(in)) tested = {static_cast<std::uint32_t>(in.imm) << (in.disp == flagsAt ? 0 : 8), in.base};
            else if (in.mod == 3 && !high && flags[in.rm]) tested = {static_cast<std::uint32_t>(in.imm) << flags[in.rm]->shift, flags[in.rm]->base};
        } else if (in.map == 0 && in.opcode == 0xA8 && singleBit(in.imm) && flags[0]) {  // test al, imm8
            tested = {static_cast<std::uint32_t>(in.imm) << flags[0]->shift, flags[0]->base};
        }
        std::optional<Flags> next;
        int dst = Insn::kNone;
        if (in.map == 1 && (in.opcode2 == 0xB6 || in.opcode2 == 0xB7) && in.has_modrm) {
            dst = in.reg;
            if (in.mod != 3 && flagsByte(in) && in.disp == flagsAt) next = Flags{in.base, 0};
            else if (in.mod == 3 && !high) next = flags[in.rm];
        } else if (in.map == 0 && (in.opcode == 0xC0 || in.opcode == 0xC1 || in.opcode == 0xD0 || in.opcode == 0xD1) &&
                   in.has_modrm && in.mod == 3 && (in.reg & 7) == 5 && !high && flags[in.rm]) {
            // shr r, imm8, or D0 and D1's shr r, 1
            dst = in.rm;
            const int by = in.opcode >= 0xD0 ? 1 : static_cast<int>(in.imm);
            next = Flags{flags[in.rm]->base, flags[in.rm]->shift + by};
        } else if (const int to = insn::RegRegDst(in); to != Insn::kNone) {
            dst = to;
            next = flags[in.opcode == 0x8B ? in.rm : in.reg];
        }
        for (int r = 0; r < 16; ++r)
            if (insn::Clobbers(in, r)) flags[r].reset();
        if (dst != Insn::kNone) flags[dst] = next;
        if (!tested) continue;
        // The double the bit guards: the first one loaded off the DisplayInfo
        // in the three instructions after the test.
        for (std::size_t j = k + 1; j < body.size() && j <= k + 3; ++j) {
            const Insn& load = body[j];
            if (!(load.map == 1 && load.opcode2 == 0x10 && load.rep == 0xF2 && load.HasMemory())) continue;
            if (load.base == tested->second && load.index == Insn::kNone && load.disp >= 0 && load.disp < flagsAt)
                guarded[tested->first].insert(load.disp);
            break;
        }
    }
    const auto one = [&](std::uint32_t bit, const char* what, std::uint64_t& at) {
        const auto it = guarded.find(bit);
        const std::size_t n = it == guarded.end() ? 0 : it->second.size();
        if (n != 1)
            return fail("display fields: expected one double the DisplayInfo setter at RVA 0x%X reads under flag 0x%X (%s), found %zu (%s)",
                        set, bit, what, n, n ? List(it->second).c_str() : "");
        at = static_cast<std::uint64_t>(*it->second.begin());
        return true;
    };
    return one(kDisplayX, "x", out.xAt) && one(kDisplayY, "y", out.yAt) && one(kDisplayXScale, "x scale", out.xScaleAt) &&
           one(kDisplayYScale, "y scale", out.yScaleAt);
}

bool FindScope(const Image& img, const Analysis& an, const std::string& cls, Scope& out, Fail& fail) {
    std::uint32_t vtable = 0;
    if (!FindVtable(img, MangledClass(cls), vtable, fail)) return false;

    // init(scope, clip): stores the clip at scope+0 and passes scope + current
    // in r8 to what reads the clip's DisplayInfo.
    const auto initOf = [&](std::uint32_t fn, std::uint64_t& current) {
        const Insns body = an.Body(fn);
        bool storesClip = false;
        Regs regs = Regs::Entry();
        for (const Insn& in : body) {
            if (in.opcode == 0x89 && in.rex_w && in.reg == kRdx && in.index == Insn::kNone && in.base >= 0 && in.base < 16 &&
                regs.off[in.base] && *regs.off[in.base] + in.disp == 0)
                storesClip = true;
            if (insn::IsCall(in) && storesClip && regs.off[kR8] && *regs.off[kR8] > 0) {
                current = static_cast<std::uint64_t>(*regs.off[kR8]);
                return true;
            }
            regs.Step(in);
        }
        return false;
    };
    // apply(scope): tests the u16 dirty flags first, then tail-calls what
    // writes the DisplayInfo at scope + pending, passed in r8.
    const auto applyOf = [&](std::uint32_t fn, std::uint64_t& pending, std::uint64_t& flags, std::uint32_t& set) {
        const Insns body = an.Body(fn);
        if (body.empty()) return false;
        const Insn& first = body[0];
        if (!insn::IsTwoByte(first, 0xB7) || !first.IsMem(kRcx) || first.disp <= 0) return false;
        Regs regs = Regs::Entry();
        for (const Insn& in : body) {
            if (in.opcode == 0xE9 && in.relative) {
                if (!regs.off[kR8] || *regs.off[kR8] <= 0) return false;
                pending = static_cast<std::uint64_t>(*regs.off[kR8]);
                flags = static_cast<std::uint64_t>(first.disp);
                set = in.target;
                return true;
            }
            if (in.opcode == 0xE8) return false;
            regs.Step(in);
        }
        return false;
    };

    std::set<std::tuple<std::uint32_t, std::uint32_t, std::uint64_t, std::uint64_t, std::uint64_t, std::uint32_t>> found;
    for (std::uint32_t slot = 0; img.Rdata().Contains(vtable + slot * 8, 8); ++slot) {
        const std::uint64_t ptr = *reinterpret_cast<const std::uint64_t*>(img.At(vtable + slot * 8));
        if (ptr < img.PointerBase() || !img.Text().Contains(ptr - img.PointerBase())) break;
        const auto fn = static_cast<std::uint32_t>(ptr - img.PointerBase());
        const Insns body = an.Body(fn);
        // Calls handed the same stack object in rcx, in order.
        std::vector<std::pair<std::int64_t, std::uint32_t>> onStack;
        for (const auto& [k, site] : Calls(body)) {
            const Insn* c = site.writer[kRcx];
            if (insn::IsCall(body[k]) && c && c->opcode == 0x8D && c->rex_w && c->index == Insn::kNone &&
                (c->base == kRsp || c->base == kRbp))
                onStack.emplace_back(c->base * 0x100000000ll + c->disp, body[k].target);
        }
        for (std::size_t a = 0; a < onStack.size(); ++a)
            for (std::size_t b = a + 1; b < onStack.size(); ++b) {
                if (onStack[a].first != onStack[b].first || onStack[a].second == onStack[b].second) continue;
                Scope s;
                s.init = onStack[a].second;
                s.apply = onStack[b].second;
                if (initOf(s.init, s.currentAt) && applyOf(s.apply, s.pendingAt, s.flagsAt, s.set))
                    found.insert({s.init, s.apply, s.currentAt, s.pendingAt, s.flagsAt, s.set});
            }
    }
    if (found.size() != 1) return fail("scope: expected one DisplayInfo init and apply pair in %s's virtuals, found %zu", cls.c_str(), found.size());
    std::tie(out.init, out.apply, out.currentAt, out.pendingAt, out.flagsAt, out.set) = *found.begin();
    return true;
}

bool FindMovieLoad(const Image& img, const Analysis& an, const std::string& movie, MovieLoad& out, Fail& fail) {
    std::set<std::pair<std::uint64_t, bool>> found;
    std::size_t loads = 0;
    for (std::uint32_t text : Strings(img, movie)) {
        for (const cameraunlock::memory::x64::Ref& r : an.RipTo(text)) {
            const std::uint32_t fn = an.PrimaryOf(r.site);
            if (!fn) continue;
            const Insns& body = an.Function(fn);
            const std::size_t at = Analysis::IndexOf(body, r.site);
            if (at == SIZE_MAX || !insn::IsLea(body[at], kR9)) continue;
            for (const auto& [k, site] : Calls(body)) {
                if (k < at || !insn::IsCall(body[k])) continue;
                if (site.writer[kR9] != &body[at]) break;
                ++loads;
                // Scaleform's LoadMovie(manager, menu, &menu->movie, name, ...,
                // scale mode, alpha[, fit]): the menu in rdx, the slot in r8.
                const Insn* menu = site.writer[kRdx];
                const Insn* slot = site.writer[kR8];
                if (!menu || menu->opcode != 0x8B || !menu->rex_w || menu->mod != 3 || !LeaOf(slot, kR8, menu->rm) || slot->disp <= 0)
                    break;
                std::optional<std::int64_t> mode;
                for (const auto& [d, w] : site.stack)
                    if (insn::IsMovDwordImm(*w) && w->imm == 2) {
                        if (mode) return fail("movie %s: two stack arguments read 2, so the scale mode is not known", movie.c_str());
                        mode = d;
                    }
                if (!mode) break;
                bool stretched = true;
                if (const auto fit = site.stack.find(*mode + 0x10); fit != site.stack.end()) {
                    const Insn& w = *fit->second;
                    if (w.opcode != 0xC6 || !w.has_imm || (w.imm != 0 && w.imm != 1))
                        return fail("movie %s: the argument after its alpha is not a fit flag of 0 or 1", movie.c_str());
                    stretched = w.imm == 0;
                }
                found.insert({static_cast<std::uint64_t>(slot->disp), stretched});
                break;
            }
        }
    }
    if (found.size() != 1)
        return fail("movie %s: expected one load of it into a menu, found %zu (of %zu calls handed its name)", movie.c_str(),
                    found.size(), loads);
    out.movieAt = found.begin()->first;
    out.stretched = found.begin()->second;
    return true;
}

namespace {

// Whether `body` does nothing but copy 0x34 bytes in a row from the object it is handed to where rdx points.
bool CopiesViewport(const Insns& body) {
    std::int64_t from = -1, read = 0, written = 0;
    for (const Insn& in : body) {
        if (in.opcode == 0xC3) return read == 0x34 && written == 0x34;
        const bool sse = in.map == 1 && (in.opcode2 == 0x10 || in.opcode2 == 0x11);
        const bool plain = in.map == 0 && (in.opcode == 0x8B || in.opcode == 0x89) && !in.rex_w;
        if (!sse && !plain) return false;
        const int bytes = sse ? 16 : 4;
        if (in.IsMem(kRcx)) {
            if (from < 0) from = in.disp;
            if (in.disp != from + read) return false;
            read += bytes;
        } else if (in.IsMem(kRdx) && in.disp == written) {
            written += bytes;
        } else {
            return false;
        }
    }
    return false;
}

// The one slot of a movie that `body`, a menu's virtual, calls, handing it nothing but numbers. -1 where it does more.
int OnlyMovieSlot(const Insns& body) {
    Regs regs = Regs::Entry();
    std::array<bool, 16> movie{}, vtable{};
    int slot = -1;
    for (const Insn& in : body) {
        const bool jumps = in.map == 0 && in.opcode == 0xFF && in.has_modrm && (in.reg & 7) == 4;
        if (insn::IsCall(in)) return -1;
        if (IsIndirectCall(in) || jumps) {
            if (slot >= 0 || !in.HasMemory() || in.index != Insn::kNone || in.base < 0 || in.base >= 16 || !vtable[in.base] || in.disp % 8) return -1;
            slot = static_cast<int>(in.disp / 8);
        }
        const bool loads = insn::IsMovRegFromMem(in, in.reg) && in.rex_w && in.index == Insn::kNone && in.base >= 0 && in.base < 16;
        const bool isMovie = loads && regs.off[in.base] == 0 && in.disp > 0, isTable = loads && movie[in.base] && in.disp == 0;
        if (slot < 0 && insn::Clobbers(in, kRdx) && !in.has_imm) return -1;
        regs.Step(in);
        for (int r = 0; r < 16; ++r)
            if (insn::Clobbers(in, r)) movie[r] = vtable[r] = false;
        if (isMovie) movie[in.reg] = true;
        if (isTable) vtable[in.reg] = true;
        if (in.opcode == 0xC3 || jumps) return slot;
    }
    return slot;
}

// What a call gets of two whole numbers that stand side by side in what the pointer at `global` points to.
struct Handed {
    std::uint32_t to = 0;
    bool tells = false;  // as the fourth and fifth of what it is handed; else as the second and third
    std::int64_t at = 0;  // the first of them in there
};
std::optional<Handed> HandedOn(const Insns& body, std::size_t load) {
    const int held = body[load].reg;
    std::array<std::optional<std::int64_t>, 16> number{};
    std::optional<std::int64_t> fifth;
    for (std::size_t i = load + 1; i < body.size() && i <= load + 40; ++i) {
        const Insn& in = body[i];
        if (insn::IsCall(in)) {
            if (!in.relative) return std::nullopt;
            const auto beside = [](const auto& x, const auto& y) { return x && y && *y == *x + 4; };
            if (beside(number[kR9], fifth)) return Handed{in.target, true, *number[kR9]};
            if (beside(number[kRdx], number[kR8])) return Handed{in.target, false, *number[kRdx]};
            return std::nullopt;
        }
        const bool plain = in.map == 0 && !in.rex_w && !in.opsize16 && in.HasMemory() && in.index == Insn::kNone;
        if (plain && in.opcode == 0x89 && in.base == kRsp && in.disp == 0x20) fifth = number[in.reg];
        const bool reads = plain && in.opcode == 0x8B && in.base == held && in.disp > 0;
        for (int r = 0; r < 16; ++r)
            if (insn::Clobbers(in, r)) number[r].reset();
        if (insn::Clobbers(in, held)) return std::nullopt;
        if (reads) number[in.reg] = in.disp;
    }
    return std::nullopt;
}

void ReadPointer(const Analysis& an, const std::set<std::uint32_t>& globals, MovieViews& out) {
    std::set<std::uint32_t> tells, rays;
    std::set<std::pair<std::uint32_t, std::int64_t>> pointers;
    for (const std::uint32_t global : globals)
        for (const auto& ref : an.RipTo(global)) {
            const std::uint32_t fn = an.PrimaryOf(ref.site);
            if (!fn) continue;
            const Insns& body = an.Function(fn);
            for (std::size_t i = 0; i < body.size(); ++i)
                if (insn::IsMovRegFromMem(body[i], body[i].reg) && body[i].IsRipRelative() && body[i].RipTarget() == global)
                    if (const auto handed = HandedOn(body, i)) {
                        (handed->tells ? tells : rays).insert(handed->to);
                        if (!handed->tells) pointers.insert({global, handed->at});
                    }
        }
    if (tells.size() == 1) out.tells = *tells.begin();
    if (rays.size() == 1 && pointers.size() == 1) out.ray = *rays.begin(), std::tie(out.pointer, out.pointerAt) = *pointers.begin();
}

// The pointer the game keeps its menus' cursor in: CursorMenu reads it, and what centres the cursor writes four floats in a
// row into what it points at.
void ReadCursor(const Image& img, const Analysis& an, MovieViews& out) {
    std::uint32_t vtable = 0;
    std::string why;
    Fail ignored(why);
    if (!FindVtable(img, MangledClass("CursorMenu"), vtable, ignored)) return;
    std::set<std::uint32_t> globals;
    for (const std::uint32_t fn : Virtuals(img, vtable))
        for (const Insn& in : an.Body(fn))
            if (in.map == 0 && in.opcode == 0x8B && in.rex_w && in.IsRipRelative()) globals.insert(in.RipTarget());
    std::set<std::pair<std::uint32_t, std::uint64_t>> found;
    for (const std::uint32_t global : globals)
        for (const auto& ref : an.RipTo(global)) {
            const std::uint32_t fn = an.PrimaryOf(ref.site);
            if (!fn) continue;
            const Insns& body = an.Function(fn);
            for (std::size_t i = 0; i + 4 < body.size(); ++i) {
                if (!insn::IsMovRegFromMem(body[i], body[i].reg) || !body[i].IsRipRelative() || body[i].RipTarget() != global) continue;
                bool all = true;
                for (int k = 0; k < 4; ++k) all = all && IsFloatStore(body[i + 1 + k]) && body[i + 1 + k].IsMem(body[i].reg) && body[i + 1 + k].disp == body[i + 1].disp + 4 * k;
                if (all && body[i + 1].disp > 8) found.insert({global, static_cast<std::uint64_t>(body[i + 1].disp - 8)});
            }
        }
    if (found.size() == 1) std::tie(out.cursor, out.cursorAt) = *found.begin();
    if (found.empty()) ReadPointer(an, globals, out);
}

}  // namespace

bool FindMovieViews(const Image& img, const Analysis& an, MovieViews& out, Fail& fail) {
    MovieViews v;
    // mov [rdx + 0x30], eax; ret
    constexpr std::uint8_t kLast[] = {0x89, 0x42, 0x30, 0xC3};
    std::set<std::pair<std::uint32_t, std::uint32_t>> found;  // the function and its place in a vtable
    for (const std::uint32_t last : img.Find(img.Text(), kLast, sizeof kLast))
        for (std::uint32_t at = last & ~15u; at + 0x40 > last && img.Text().Contains(at); at -= 16) {
            if (!CopiesViewport(an.Body(at))) continue;
            const std::uint64_t pointer = img.PointerBase() + at;
            for (const std::uint32_t entry : img.Find(img.Rdata(), &pointer, sizeof pointer)) found.insert({at, entry});
        }
    if (found.size() != 1) return fail("movies: expected one virtual that copies a movie's viewport out, found %zu", found.size());
    const std::uint32_t entry = found.begin()->second;
    v.get = found.begin()->first;

    std::uint32_t menuTable = 0;
    if (!FindVtable(img, MangledClass("IMenu"), menuTable, fail)) return false;
    std::set<int> slots;
    std::set<std::size_t> shows;
    const std::vector<std::uint32_t> menus = Virtuals(img, menuTable);
    for (std::size_t i = 0; i < menus.size(); ++i)
        if (const int slot = OnlyMovieSlot(an.Body(menus[i])); slot >= 0) slots.insert(slot), shows.insert(i);
    if (slots.size() != 1) return fail("movies: expected one virtual of a movie's that IMenu calls by itself, found %zu", slots.size());

    // Only the first entry of a vtable is ever referred to.
    std::uint32_t table = entry;
    while (an.RipTo(table).empty()) {
        table -= 8;
        if (!img.Rdata().Contains(table, 8) || entry - table > 0x400) return fail("movies: where the vtable around RVA 0x%X begins was not found", entry);
    }
    const std::vector<std::uint32_t> virtuals = Virtuals(img, table);
    const std::size_t set = (entry - table) / 8 - 1, shown = static_cast<std::size_t>(*slots.begin());
    if (table == entry || shown >= virtuals.size()) return fail("movies: the vtable at RVA 0x%X has %zu entries, too few", table, virtuals.size());
    v.set = virtuals[set], v.shown = virtuals[shown];
    ReadCursor(img, an, v);
    std::string why;
    Fail ignored(why);
    if (std::uint32_t shade = 0; shows.size() == 1 && FindVtable(img, MangledClass("VignetteMenu"), shade, ignored))
        if (const std::vector<std::uint32_t> own = Virtuals(img, shade); *shows.begin() < own.size()) v.shade = shade, v.shadeShown = own[*shows.begin()];
    out = v;
    return true;
}

bool FindMenuCameras(const Image& img, const Analysis& an, std::uint32_t ray, MenuCameras& out, Fail& fail) {
    MenuCameras c;
    std::array<std::set<std::uint32_t>, 2> having;
    for (std::size_t i = 0; i < kMenuCameras.size(); ++i) {
        std::set<std::uint64_t> places;
        for (const std::uint32_t text : Strings(img, kMenuCameras[i]))
            for (const auto& ref : an.RipTo(text)) {
                const std::uint32_t fn = an.PrimaryOf(ref.site);
                if (!fn) continue;
                // mov r, [menu + place]; lea rdx, [rip + name]
                const Insns& body = an.Function(fn);
                for (std::size_t k = 1; k < body.size(); ++k)
                    if (const Insn& load = body[k - 1]; insn::IsLea(body[k], kRdx) && body[k].IsRipRelative() && body[k].RipTarget() == text &&
                                                        insn::IsMovRegFromMem(load, load.reg) && load.rex_w && load.index == Insn::kNone && load.base >= 0 && load.disp > 0)
                        places.insert(static_cast<std::uint64_t>(load.disp));
            }
        if (places.size() != 1) return fail("menu cameras: expected one place where \"%s\" is kept, found %zu", kMenuCameras[i], places.size());
        c.at[i] = *places.begin();
        // Whoever has to pick one of the two has both places as numbers.
        const auto number = static_cast<std::uint32_t>(c.at[i]);
        for (const std::uint32_t site : img.Find(img.Text(), &number, sizeof number))
            if (const std::uint32_t fn = an.PrimaryOf(site); fn && !having[i].count(fn))
                for (const Insn& in : an.Function(fn))
                    if (in.map == 0 && in.opcode >= 0xB8 && in.opcode <= 0xBF && !in.rex_w && in.has_imm && static_cast<std::uint32_t>(in.imm) == number) having[i].insert(fn);
    }
    // One function draws each menu with the two, one after the other.
    std::map<std::uint32_t, std::set<std::uint32_t>> by;
    for (const std::uint32_t fn : having[0]) {
        if (!having[1].count(fn) || std::ranges::any_of(an.Function(fn), [&](const Insn& in) { return insn::IsCall(in) && in.relative && in.target == ray; })) continue;
        for (const auto& ref : an.RelTo(fn))
            if (const std::uint32_t caller = an.PrimaryOf(ref.site)) by[caller].insert(fn);
    }
    std::erase_if(by, [](const auto& calls) { return calls.second.size() != 2; });
    if (by.size() != 1) return fail("menu cameras: expected one function that calls the two that draw with them, found %zu", by.size());
    std::copy(by.begin()->second.begin(), by.begin()->second.end(), c.draws.begin());
    // Both hand the place of its name on as the second of what they call with: lea rdx, [menu + name]
    std::set<std::int64_t> names;
    for (const std::uint32_t fn : c.draws)
        for (const Insn& in : an.Function(fn))
            if (insn::IsLea(in, kRdx) && !in.IsRipRelative() && in.index == Insn::kNone && in.base >= 0 && in.base != kRsp && in.base != kRbp && in.disp > 0) names.insert(in.disp);
    if (names.size() != 1) return fail("menu cameras: expected one place where what draws with them keeps its name, found %zu", names.size());
    c.name = static_cast<std::uint64_t>(*names.begin());
    out = c;
    return true;
}

namespace {

// A Flash path as the game writes one: names joined by dots, two at least.
bool IsMoviePath(const Image& img, std::uint32_t at) {
    if (!img.Rdata().Contains(at, 1) || (at > img.Rdata().rva && img.U8(at - 1) != 0)) return false;
    bool dot = false, start = true;
    for (std::uint32_t p = at; img.Rdata().Contains(p, 1); ++p) {
        const std::uint8_t c = img.U8(p);
        if (c == 0) return dot && !start;
        const bool word = std::isalnum(c) || c == '_';
        if (c == '.') {
            if (start) return false;
            dot = start = true;
        } else if (!word || (start && std::isdigit(c) && !dot)) {
            return false;
        } else {
            start = false;
        }
    }
    return false;
}

// What a caller reads back of the GFx::Value it handed GetVariable at
// [base + disp], in the instructions after the call at body[k] and before
// anything else is called, past a jump only to where a branch in them goes:
// a test or compare of a field against a constant, or a dword load of one
// masked by the next instruction's and (its type), and a movsd load (its
// number). Each as an offset into the value.
void ReadBack(const Insns& body, std::size_t k, int base, std::int64_t disp, std::set<std::int64_t>& types,
              std::set<std::int64_t>& numbers) {
    constexpr std::int64_t kValueSpan = 0x40;
    std::set<std::uint32_t> branched;
    for (std::size_t j = k + 1; j < body.size() && j <= k + 10 && !insn::IsCall(body[j]) && !IsIndirectCall(body[j]); ++j) {
        const Insn& in = body[j];
        const bool jcc = in.relative && ((in.map == 0 && in.opcode >= 0x70 && in.opcode <= 0x7F) ||
                                         (in.map == 1 && in.opcode2 >= 0x80 && in.opcode2 <= 0x8F));
        if (jcc) branched.insert(in.target);
        if (EndsBlock(in)) {
            if (j + 1 >= body.size() || !branched.count(body[j + 1].rva)) break;
            continue;
        }
        if (!in.HasMemory() || in.base != base || in.index != Insn::kNone) continue;
        const std::int64_t off = in.disp - disp;
        if (off < 0 || off >= kValueSpan) continue;
        const bool tests = in.map == 0 && in.has_imm && !in.rex_w &&
                           (((in.opcode == 0xF6 || in.opcode == 0xF7) && (in.reg & 7) == 0) ||
                            ((in.opcode == 0x80 || in.opcode == 0x81 || in.opcode == 0x83) && (in.reg & 7) == 7));
        bool masked = false;
        if (in.map == 0 && in.opcode == 0x8B && !in.rex_w && j + 1 < body.size()) {
            const Insn& m = body[j + 1];
            masked = m.map == 0 && m.has_imm &&
                     ((in.reg == kRax && (m.opcode == 0x24 || m.opcode == 0x25)) ||
                      ((m.opcode == 0x80 || m.opcode == 0x81 || m.opcode == 0x83) && m.has_modrm && m.mod == 3 && (m.reg & 7) == 4 &&
                       m.rm == in.reg));
        }
        if (tests || masked) types.insert(off);
        if (in.map == 1 && in.opcode2 == 0x10 && in.rep == 0xF2) numbers.insert(off);
    }
}

// The calls a caller makes on the GetVariable value at [base + disp], from the
// call at body[k] on, that run only when the value's type at `typeAt` has its
// managed bit: `test byte [type], 0x40` or a dword load of the type shifted
// right six and tested against 1, then a je past it, then a direct call
// within a few instructions handed a lea of the value in rdx and loads of two
// of its fields in rcx and r8.
void Releases(const Insns& body, std::size_t k, int base, std::int64_t disp, std::int64_t typeAt, std::set<ValueRelease>& out) {
    const auto field = [&](const Insn& in) {
        return in.HasMemory() && in.base == base && in.index == Insn::kNone ? std::optional<std::int64_t>(in.disp - disp) : std::nullopt;
    };
    for (std::size_t j = k + 1; j + 1 < body.size(); ++j) {
        const Insn& in = body[j];
        std::size_t jcc = 0;
        if (in.map == 0 && in.opcode == 0xF6 && (in.reg & 7) == 0 && in.has_imm && in.imm == 0x40 && field(in) == typeAt) {
            jcc = j + 1;
        } else if (in.map == 0 && in.opcode == 0x8B && !in.rex_w && field(in) == typeAt && j + 2 < body.size()) {
            const Insn& shr = body[j + 1];
            const Insn& test = body[j + 2];
            const bool shifts = shr.map == 0 && shr.opcode == 0xC1 && shr.has_modrm && shr.mod == 3 && (shr.reg & 7) == 5 &&
                                shr.rm == in.reg && shr.imm == 6;
            const bool tests = test.map == 0 && test.has_imm && test.imm == 1 &&
                               ((test.opcode == 0xA8 && in.reg == kRax) ||
                                (test.opcode == 0xF6 && test.has_modrm && test.mod == 3 && (test.reg & 7) == 0 && test.rm == in.reg));
            if (shifts && tests) jcc = j + 3;
        }
        if (!jcc || jcc >= body.size()) continue;
        const Insn& branch = body[jcc];
        // je past the call when the bit is clear, so the call runs only for a managed value.
        if (!(branch.relative && ((branch.map == 0 && branch.opcode == 0x74) || (branch.map == 1 && branch.opcode2 == 0x84))))
            continue;
        std::optional<std::int64_t> rcx, r8;
        bool value = false;
        for (std::size_t c = jcc + 1; c < body.size() && c <= jcc + 6; ++c) {
            const Insn& a = body[c];
            if (insn::IsCall(a)) {
                if (value && rcx && r8 && a.opcode == 0xE8) out.insert({a.target, *rcx, *r8});
                break;
            }
            if (IsIndirectCall(a) || EndsBlock(a)) break;
            if (insn::Clobbers(a, kRcx)) rcx = insn::IsMovRegFromMem(a, kRcx) ? field(a) : std::nullopt;
            if (insn::Clobbers(a, kR8)) r8 = insn::IsMovRegFromMem(a, kR8) ? field(a) : std::nullopt;
            if (insn::Clobbers(a, kRdx)) value = insn::IsLea(a, kRdx) && field(a) == 0;
        }
    }
}

// A type dword and an 8-byte number after it, with a 16-byte payload ending
// inside the 0x40 bytes ReadBack looks at.
bool FitsValue(std::int64_t type, std::int64_t number) { return type % 4 == 0 && number % 8 == 0 && number >= type + 4 && number <= 0x30; }

std::string Offsets(const std::set<std::int64_t>& offsets) {
    std::string list;
    for (const std::int64_t o : offsets) list += (list.empty() ? "" : ", ") + Hex(static_cast<std::uint64_t>(o));
    return list;
}

}  // namespace

bool FindMovieVariables(const Image& img, const Analysis& an, std::uint64_t movieAt, MovieVariables& out, Fail& fail) {
    // What each argument register was last set to since the call before, and
    // which registers hold a movie view (loaded from a menu's movie member)
    // or its vtable.
    enum Arg : std::uint8_t { kUnset, kPath, kAddress, kConstant, kOther };
    enum Held : std::uint8_t { kNothing, kView, kViewVtable };
    std::set<std::int64_t> sets, gets;
    std::set<std::uint32_t> walked;
    std::vector<std::uint32_t> fns;
    const cameraunlock::memory::pe::Section& rdata = img.Rdata();
    for (std::uint32_t at = rdata.rva; at < rdata.rva + rdata.size; ++at) {
        if (!IsMoviePath(img, at)) continue;
        for (const cameraunlock::memory::x64::Ref& r : an.RipTo(at))
            if (const std::uint32_t fn = an.PrimaryOf(r.site); fn && walked.insert(fn).second) fns.push_back(fn);
    }
    for (const std::uint32_t fn : fns) {
        std::array<Arg, 16> arg{};
        std::array<Held, 16> held{};
        bool fifth = false;
        for (const Insn& in : an.Function(fn)) {
            if (insn::IsCall(in) || IsIndirectCall(in)) {
                if (IsIndirectCall(in) && in.HasMemory() && in.base >= 0 && in.base < 16 && in.index == Insn::kNone &&
                    held[in.base] == kViewVtable && held[kRcx] == kView && in.disp >= 0 && in.disp % 8 == 0) {
                    if (arg[kRdx] == kAddress && arg[kR8] == kPath && arg[kR9] == kUnset) gets.insert(in.disp / 8);
                    if (arg[kRdx] == kPath && arg[kR8] == kAddress && arg[kR9] == kConstant && !fifth) sets.insert(in.disp / 8);
                }
                arg.fill(kUnset);
                fifth = false;
                for (int reg = 0; reg < 16; ++reg)
                    if (insn::Clobbers(in, reg)) held[reg] = kNothing;
                continue;
            }
            if (EndsBlock(in)) {
                arg.fill(kOther);
                held.fill(kNothing);
                continue;
            }
            // Any use of the fifth argument's slot but its address counts:
            // MSVC zeroes it with `and qword [rsp+20h], 0`, which also reads it.
            if (in.IsMem(kRsp) && in.disp == 0x20 && in.opcode != 0x8D) fifth = true;
            Arg kind = kOther;
            if (in.opcode == 0x8D && in.HasMemory()) {
                kind = in.IsRipRelative() && IsMoviePath(img, in.RipTarget()) ? kPath : kAddress;
            } else if (in.map == 0 && ((in.opcode >= 0xB8 && in.opcode <= 0xBF) || (in.opcode == 0xC7 && in.has_modrm && in.mod == 3))) {
                // The set type: SV_Normal, SV_Sticky or SV_Permanent.
                kind = in.imm >= 0 && in.imm <= 2 ? kConstant : kOther;
            } else if (in.map == 0 && (in.opcode == 0x31 || in.opcode == 0x33) && in.has_modrm && in.mod == 3 && in.reg == in.rm) {
                kind = kConstant;
            }
            Held result = kNothing;
            int dst = Insn::kNone;
            if (insn::IsMovRegFromMem(in, in.reg) && !in.IsRipRelative() && in.index == Insn::kNone && in.base >= 0 && in.base < 16) {
                dst = in.reg;
                if (in.base != kRsp && static_cast<std::uint64_t>(in.disp) == movieAt) result = kView;
                else if (in.disp == 0 && held[in.base] == kView) result = kViewVtable;
            } else if (const int to = insn::RegRegDst(in); to != Insn::kNone && in.rex_w) {
                dst = to;
                result = held[in.opcode == 0x8B ? in.rm : in.reg];
            }
            for (int reg = 0; reg < 16; ++reg)
                if (insn::Clobbers(in, reg)) {
                    arg[reg] = kind;
                    held[reg] = kNothing;
                }
            if (dst != Insn::kNone) held[dst] = result;
        }
    }
    if (sets.size() != 1 || gets.size() != 1)
        return fail("movie variables: expected one SetVariable and one GetVariable slot called on a movie view at +0x%llX with a "
                    "literal path, found %zu (%s) and %zu (%s)",
                    static_cast<unsigned long long>(movieAt), sets.size(), List(sets).c_str(), gets.size(), List(gets).c_str());
    // Where the game keeps a value's type and number: what it reads back of a
    // value after any call through GetVariable's slot with a literal path in
    // r8 and a stack value in rdx, and what it writes into a value before any
    // call through SetVariable's with a literal path in rdx and a stack value
    // in r8 (a dword constant that can be a type, below the managed bit 0x40,
    // and a movsd, the number). The view is not checked here, as the game
    // calls these on views it holds elsewhere too; the slot, the literal path
    // and a stack value are.
    const auto stackLea = [&](const Insn* in) { return in && in->index == Insn::kNone && (in->base == kRsp || in->base == kRbp); };
    const auto pathLea = [&](const Insn* in) { return in && in->IsRipRelative() && IsMoviePath(img, in->RipTarget()); };
    std::set<std::int64_t> types, numbers;
    for (const std::uint32_t fn : fns) {
        const Insns& body = an.Function(fn);
        const Insn* r8 = nullptr;
        const Insn* rdx = nullptr;
        std::vector<const Insn*> stores;
        for (std::size_t k = 0; k < body.size(); ++k) {
            const Insn& in = body[k];
            if (insn::IsCall(in) || IsIndirectCall(in)) {
                if (IsIndirectCall(in) && in.HasMemory() && in.index == Insn::kNone) {
                    if (in.disp == *gets.begin() * 8 && pathLea(r8) && stackLea(rdx)) ReadBack(body, k, rdx->base, rdx->disp, types, numbers);
                    if (in.disp == *sets.begin() * 8 && pathLea(rdx) && stackLea(r8)) {
                        for (const Insn* w : stores) {
                            const std::int64_t off = w->disp - r8->disp;
                            if (w->base != r8->base || off < 0 || off >= 0x40) continue;
                            if (w->map == 0 && w->opcode == 0xC7 && !w->rex_w && !w->opsize16 && w->imm > 0 && w->imm < 0x40)
                                types.insert(off);
                            if (w->map == 1 && w->opcode2 == 0x11 && w->rep == 0xF2) numbers.insert(off);
                        }
                    }
                }
                r8 = rdx = nullptr;
                stores.clear();
                continue;
            }
            if (EndsBlock(in)) {
                r8 = rdx = nullptr;
                stores.clear();
            }
            if (insn::Clobbers(in, kR8)) r8 = insn::IsLea(in, kR8) ? &in : nullptr;
            if (insn::Clobbers(in, kRdx)) rdx = insn::IsLea(in, kRdx) ? &in : nullptr;
            if (in.HasMemory() && in.index == Insn::kNone && (in.base == kRsp || in.base == kRbp) && in.opcode != 0x8D &&
                !ReadsMemory(in))
                stores.push_back(&in);
        }
    }
    if (types.size() != 1 || numbers.size() != 1)
        return fail("movie variables: expected the GetVariable and SetVariable calls to read and write one type and one number in the "
                    "value, found types at %zu offsets (%s) and numbers at %zu (%s)",
                    types.size(), Offsets(types).c_str(), numbers.size(), Offsets(numbers).c_str());
    if (!FitsValue(*types.begin(), *numbers.begin()))
        return fail("movie variables: a value with its type at +%s and its number at +%s is not a GFx::Value's layout",
                    Hex(static_cast<std::uint64_t>(*types.begin())).c_str(), Hex(static_cast<std::uint64_t>(*numbers.begin())).c_str());
    out.setSlot = static_cast<int>(*sets.begin());
    out.getSlot = static_cast<int>(*gets.begin());
    out.typeAt = *types.begin();
    out.numberAt = *numbers.begin();
    // How the game lets go of a managed value GetVariable filled: the call
    // its callers make once the value's type has its managed bit (0x40) set,
    // tested as a byte or shifted down six and tested, handed the value's
    // interface in rcx, the value in rdx and its object in r8.
    std::set<ValueRelease> releases;
    for (const std::uint32_t fn : fns) {
        const Insns& body = an.Function(fn);
        const Insn* r8 = nullptr;
        const Insn* rdx = nullptr;
        for (std::size_t k = 0; k < body.size(); ++k) {
            const Insn& in = body[k];
            if (insn::IsCall(in) || IsIndirectCall(in)) {
                if (IsIndirectCall(in) && in.HasMemory() && in.index == Insn::kNone && in.disp == *gets.begin() * 8 && pathLea(r8) &&
                    stackLea(rdx))
                    Releases(body, k, rdx->base, rdx->disp, out.typeAt, releases);
                r8 = rdx = nullptr;
                continue;
            }
            if (EndsBlock(in)) r8 = rdx = nullptr;
            if (insn::Clobbers(in, kR8)) r8 = insn::IsLea(in, kR8) ? &in : nullptr;
            if (insn::Clobbers(in, kRdx)) rdx = insn::IsLea(in, kRdx) ? &in : nullptr;
        }
    }
    if (releases.size() != 1) {
        std::string list;
        for (const ValueRelease& r : releases)
            list += (list.empty() ? "" : "; ") + Hex(r.fn) + " (interface +" + Hex(static_cast<std::uint64_t>(r.interfaceAt)) +
                    ", object +" + Hex(static_cast<std::uint64_t>(r.objectAt)) + ")";
        return fail("movie variables: expected the GetVariable callers to let go of a managed value through one call, found %zu (%s)",
                    releases.size(), list.c_str());
    }
    out.release = *releases.begin();
    return true;
}

bool FindValueRelease(const Image& img, const Analysis& an, const std::string& cls, int getSlot, std::uint32_t& out, Fail& fail) {
    std::uint32_t vtable = 0;
    if (!FindVtable(img, MangledClass(cls), vtable, fail)) return false;
    const std::uint32_t entry = vtable + static_cast<std::uint32_t>(getSlot) * 8;
    if (!img.Rdata().Contains(entry, 8)) return fail("value release: %s's slot %d lies outside its vtable's section", cls.c_str(), getSlot);
    const std::uint64_t at = static_cast<std::uint64_t>(img.U32(entry)) | static_cast<std::uint64_t>(img.U32(entry + 4)) << 32;
    if (at < img.PointerBase() || !img.Text().Contains(at - img.PointerBase()))
        return fail("value release: %s's slot %d is not code", cls.c_str(), getSlot);
    const std::uint32_t get = static_cast<std::uint32_t>(at - img.PointerBase());
    // GetVariable(root, value, path): the value arrives in rdx and is handed
    // in rcx to the release, before anything else is called.
    std::array<bool, 16> holdsValue{};
    holdsValue[kRdx] = true;
    for (const Insn& in : an.Body(get)) {
        if (insn::IsCall(in)) {
            if (!holdsValue[kRcx]) return fail("value release: %s's GetVariable first calls 0x%X with something other than its value", cls.c_str(), in.target);
            out = in.target;
            return true;
        }
        if (IsIndirectCall(in) || EndsBlock(in)) break;
        int dst = Insn::kNone;
        bool held = false;
        if (const int to = insn::RegRegDst(in); to != Insn::kNone && in.rex_w) {
            dst = to;
            held = holdsValue[in.opcode == 0x8B ? in.rm : in.reg];
        }
        for (int reg = 0; reg < 16; ++reg)
            if (insn::Clobbers(in, reg)) holdsValue[reg] = false;
        if (dst != Insn::kNone) holdsValue[dst] = held;
    }
    return fail("value release: %s's GetVariable calls nothing before its first jump", cls.c_str());
}

bool FindVisibleRect(const Image& img, const Analysis& an, const std::string& cls, int& slot, Fail& fail) {
    std::uint32_t vtable = 0;
    if (!FindVtable(img, MangledClass(cls), vtable, fail)) return false;
    const std::vector<std::uint32_t> virtuals = Virtuals(img, vtable);
    // movups/movaps xmm, [rcx + d]: sixteen bytes of the movie, no scalar form.
    const auto wide = [](const Insn& in, std::uint8_t load, std::uint8_t aligned) {
        return in.map == 1 && (in.opcode2 == load || in.opcode2 == aligned) && in.rep == 0 && in.has_modrm;
    };
    std::set<int> found;
    for (std::size_t s = 0; s < virtuals.size(); ++s) {
        const Insns& body = an.Body(virtuals[s]);
        if (body.empty() || body.size() > 8) continue;
        int loaded = Insn::kNone;
        bool stored = false, returned = false, other = false;
        for (std::size_t k = 0; k < body.size(); ++k) {
            const Insn& in = body[k];
            if (k + 1 == body.size()) {
                other = other || !insn::IsRet(in);
            } else if (wide(in, 0x10, 0x28) && in.IsMem(kRcx) && loaded == Insn::kNone) {
                loaded = in.reg;
            } else if (wide(in, 0x11, 0x29) && in.IsMem(kRdx) && in.disp == 0 && in.reg == loaded && !stored) {
                stored = true;
            } else if (insn::IsMovRegReg(in, kRax, kRdx)) {
                returned = true;
            } else {
                // Only the loaded value may change on the way, by a register
                // or a constant (Scaleform scales twips to pixels).
                const bool scales = in.map == 1 && in.has_modrm && in.reg == loaded && !stored &&
                                    (in.mod == 3 || (in.IsRipRelative() && ReadsMemory(in)));
                other = other || !scales;
            }
        }
        if (loaded != Insn::kNone && stored && returned && !other) found.insert(static_cast<int>(s));
    }
    if (found.size() != 1)
        return fail("visible rect: expected one %s virtual copying sixteen bytes of the movie into the rect in rdx and handing it "
                    "back, found %zu (%s)",
                    cls.c_str(), found.size(), List(found).c_str());
    slot = *found.begin();
    return true;
}

bool FindRootVariables(const Image& img, const Analysis& an, const std::string& cls, RootVariables& out, Fail& fail) {
    std::uint32_t vtable = 0;
    if (!FindVtable(img, MangledClass(cls), vtable, fail)) return false;
    const std::vector<std::uint32_t> virtuals = Virtuals(img, vtable);

    // mov rcx, [rcx + root] ; mov rax, [rcx] ; jmp [rax + slot]
    const auto handsOn = [&](std::uint32_t fn, int& slotOut) {
        const Insns leaf = an.Leaf(fn, 3);
        if (leaf.size() < 3) return false;
        const Insn& root = leaf[0];
        const Insn& vt = leaf[1];
        const Insn& jmp = leaf[2];
        if (!insn::IsMovRegFromMem(root, kRcx) || !root.IsMem(kRcx) || root.disp <= 0) return false;
        if (!insn::IsMovRegFromMem(vt, kRax) || !vt.IsMem(kRcx) || vt.disp != 0) return false;
        if (jmp.map != 0 || jmp.opcode != 0xFF || !jmp.has_modrm || (jmp.reg & 7) != 4 || !jmp.IsMem(kRax) || jmp.disp < 0 ||
            jmp.disp % 8 != 0)
            return false;
        slotOut = static_cast<int>(jmp.disp / 8);
        return true;
    };
    std::set<int> gets;
    std::set<std::int64_t> types, numbers;
    std::set<std::uint32_t> walked;
    const cameraunlock::memory::pe::Section& rdata = img.Rdata();
    for (std::uint32_t at = rdata.rva; at < rdata.rva + rdata.size; ++at) {
        if (!IsMoviePath(img, at)) continue;
        for (const cameraunlock::memory::x64::Ref& r : an.RipTo(at)) {
            const std::uint32_t fn = an.PrimaryOf(r.site);
            if (!fn || !walked.insert(fn).second) continue;
            const Insns& body = an.Function(fn);
            for (const auto& [k, site] : Calls(body)) {
                if (!insn::IsCall(body[k])) continue;
                const Insn* path = site.writer[kR8];
                const Insn* value = site.writer[kRdx];
                if (!path || !insn::IsLea(*path, kR8) || !path->IsRipRelative() || !IsMoviePath(img, path->RipTarget())) continue;
                if (!value || !insn::IsLea(*value, kRdx) || value->index != Insn::kNone || (value->base != kRsp && value->base != kRbp)) continue;
                int slot = -1;
                if (!handsOn(body[k].target, slot)) continue;
                gets.insert(slot);
                ReadBack(body, k, value->base, value->disp, types, numbers);
            }
        }
    }
    if (gets.size() != 1)
        return fail("root variables: expected one root slot that the function the game calls with a literal path in r8 and a stack "
                    "value in rdx hands on to, found %zu (%s)",
                    gets.size(), List(gets).c_str());
    if (types.size() != 1 || numbers.size() != 1)
        return fail("root variables: expected the game's GetVariable calls to read one type and one number back out of the value, "
                    "found types at %zu offsets (%s) and numbers at %zu (%s)",
                    types.size(), Offsets(types).c_str(), numbers.size(), Offsets(numbers).c_str());
    if (!FitsValue(*types.begin(), *numbers.begin()))
        return fail("root variables: a value with its type at +%s and its number at +%s is not a GFx::Value's layout",
                    Hex(static_cast<std::uint64_t>(*types.begin())).c_str(), Hex(static_cast<std::uint64_t>(*numbers.begin())).c_str());
    const int get = *gets.begin();
    if (static_cast<std::size_t>(get) >= virtuals.size())
        return fail("root variables: GetVariable's slot %d lies past %s's %zu virtuals", get, cls.c_str(), virtuals.size());

    std::set<int> sets;
    for (std::size_t s = 0; s < virtuals.size(); ++s) {
        if (static_cast<int>(s) == get) continue;
        // Before it calls anything: the split is SetVariable's own, on the path it is handed.
        for (const Insn& in : an.Body(virtuals[s])) {
            if (insn::IsCall(in) || IsIndirectCall(in)) break;
            if (in.map == 0 && in.opcode == 0x80 && in.has_modrm && in.HasMemory() && (in.reg & 7) == 7 && in.base != Insn::kRip &&
                in.has_imm && in.imm == '.') {
                sets.insert(static_cast<int>(s));
                break;
            }
        }
    }
    if (sets.size() != 1)
        return fail("root variables: expected one %s virtual besides GetVariable (slot %d) splitting its path at a dot before it calls "
                    "anything, found %zu (%s)",
                    cls.c_str(), get, sets.size(), List(sets).c_str());
    out.getSlot = get;
    out.setSlot = *sets.begin();
    out.typeAt = *types.begin();
    out.numberAt = *numbers.begin();
    return true;
}

}  // namespace uht::creation::code
