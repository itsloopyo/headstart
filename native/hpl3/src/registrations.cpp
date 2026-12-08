// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "registrations.h"

#include <algorithm>
#include <cctype>
#include <cstring>
#include <optional>
#include <set>
#include <unordered_map>

#include "code_reading.h"
#include "script_api.h"

namespace uht::hpl3 {
namespace {

using code::Bytes;
using code::Displacement;
using code::EachRipReference;
using code::Insn;
using code::Rel32Target;
using code::kRbp;
using code::kRcx;
using code::kRdx;
using code::kRsp;
using code::RegField;
using code::RipTarget;
using code::RmField;

// Every string in the constant data that reads as a declaration, by address.
std::unordered_map<std::uintptr_t, std::string> Declarations(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module) {
    std::unordered_map<std::uintptr_t, std::string> out;
    for (const cameraunlock::memory::Range& r : module.readonly) {
        const std::vector<std::uint8_t> b = Bytes(mem, r);
        std::size_t i = 0;
        while (i < b.size()) {
            if (b[i] == 0) {
                ++i;
                continue;
            }
            const std::size_t start = i;
            while (i < b.size() && b[i] != 0) ++i;
            if (i == b.size() || (start > 0 && b[start - 1] != 0)) continue;
            const std::size_t len = i - start;
            if (len < 4 || len > 400) continue;
            std::string s(reinterpret_cast<const char*>(b.data() + start), len);
            if (LooksLikeDeclaration(s)) out.emplace(r.begin + start, std::move(s));
        }
    }
    return out;
}

std::vector<Insn> Decode(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::Range& part) {
    std::vector<Insn> out;
    std::vector<std::uint8_t> b = Bytes(mem, part);
    const std::size_t size = b.size();
    // hde64 may look up to 15 bytes past an instruction's start.
    b.resize(size + 16, 0xCC);
    for (std::size_t i = 0; i < size;) {
        Insn insn{part.begin + i, {}};
        const unsigned len = hde64_disasm(b.data() + i, &insn.h);
        if (!len || (insn.h.flags & F_ERROR)) {
            ++i;
            continue;
        }
        out.push_back(insn);
        i += len;
    }
    return out;
}

// `lea reg, [rbp + d]` or `lea reg, [rsp + d]`: the stack temporary a call is
// about to be handed.
std::optional<std::int64_t> StackSlotIn(const hde64s& h, int reg) {
    if (h.opcode != 0x8D || !h.rex_w || RegField(h) != reg) return std::nullopt;
    if (h.modrm_mod != 1 && h.modrm_mod != 2) return std::nullopt;
    int base;
    if (h.modrm_rm == 4) {
        if ((h.sib_index | (h.rex_x << 3)) != 4) return std::nullopt;
        base = h.sib_base | (h.rex_b << 3);
    } else {
        base = RmField(h);
    }
    if (base != kRsp && base != kRbp) return std::nullopt;
    return (static_cast<std::int64_t>(base) << 40) + Displacement(h);
}

// `mov reg, [base + d]` with a 64-bit destination: the register, base and
// displacement. RIP-relative and SIB forms are left out.
struct Load {
    int reg, base;
    std::int32_t disp;
};

std::optional<Load> LoadOf(const hde64s& h) {
    if (h.opcode != 0x8B || !h.rex_w || h.modrm_mod == 3 || h.modrm_rm == 4) return std::nullopt;
    if (h.modrm_mod == 0 && h.modrm_rm == 5) return std::nullopt;
    return Load{RegField(h), RmField(h), static_cast<std::int32_t>(Displacement(h))};
}

bool WritesRcx(const hde64s& h) {
    const bool reg3 = (h.flags & F_MODRM) && h.modrm_mod == 3;
    const int rm = RmField(h);
    switch (h.opcode) {
        case 0x8B:
        case 0x8D:
            return (h.flags & F_MODRM) && RegField(h) == kRcx;
        case 0x0F:  // movzx, movsx and cmov write a general register; the SSE moves do not
            return (h.opcode2 == 0xB6 || h.opcode2 == 0xB7 || h.opcode2 == 0xBE || h.opcode2 == 0xBF ||
                    (h.opcode2 >= 0x40 && h.opcode2 <= 0x4F)) &&
                   RegField(h) == kRcx;
        case 0x89:
        case 0x31:
        case 0x33:
            return (reg3 && rm == kRcx) || ((h.opcode == 0x33) && RegField(h) == kRcx);
        case 0xB9:
            return !h.rex_b;
        default:
            return false;
    }
}

struct Event {
    enum Kind { Decl, Func, Call } kind;
    std::uintptr_t at;
    std::uintptr_t target;      // Decl: the string; Func: the function
    std::optional<std::int64_t> slot;  // Call: the stack temporary rcx held
    bool copied = false;               // Decl: read by an inlined copy, not handed to a constructor
};

}  // namespace

bool LooksLikeDeclaration(const std::string& s) {
    for (const char c : s)
        if (c < 0x20 || c > 0x7e) return false;
    // ")" or ") const", which the engine also writes as ")const".
    std::size_t close = s.size();
    if (close >= 5 && s.compare(close - 5, 5, "const") == 0) {
        close -= 5;
        while (close > 0 && s[close - 1] == ' ') --close;
    }
    if (close == 0 || s[close - 1] != ')') return false;
    // A return type, then a name, right before the first bracket.
    std::size_t end = s.find('(');
    if (end == std::string::npos) return false;
    while (end > 0 && s[end - 1] == ' ') --end;
    std::size_t begin = end;
    while (begin > 0 && (std::isalnum(static_cast<unsigned char>(s[begin - 1])) || s[begin - 1] == '_')) --begin;
    return begin < end && begin > 0 && !std::isdigit(static_cast<unsigned char>(s[begin]));
}

RegistrationScan ScanRegistrations(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, const cameraunlock::memory::CodeMap& code) {
    RegistrationScan scan;
    const std::unordered_map<std::uintptr_t, std::string> decls = Declarations(mem, module);

    // The functions that read a declaration: a byte scan for a RIP-relative
    // operand that lands on one is enough to find them, and only they are decoded.
    std::set<std::uintptr_t> roots;
    for (const cameraunlock::memory::Range& r : module.code)
        EachRipReference(r, Bytes(mem, r), [&](std::uintptr_t site, std::uintptr_t target) {
            if (!decls.count(target)) return;
            if (const std::uintptr_t root = code.RootOf(site)) roots.insert(root);
        });

    for (const std::uintptr_t root : roots) {
        ++scan.functionsScanned;
        std::vector<cameraunlock::memory::Range> parts = code.Parts(root);
        std::sort(parts.begin(), parts.end(), [](const cameraunlock::memory::Range& a, const cameraunlock::memory::Range& b) { return a.begin < b.begin; });
        std::vector<Event> ev;
        std::optional<std::int64_t> rcxSlot;
        for (const cameraunlock::memory::Range& part : parts) {
            for (const Insn& i : Decode(mem, part)) {
                const hde64s& h = i.h;
                // A declaration is read where it starts: by `lea` into a string
                // constructor, or by the first load of an inlined copy of it.
                if (const auto t = RipTarget(i); t && decls.count(*t)) {
                    ev.push_back({Event::Decl, i.at, *t, {}, h.opcode != 0x8D});
                    if (h.opcode == 0x8D && RegField(h) == kRcx) rcxSlot.reset();
                    continue;
                }
                if (h.opcode == 0x8D && h.rex_w) {
                    if (const auto t = RipTarget(i)) {
                        if (module.InCode(*t)) ev.push_back({Event::Func, i.at, *t, {}});
                        if (RegField(h) == kRcx) rcxSlot.reset();
                        continue;
                    }
                    if (const auto slot = StackSlotIn(h, kRcx)) {
                        rcxSlot = slot;
                        continue;
                    }
                }
                if (h.opcode == 0xE8) {
                    ev.push_back({Event::Call, i.at, 0, rcxSlot});
                    rcxSlot.reset();
                    continue;
                }
                if (WritesRcx(h)) rcxSlot.reset();
            }
        }

        std::vector<std::size_t> declAt;
        for (std::size_t k = 0; k < ev.size(); ++k)
            if (ev[k].kind == Event::Decl) declAt.push_back(k);
        std::size_t prevEnd = 0;  // statements start after the previous one's last call
        bool havePrev = false;
        for (std::size_t n = 0; n < declAt.size(); ++n) {
            const std::size_t k = declAt[n];
            const std::size_t next = n + 1 < declAt.size() ? declAt[n + 1] : ev.size();
            Registration reg;
            reg.decl = decls.at(ev[k].target);
            reg.name = FunctionName(reg.decl);
            reg.site = ev[k].at;
            std::optional<std::int64_t> slot;
            for (std::size_t j = k + 1; j < next && !slot; ++j)
                if (ev[j].kind == Event::Call && ev[j].slot) slot = ev[j].slot;
            // A string handed to a constructor is last used by its destructor,
            // the last call that takes it. An inlined copy is freed inline, so
            // its last call is the registering one, the first that takes it;
            // later calls on the same slot allocate the next statement's string.
            const std::size_t from = havePrev ? prevEnd + 1 : 0;
            std::optional<std::size_t> end, beforeEnd;
            if (slot)
                for (std::size_t j = k + 1; j < next && !(end && ev[k].copied); ++j)
                    if (ev[j].kind == Event::Call && ev[j].slot == slot) beforeEnd = end, end = j;
            // Some functions load the function, make the string on the slot
            // (construct empty) and only then read the declaration into it. When
            // the next statement starts that way, the last call on the slot
            // before its declaration is its making, not this one's destructor.
            // The next statement starts that way when a function load comes
            // right before the call, and it is that statement's alone: no other
            // function is loaded since this one's previous call on the slot. A
            // destructor right before a declaration follows this statement's
            // own calls, not a function load, and is kept. The statement cut
            // back must still hold a function load of its own (hoisted above its
            // making); with none, the load before the destructor is this
            // statement's, loaded late for a registering call no event shows
            // (an indirect call), and the cut would leave it the previous one's.
            bool nextMadeFirst = n + 1 < declAt.size() && end && beforeEnd && *end + 1 == next &&
                                 ev[next - 2].kind == Event::Func;
            if (nextMadeFirst) {
                int loads = 0, kept = 0;
                for (std::size_t j = *beforeEnd + 1; j < *end; ++j) loads += ev[j].kind == Event::Func;
                for (std::size_t j = from; j <= *beforeEnd; ++j) kept += ev[j].kind == Event::Func;
                nextMadeFirst = loads == 1 && kept > 0;
            }
            if (nextMadeFirst && !ev[k].copied) end = beforeEnd;
            if (end) {
                // The function is loaded after the declaration, or, when the
                // compiler hoists it, last before it. Code addresses earlier in
                // the gap belong to the setup calls between statements.
                std::size_t after = 0, declsIn = 0;
                std::uintptr_t fnAfter = 0, fnBefore = 0;
                for (std::size_t j = from; j <= *end; ++j) {
                    if (ev[j].kind == Event::Decl) ++declsIn;
                    else if (ev[j].kind == Event::Func && j > k) ++after, fnAfter = ev[j].target;
                    else if (ev[j].kind == Event::Func) fnBefore = ev[j].target;
                }
                if (declsIn == 1) reg.function = after == 1 ? fnAfter : after == 0 ? fnBefore : 0;
                prevEnd = *end;
                havePrev = true;
            } else {
                prevEnd = k;
                havePrev = true;
            }
            scan.all.push_back(std::move(reg));
        }
    }
    return scan;
}

namespace {

// The writer called at `site`, the instruction that reads the name at `name`.
// The site builds the name into a stack string, then calls
// writer([[global] + offset], &string):
//   lea rdx, [name]; lea rcx, [slot]; call construct
//   mov r, [global]; mov rcx, [r]; mov rcx, [rcx + offset]; lea rdx, [slot]; call writer
// with the loads in either order around the lea.
std::optional<ListingWriter> WriterCalledAt(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, const cameraunlock::memory::CodeMap& code,
                                            std::uintptr_t site, std::uintptr_t name) {
    const cameraunlock::memory::Range part = code.PartAt(site);
    if (part.begin == part.end) return std::nullopt;
    const std::vector<Insn> insns = Decode(mem, part);
    std::size_t k = 0;
    while (k < insns.size() &&
           !(insns[k].h.opcode == 0x8D && RipTarget(insns[k]) == name && RegField(insns[k].h) == kRdx))
        ++k;
    if (k == insns.size()) return std::nullopt;
    constexpr std::size_t kWindow = 12;
    const auto isCall = [&](std::size_t n) {
        const hde64s& h = insns[n].h;
        return h.opcode == 0xE8 || (h.opcode == 0xFF && (h.flags & F_MODRM) && h.modrm_reg == 2);
    };
    std::optional<std::int64_t> slot;
    std::size_t j = k + 1;
    for (; j < insns.size() && j < k + kWindow && !isCall(j); ++j)
        if (const auto s = StackSlotIn(insns[j].h, kRcx)) slot = s;
    if (!slot || j >= insns.size() || insns[j].h.opcode != 0xE8) return std::nullopt;
    std::optional<std::uintptr_t> global;
    int globalReg = -1;
    bool root = false, arg = false;
    std::optional<std::int32_t> offset;
    const std::size_t from = ++j;
    for (; j < insns.size() && j < from + kWindow && !isCall(j); ++j) {
        const Insn& in = insns[j];
        if (in.h.opcode == 0x8B && in.h.rex_w && RipTarget(in) && module.InModule(*RipTarget(in))) {
            global = RipTarget(in);
            globalReg = RegField(in.h);
        } else if (const auto s = StackSlotIn(in.h, kRdx)) {
            arg = s == slot;
        } else if (const auto l = LoadOf(in.h); l && l->reg == kRcx) {
            if (l->base == globalReg && l->disp == 0 && !root) root = true;
            else if (l->base == kRcx && root && !offset) offset = l->disp;
        }
    }
    if (j >= insns.size() || insns[j].h.opcode != 0xE8 || !global || !root || !offset || !arg) return std::nullopt;
    const std::uintptr_t writer = Rel32Target(insns[j]);
    if (!module.InCode(writer)) return std::nullopt;
    return ListingWriter{*global, *offset, writer};
}

}  // namespace

std::optional<ListingWriter> FindListingWriter(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, const cameraunlock::memory::CodeMap& code) {
    static const wchar_t kName[] = L"hps_api.hps";
    std::vector<std::uintptr_t> names;
    for (const cameraunlock::memory::Range& r : module.readonly) {
        const std::vector<std::uint8_t> b = Bytes(mem, r);
        for (std::size_t i = 0; i + sizeof(kName) <= b.size(); i += 2)
            if (std::memcmp(&b[i], kName, sizeof(kName)) == 0) names.push_back(r.begin + i);
    }
    if (names.empty()) return std::nullopt;
    for (const cameraunlock::memory::Range& r : module.code) {
        std::vector<std::pair<std::uintptr_t, std::uintptr_t>> reads;  // site, name
        EachRipReference(r, Bytes(mem, r), [&](std::uintptr_t site, std::uintptr_t target) {
            if (std::find(names.begin(), names.end(), target) != names.end()) reads.emplace_back(site, target);
        });
        for (const auto& [site, name] : reads)
            if (const auto writer = WriterCalledAt(mem, module, code, site, name)) return writer;
    }
    return std::nullopt;
}

}  // namespace uht::hpl3
