// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "discovery_steps.h"

#include <algorithm>
#include <iterator>

namespace uht::bugbear::detail {

using namespace insn;

bool Steps::CallsTo(std::uint32_t target, const char* what, std::vector<Ref>& out) {
    out = an.RelTo(target);
    const std::size_t raw = an.RawRelCount(target);
    if (raw != out.size())
        return fail("%s: %zu rel32 references to 0x%X in .text but %zu decoded", what, raw, target, out.size());
    return true;
}

namespace {

// The paths through a function's decoded code, as Held follows them.
struct Flow {
    std::vector<bool> code;                      // which instructions are code, not jump table bytes
    std::vector<std::vector<std::size_t>> next;  // the instructions each one goes on to
    std::vector<bool> anywhere;                  // goes on to any instruction
    std::size_t entry = 0;
};

// False when the paths through `body` cannot be trusted (see Steps::Held).
bool FlowOf(const Analysis& an, std::uint32_t fn, const Insns& body, Flow& flow) {
    const bool function = an.IsPrimary(fn);
    const std::size_t n = body.size();
    std::vector<bool>& code = flow.code;
    code.assign(n, true);
    std::map<std::uint32_t, std::vector<std::uint32_t>> tables;
    if (n == 0 || (function ? !an.Code(fn, code, tables) : !(IsRet(body.back()) || Steps::IsJmp(body.back())))) return false;
    const auto index = [&](std::uint32_t rva) {
        const auto it = std::lower_bound(body.begin(), body.end(), rva, [](const cameraunlock::memory::Insn& in, std::uint32_t r) { return in.rva < r; });
        return it != body.end() && it->rva == rva ? static_cast<std::size_t>(it - body.begin()) : SIZE_MAX;
    };
    std::vector<std::vector<std::size_t>>& next = flow.next;
    next.assign(n, {});
    std::vector<bool>& anywhere = flow.anywhere;
    anywhere.assign(n, false);
    std::vector<bool> jumpedTo(n, false), plain(n, false);
    for (std::size_t j = 0; j < n; ++j) {
        if (!code[j]) continue;
        const cameraunlock::memory::Insn& x = body[j];
        const bool indirect = Steps::IsIndirectJmp(x);
        const bool trap = x.opcode == 0xCC || IsTwoByte(x, 0x0B) || (x.opcode == 0xCD && x.imm == 0x29);
        const bool stops = IsRet(x) || x.opcode == 0xC2 || Steps::IsJmp(x) || indirect || trap;
        const bool xbegin = x.opcode == 0xC7 && x.has_modrm && x.mod == 3 && (x.reg & 7) == 7;
        const bool calls = x.opcode == 0xFF && x.has_modrm && ((x.reg & 7) == 2 || (x.reg & 7) == 3);
        plain[j] = !stops && !x.relative && !xbegin && !calls;
        if (!stops && j + 1 < n && code[j + 1] && x.rva + x.len == body[j + 1].rva) next[j].push_back(j + 1);
        if (x.relative && !IsCall(x)) {
            const std::size_t t = index(x.target);
            if (t != SIZE_MAX && code[t]) {
                next[j].push_back(t);
                jumpedTo[t] = true;
            } else if (function ? an.PrimaryOf(x.target) == fn : !an.IsFunctionStart(x.target)) {
                return false;
            }
        }
        // A jump through memory with no index is a tail call through a vtable or an import.
        if (indirect && ((x.reg & 7) == 5 || x.mod == 3 || x.index != cameraunlock::memory::Insn::kNone)) anywhere[j] = true;
        if (xbegin) anywhere[j] = true;
    }
    for (const auto& [table, cases] : tables)
        for (std::uint32_t c : cases) jumpedTo[index(c)] = true;
    // MSVC dispatches a switch with `mov r32, [base + index*4 + table] ;
    // add r64, base ; jmp r64` and nothing jumps in between.
    for (std::size_t j = 0; j < n; ++j) {
        const cameraunlock::memory::Insn& x = body[j];
        if (!code[j] || x.opcode != 0xFF || !x.has_modrm || x.mod != 3 || (x.reg & 7) != 4) continue;
        const int via = x.rm;
        for (std::size_t k = j; k-- > 0 && j - k <= 4;) {
            const cameraunlock::memory::Insn& r = body[k];
            if (!code[k] || !plain[k] || jumpedTo[k + 1] || r.rva + r.len != body[k + 1].rva) break;
            const bool read = r.opcode == 0x8B && r.reg == via && r.HasMemory() && r.scale == 4 && r.index != cameraunlock::memory::Insn::kNone &&
                              r.base >= 0 && r.base != cameraunlock::memory::Insn::kRip && r.disp > 0;
            if (!read) {
                const bool addBase = r.rex_w && r.mod == 3 && ((r.opcode == 0x03 && r.reg == via) || (r.opcode == 0x01 && r.rm == via));
                if (Clobbers(r, via) && !addBase) break;
                continue;
            }
            const auto t = tables.find(static_cast<std::uint32_t>(r.disp));
            if (t == tables.end()) break;
            for (std::uint32_t c : t->second) next[j].push_back(index(c));
            anywhere[j] = false;
            break;
        }
    }
    flow.entry = index(fn);
    return flow.entry != SIZE_MAX;
}

// Held, solved over the paths `flow` found.
std::vector<bool> HeldAlong(const Insns& body, const Flow& flow, int reg, const std::set<std::uint32_t>& sources, bool fromEntry) {
    const std::size_t n = body.size();
    const std::size_t entry = flow.entry;
    std::vector<bool> reach(n, false);
    std::vector<std::size_t> todo{entry};
    reach[entry] = true;
    std::vector<std::size_t> blind;
    const auto visit = [&](std::size_t k) {
        if (reach[k]) return;
        reach[k] = true;
        todo.push_back(k);
    };
    while (!todo.empty()) {
        const std::size_t j = todo.back();
        todo.pop_back();
        for (std::size_t k : flow.next[j]) visit(k);
        if (flow.anywhere[j]) {
            blind.push_back(j);
            for (std::size_t k = 0; k < n; ++k)
                if (flow.code[k]) visit(k);
        }
    }
    std::vector<std::vector<std::size_t>> preds(n);
    for (std::size_t j = 0; j < n; ++j)
        if (reach[j])
            for (std::size_t k : flow.next[j]) preds[k].push_back(j);
    // What each instruction does to `reg` does not change between passes.
    std::vector<bool> sets(n, false), keeps(n, false);
    for (std::size_t i = 0; i < n; ++i)
        if (reach[i]) {
            sets[i] = sources.count(body[i].rva) != 0;
            keeps[i] = !Clobbers(body[i], reg);
        }
    std::vector<bool> in = reach, out = reach;
    for (bool changed = true; changed;) {
        changed = false;
        bool all = true;
        for (std::size_t j : blind) all = all && out[j];
        for (std::size_t i = 0; i < n; ++i) {
            if (!reach[i]) continue;
            bool v = all && (i != entry || fromEntry);
            for (std::size_t p : preds[i]) v = v && out[p];
            const bool o = sets[i] || (v && keeps[i]);
            if (v != in[i] || o != out[i]) {
                in[i] = v;
                out[i] = o;
                changed = true;
            }
        }
    }
    return in;
}

}  // namespace

std::vector<bool> Steps::Held(std::uint32_t fn, int reg, const std::set<std::uint32_t>& sources, bool fromEntry) const {
    const Insns& body = an.Body(fn);
    Flow flow;
    if (!FlowOf(an, fn, body, flow)) return std::vector<bool>(body.size(), false);
    return HeldAlong(body, flow, reg, sources, fromEntry);
}

const cameraunlock::memory::Insn* Steps::ResultStore(const Insns& body, std::size_t i, bool (*accept)(const cameraunlock::memory::Insn&)) {
    std::size_t j = i + 1;
    for (int steps = 0; steps < 4 && j < body.size(); ++steps) {
        const cameraunlock::memory::Insn& in = body[j];
        if (in.opcode == 0x89 && in.rex_w && in.reg == kRax && accept(in)) return &in;
        if (IsJmp(in)) {
            j = Analysis::IndexOf(body, in.target);
            if (j == SIZE_MAX) return nullptr;
            continue;
        }
        const bool indirect = IsIndirectJmp(in);
        if (in.relative || IsRet(in) || in.opcode == 0xC2 || indirect || Clobbers(in, kRax)) return nullptr;
        if (j + 1 >= body.size() || in.rva + in.len != body[j + 1].rva) return nullptr;
        ++j;
    }
    return nullptr;
}

std::vector<bool> Steps::ThisIn(std::uint32_t fn, int reg) {
    const std::map<int, std::uint32_t> selves = RcxCopies(fn);
    const auto copy = selves.find(reg);
    if (copy == selves.end()) return std::vector<bool>(an.Body(fn).size(), false);
    return Held(fn, reg, {copy->second});
}

std::map<int, std::uint32_t> Steps::RcxCopies(std::uint32_t fn) {
    if (!an.IsFunctionStart(fn)) return {};
    const Chunk* entry = an.ChunkAt(fn);
    const Insns& body = an.Function(fn);
    const std::vector<bool> self = Held(fn, kRcx, {}, true);
    std::map<int, std::uint32_t> selves;
    for (std::size_t k = 0; k < body.size(); ++k) {
        const cameraunlock::memory::Insn& in = body[k];
        if (in.rva < entry->begin) continue;
        if (in.rva >= entry->end || in.relative || IsRet(in) || IsIndirectJmp(in) || !self[k]) break;
        const int dst = RegRegDst(in);
        if (dst != cameraunlock::memory::Insn::kNone && dst != kRcx && IsMovRegReg(in, dst, kRcx)) selves[dst] = in.rva;
    }
    return selves;
}

const cameraunlock::memory::Insn* Steps::Covering(std::uint32_t fn, std::uint32_t at) const {
    const Insns& body = an.Function(fn);
    const auto after = std::upper_bound(body.begin(), body.end(), at, [](std::uint32_t a, const cameraunlock::memory::Insn& in) { return a < in.rva; });
    if (after == body.begin() || at >= std::prev(after)->rva + std::prev(after)->len) return nullptr;
    return &*std::prev(after);
}

bool Steps::CtorStatic(const std::string& what, const std::set<std::uint32_t>& ctors, std::uint32_t& out, std::uint32_t& size) {
    std::set<std::uint32_t> statics, sizes;
    for (std::uint32_t ctor : ctors) {
        std::vector<Ref> calls;
        if (!CallsTo(ctor, what.c_str(), calls)) return false;
        for (const Ref& c : calls) {
            const std::uint32_t fn = an.PrimaryOf(c.site);
            if (fn == 0) continue;
            const Insns& body = an.Function(fn);
            const std::size_t i = Analysis::IndexOf(body, c.site);
            if (i == SIZE_MAX || !IsCall(body[i])) continue;
            if (const cameraunlock::memory::Insn* store = ResultStore(body, i, [](const cameraunlock::memory::Insn& in) { return in.IsRipRelative(); }))
                statics.insert(store->RipTarget());
            // mov ecx, size directly ahead of the allocator call, a few
            // instructions before the constructor (a memset can sit between).
            for (std::size_t k = i; k-- > 0 && i - k <= 16;) {
                if (IsMovEcxImm(body[k]) && k + 1 < i && IsCall(body[k + 1])) {
                    sizes.insert(static_cast<std::uint32_t>(body[k].imm));
                    break;
                }
            }
        }
    }
    if (statics.size() != 1) return fail("%s: expected one static holding the singleton, found %zu", what.c_str(), statics.size());
    if (!img.Data().Contains(*statics.begin(), 8)) return fail("%s: the singleton static is not in .data", what.c_str());
    if (sizes.size() != 1) return fail("%s: expected one allocation size, found %zu", what.c_str(), sizes.size());
    out = *statics.begin();
    size = *sizes.begin();
    return true;
}

}  // namespace uht::bugbear::detail
