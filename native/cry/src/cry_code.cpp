// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "cry_code.h"

#include <cstdio>
#include <cstring>
#include <optional>
#include <set>
#include <stdexcept>
#include <string_view>

#include <cameraunlock/memory/word_scan.h>

namespace uht::cry {

std::vector<Code> ReadCode(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module) {
    std::vector<Code> out;
    for (const cameraunlock::memory::Range& r : module.code) {
        Code c{r, std::vector<std::uint8_t>(r.end - r.begin)};
        if (!mem.Read(r.begin, c.bytes.data(), c.bytes.size()))
            throw std::runtime_error("a code section of the module does not read");
        c.bytes.resize(c.bytes.size() + kCodePad, 0xCC);
        out.push_back(std::move(c));
    }
    return out;
}

const std::uint8_t* At(const std::vector<Code>& code, std::uintptr_t at, std::size_t need) {
    for (const Code& c : code)
        if (at >= c.range.begin && at < c.range.end && need <= c.range.end - at + kCodePad)
            return c.bytes.data() + (at - c.range.begin);
    return nullptr;
}

bool Decode(const std::uint8_t* p, std::uintptr_t at, Insn& out) {
    if (!p) return false;
    out.at = at;
    const unsigned len = hde64_disasm(p, &out.h);
    if (!len || (out.h.flags & F_ERROR)) return false;
    const hde64s& h = out.h;
    if (h.p_67 || (h.p_66 && (h.flags & F_IMM16) && (h.rex_w || (h.flags & F_RELATIVE)))) return false;
    return !(h.opcode == 0x0F && (h.opcode2 == 0xB8 || ((h.opcode2 == 0xF6 || h.opcode2 == 0xF7) && h.modrm_reg <= 1)));
}

std::optional<std::pair<int, int>> MovRegReg(const hde64s& h) {
    if (!h.rex_w || h.modrm_mod != 3) return std::nullopt;
    if (OneByte(h, 0x8B)) return std::pair{RegField(h), RmField(h)};
    if (OneByte(h, 0x89)) return std::pair{RmField(h), RegField(h)};
    return std::nullopt;
}

std::uint32_t Writes(const hde64s& h) {
    const auto bit = [](int r) { return std::uint32_t{1} << r; };
    const auto reg8 = [&](int r) { return !HasRex(h) && r >= 4 && r <= 7 ? bit(r) | bit(r - 4) : bit(r); };
    constexpr std::uint32_t rax = 1u << 0, rcx = 1u << 1, rdx = 1u << 2, rbx = 1u << 3, rsp = 1u << 4, rbp = 1u << 5,
                            rsi = 1u << 6, rdi = 1u << 7, r11 = 1u << 11;
    const int reg = RegField(h);
    const std::uint32_t rm = h.modrm_mod == 3 ? bit(RmField(h)) : 0;
    const std::uint32_t rm8 = h.modrm_mod == 3 ? reg8(RmField(h)) : 0;
    const std::uint32_t counted = h.p_rep ? rcx : 0;
    if (h.opcode == 0x0F) {
        const std::uint8_t o = h.opcode2;
        if ((o >= 0x40 && o <= 0x4F) || o == 0xAF || o == 0xB6 || o == 0xB7 || o == 0xBE || o == 0xBF || o == 0xBC ||
            o == 0xBD || o == 0x2C || o == 0x2D || o == 0x50 || o == 0xC5 || o == 0xD7)
            return bit(reg);
        if (o >= 0x90 && o <= 0x9F) return rm8;
        if (o >= 0xC8 && o <= 0xCF) return bit((o & 7) | (h.rex_b << 3));
        if (o == 0xA4 || o == 0xA5 || o == 0xAC || o == 0xAD || o == 0xAB || o == 0xB3 || o == 0xBB) return rm;
        if (o == 0xBA) return h.modrm_reg >= 5 ? rm : 0;
        if (o == 0xB0) return rm8 | rax;
        if (o == 0xB1) return rm | rax;
        if (o == 0xC0) return rm8 | reg8(reg);
        if (o == 0xC1) return rm | bit(reg);
        if (o == 0x7E && h.p_66) return rm;
        // cmpxchg8b and cmpxchg16b write rdx:rax; rdrand and rdseed their r/m.
        if (o == 0xC7) return h.modrm_reg == 1 ? rax | rdx : h.modrm_reg >= 6 ? rm : 0;
        if (o == 0xA2) return rax | rbx | rcx | rdx;
        if (o == 0x31) return rax | rdx;
        if (o == 0x05) return rax | rcx | r11;
        return 0;
    }
    switch (h.opcode) {
        case 0x02: case 0x0A: case 0x12: case 0x1A: case 0x22: case 0x2A: case 0x32: case 0x8A:
            return reg8(reg);
        case 0x03: case 0x0B: case 0x13: case 0x1B: case 0x23: case 0x2B: case 0x33: case 0x8B: case 0x8D:
        case 0x63: case 0x69: case 0x6B:
            return bit(reg);
        case 0x00: case 0x08: case 0x10: case 0x18: case 0x20: case 0x28: case 0x30: case 0x88: case 0xC6:
        case 0xC0: case 0xD0: case 0xD2:
            return rm8;
        case 0x01: case 0x09: case 0x11: case 0x19: case 0x21: case 0x29: case 0x31: case 0x89: case 0xC7:
        case 0xC1: case 0xD1: case 0xD3:
            return rm;
        case 0x80:
            return h.modrm_reg == 7 ? 0 : rm8;
        case 0x81: case 0x83:
            return h.modrm_reg == 7 ? 0 : rm;
        case 0x86:
            return rm8 | reg8(reg);
        case 0x87:
            return rm | bit(reg);
        case 0xF6: case 0xF7:
            if (h.modrm_reg <= 1) return 0;
            if (h.modrm_reg <= 3) return h.opcode == 0xF6 ? rm8 : rm;
            return h.opcode == 0xF6 ? rax : rax | rdx;
        case 0xFE:
            return h.modrm_reg <= 1 ? rm8 : 0;
        case 0xFF:
            if (h.modrm_reg <= 1) return rm;
            return h.modrm_reg == 6 ? rsp : 0;
        case 0x8F:
            return rm | rsp;
        case 0x04: case 0x05: case 0x0C: case 0x0D: case 0x14: case 0x15: case 0x1C: case 0x1D: case 0x24: case 0x25:
        case 0x2C: case 0x2D: case 0x34: case 0x35: case 0x98: case 0xA0: case 0xA1: case 0xD7:
            return rax;
        case 0xE0: case 0xE1: case 0xE2:
            return rcx;
        case 0x99:
            return rdx;
        case 0xA4: case 0xA5: case 0xA6: case 0xA7:
            return rsi | rdi | counted;
        case 0xAA: case 0xAB: case 0xAE: case 0xAF:
            return rdi | counted;
        case 0xAC: case 0xAD:
            return rax | rsi | counted;
        case 0xC8: case 0xC9:
            return rsp | rbp;
        case 0x68: case 0x6A: case 0x9C: case 0x9D: case 0xC2: case 0xC3:
            return rsp;
        default:
            break;
    }
    const int low = (h.opcode & 7) | (h.rex_b << 3);
    if (h.opcode >= 0x50 && h.opcode <= 0x57) return rsp;
    if (h.opcode >= 0x58 && h.opcode <= 0x5F) return bit(low) | rsp;
    if ((h.opcode >= 0x91 && h.opcode <= 0x97) || (h.opcode == 0x90 && h.rex_b)) return rax | bit(low);
    if (h.opcode >= 0xB0 && h.opcode <= 0xB7) return reg8(low);
    if (h.opcode >= 0xB8 && h.opcode <= 0xBF) return bit(low);
    return 0;
}

bool EndsStraightLine(const hde64s& h) {
    if (h.opcode == 0xC3 || h.opcode == 0xC2 || h.opcode == 0xE9 || h.opcode == 0xEB || h.opcode == 0xCC) return true;
    if (h.opcode >= 0x70 && h.opcode <= 0x7F) return true;
    if (h.opcode == 0x0F && h.opcode2 >= 0x80 && h.opcode2 <= 0x8F) return true;
    if (h.opcode == 0xFF && (h.modrm_reg == 4 || h.modrm_reg == 5)) return true;
    return false;
}

std::optional<std::uintptr_t> RipTarget(const Insn& i) {
    if (!(i.h.flags & F_MODRM) || i.h.modrm_mod != 0 || i.h.modrm_rm != 5) return std::nullopt;
    return i.at + i.h.len + static_cast<std::int64_t>(static_cast<std::int32_t>(i.h.disp.disp32));
}

std::vector<std::uintptr_t> LeasOf(const std::vector<Code>& code, std::uintptr_t at) { return LeasOf(code, std::set{at}).at(at); }

std::set<std::uintptr_t> FunctionsTaking(const std::vector<Code>& code, const cameraunlock::memory::CodeMap& map, std::uintptr_t at) {
    std::set<std::uintptr_t> out;
    for (const std::uintptr_t lea : LeasOf(code, at))
        if (const std::uintptr_t root = map.RootOf(lea)) out.insert(root);
    return out;
}

std::map<std::uintptr_t, std::vector<std::uintptr_t>> LeasOf(const std::vector<Code>& code,
                                                             const std::set<std::uintptr_t>& targets) {
    std::map<std::uintptr_t, std::vector<std::uintptr_t>> out;
    for (const std::uintptr_t t : targets) out[t];
    for (const Code& c : code) {
        const std::size_t n = c.range.end - c.range.begin;
        for (std::size_t i = 0; i + 7 <= n; ++i) {
            const std::uint8_t* p = c.bytes.data() + i;
            if ((p[0] != 0x48 && p[0] != 0x4C) || p[1] != 0x8D || (p[2] & 0xC7) != 0x05) continue;
            const auto found = out.find(c.range.begin + i + 7 + I32(p + 3));
            if (found != out.end()) found->second.push_back(c.range.begin + i);
        }
    }
    return out;
}

std::string Hex(std::uintptr_t v) {
    char buf[24];
    std::snprintf(buf, sizeof(buf), "0x%llx", static_cast<unsigned long long>(v));
    return buf;
}

std::optional<MemRef> BaseDisp(const hde64s& h) {
    if (!(h.flags & F_MODRM) || h.modrm_mod == 3) return std::nullopt;
    int base = RmField(h);
    if (h.modrm_rm == 4) {
        if ((h.sib_index | (h.rex_x << 3)) != 4) return std::nullopt;
        base = h.sib_base | (h.rex_b << 3);
        if (h.modrm_mod == 0 && h.sib_base == 5) return std::nullopt;
    } else if (h.modrm_mod == 0 && h.modrm_rm == 5) {
        return std::nullopt;
    }
    const std::int32_t disp = (h.flags & F_DISP8)    ? static_cast<std::int8_t>(h.disp.disp8)
                              : (h.flags & F_DISP32) ? static_cast<std::int32_t>(h.disp.disp32)
                                                     : 0;
    return MemRef{base, disp};
}

std::optional<std::uintptr_t> JumpTarget(const Insn& i) {
    const hde64s& h = i.h;
    if (OneByte(h, 0xEB) || (h.opcode >= 0x70 && h.opcode <= 0x7F) || (h.opcode >= 0xE0 && h.opcode <= 0xE3))
        return i.at + h.len + static_cast<std::int64_t>(static_cast<std::int8_t>(h.imm.imm8));
    if (OneByte(h, 0xE9) || (h.opcode == 0x0F && h.opcode2 >= 0x80 && h.opcode2 <= 0x8F)) return RelTarget(i);
    return std::nullopt;
}

std::optional<std::int32_t> StoreWidth(const hde64s& h) {
    if (!(h.flags & F_MODRM) || h.modrm_mod == 3) return std::nullopt;
    if (OneByte(h, 0x88) || OneByte(h, 0xC6)) return 1;
    if (OneByte(h, 0x89) || OneByte(h, 0xC7)) return h.rex_w ? 8 : h.p_66 ? 2 : 4;
    if (TwoByte(h, 0x11)) return h.p_rep == 0xF3 ? 4 : h.p_rep == 0xF2 ? 8 : 16;
    if (TwoByte(h, 0x29) || TwoByte(h, 0x2B)) return 16;
    if (TwoByte(h, 0x7F) || TwoByte(h, 0xE7)) return h.p_rep == 0xF3 || h.p_66 ? 16 : 8;
    if ((TwoByte(h, 0xD6) && h.p_66) || TwoByte(h, 0x13) || TwoByte(h, 0x17)) return 8;
    if (TwoByte(h, 0x7E) && h.p_66) return h.rex_w ? 8 : 4;
    return std::nullopt;
}

std::optional<std::vector<Insn>> Listing(const std::vector<Code>& code, const cameraunlock::memory::CodeMap& map, std::uintptr_t root) {
    std::vector<Insn> out;
    for (const cameraunlock::memory::Range& part : map.Parts(root))
        for (std::uintptr_t at = part.begin; at < part.end;) {
            Insn insn;
            if (!Decode(At(code, at, 16), at, insn)) return std::nullopt;
            out.push_back(insn);
            at += insn.h.len;
        }
    return out;
}

std::optional<std::vector<Insn>> FunctionOf(const Module& m, std::uintptr_t at) {
    const std::uintptr_t root = m.map.RootOf(at);
    if (!root) return std::vector<Insn>{};
    return Listing(m.code, m.map, root);
}

std::vector<Insn> Straight(const Module& m, std::uintptr_t at, int count) {
    std::vector<Insn> out;
    for (int k = 0; k < count; ++k) {
        Insn insn;
        if (!Decode(At(m.code, at, 16), at, insn)) break;
        out.push_back(insn);
        at += insn.h.len;
    }
    return out;
}

bool LoadsFrom(const hde64s& h, int reg, int base, std::int32_t disp) {
    return h.rex_w && OneByte(h, 0x8B) && RegField(h) == reg && Is(BaseDisp(h), base, disp);
}

std::vector<std::vector<std::uintptr_t>> Find(const cameraunlock::memory::Memory& mem, const std::vector<cameraunlock::memory::Range>& ranges,
                                              const std::vector<std::string_view>& patterns) {
    std::vector<std::vector<std::uintptr_t>> out(patterns.size());
    for (const cameraunlock::memory::Range& r : ranges) {
        std::string bytes(r.end - r.begin, '\0');
        if (!mem.Read(r.begin, bytes.data(), bytes.size())) continue;
        for (std::size_t k = 0; k < patterns.size(); ++k)
            for (std::size_t at = bytes.find(patterns[k]); at != std::string::npos; at = bytes.find(patterns[k], at + 1))
                out[k].push_back(r.begin + at);
    }
    return out;
}

std::map<std::string, std::vector<std::uintptr_t>> Strings(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module,
                                                           const std::vector<std::string>& texts) {
    std::vector<std::string> patterns;
    for (const std::string& text : texts) patterns.push_back(std::string(1, '\0') + text + std::string(1, '\0'));
    const std::vector<std::vector<std::uintptr_t>> found =
        Find(mem, module.readonly, std::vector<std::string_view>(patterns.begin(), patterns.end()));
    std::map<std::string, std::vector<std::uintptr_t>> out;
    for (std::size_t k = 0; k < texts.size(); ++k) {
        std::vector<std::uintptr_t>& at = out[texts[k]];
        for (const std::uintptr_t p : found[k]) at.push_back(p + 1);
    }
    return out;
}

std::map<std::uintptr_t, std::vector<std::uintptr_t>> QwordsOf(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module,
                                                               const std::set<std::uintptr_t>& targets) {
    std::map<std::uintptr_t, std::vector<std::uintptr_t>> out;
    cameraunlock::memory::ForEachQword(mem, module.readonly, [&](std::uintptr_t at, std::uint64_t value) {
        if (targets.count(static_cast<std::uintptr_t>(value))) out[static_cast<std::uintptr_t>(value)].push_back(at);
    });
    return out;
}

namespace {

// The complete object locators in the module's read-only data, {signature 1,
// offset, cd offset, type descriptor RVA, class descriptor RVA, its own RVA}:
// those of the class whose type descriptor is at RVA `td` and of the vtable at
// `offset` in the object, each only when given. Crysis (built 2008) writes
// them as {signature 0, offset, cd offset, type descriptor RVA, class
// descriptor RVA}, with no RVA of its own; one of those counts when its class
// descriptor reads as one, {signature 0, attributes, base count, base array
// RVA}, in the same data, and its type descriptor holds a decorated class name
// (CryAction.dll CViewSystem's at RVA 0x38F8F0).
std::vector<std::uintptr_t> ScanLocators(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, std::optional<std::uint32_t> td,
                                         std::optional<std::uint32_t> offset) {
    std::vector<std::uintptr_t> cols;
    for (const cameraunlock::memory::Range& r : module.readonly) {
        std::vector<std::uint32_t> words((r.end - r.begin) / 4);
        if (words.size() < 6 || !mem.Read(r.begin, words.data(), words.size() * 4)) continue;
        const std::uint32_t first = static_cast<std::uint32_t>(r.begin - module.base);
        const std::uint32_t last = static_cast<std::uint32_t>(r.end - module.base);
        const auto inData = [&](std::uint32_t rva, std::size_t size) { return rva >= first && rva + size <= last && rva % 4 == 0; };
        for (std::size_t i = 0; i + 6 <= words.size(); ++i) {
            if ((offset && words[i + 1] != *offset) || (td && words[i + 3] != *td)) continue;
            if (words[i] == 1 && words[i + 5] == static_cast<std::uint32_t>(r.begin + i * 4 - module.base)) {
                cols.push_back(r.begin + i * 4);
                continue;
            }
            if (words[i] != 0 || !inData(words[i + 4], 16)) continue;
            const std::size_t chd = (words[i + 4] - first) / 4;
            const std::uint32_t bases = words[chd + 2];
            char decorated[4] = {};
            if (words[chd] == 0 && bases >= 1 && bases <= 256 && inData(words[chd + 3], bases * 4) &&
                mem.Read(module.base + words[i + 3] + 0x10, decorated, 4) &&
                (std::memcmp(decorated, ".?AV", 4) == 0 || std::memcmp(decorated, ".?AU", 4) == 0))
                cols.push_back(r.begin + i * 4);
        }
    }
    return cols;
}

// The complete object locators naming the class MSVC's RTTI decorates as
// `decorated`, of the vtable at `offset` in the object, or of every one when
// `offset` is empty. Empty, with `why` set, when there is not exactly one type
// descriptor; `why` is left alone otherwise.
std::vector<std::uintptr_t> Locators(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, const std::string& decorated,
                                     std::optional<std::uint32_t> offset, std::string& why) {
    const std::string name = ".?AV" + decorated + "@@";
    std::vector<cameraunlock::memory::Range> data = module.writable;
    data.insert(data.end(), module.readonly.begin(), module.readonly.end());
    const std::vector<std::uintptr_t> names = Find(mem, data, {std::string_view(name.c_str(), name.size() + 1)}).front();
    if (names.size() != 1) {
        why = std::to_string(names.size()) + " RTTI type descriptors named " + name;
        return {};
    }
    return ScanLocators(mem, module, static_cast<std::uint32_t>(names.front() - 0x10 - module.base), offset);
}

}  // namespace

std::uintptr_t RttiVtable(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, const std::string& decorated, std::string& why) {
    const std::string name = ".?AV" + decorated + "@@";
    why.clear();
    const std::vector<std::uintptr_t> cols = Locators(mem, module, decorated, 0u, why);
    if (!why.empty()) return 0;
    if (cols.size() != 1) {
        why = std::to_string(cols.size()) + " complete object locators at offset 0 for " + name;
        return 0;
    }
    const auto refs = QwordsOf(mem, module, {cols.front()});
    const auto found = refs.find(cols.front());
    if (found == refs.end() || found->second.size() != 1) {
        why = std::to_string(found == refs.end() ? 0 : found->second.size()) + " vtables for " + name;
        return 0;
    }
    return found->second.front() + 8;
}

std::vector<std::uintptr_t> RttiVtables(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, const std::string& decorated,
                                        std::string& why) {
    const std::string name = ".?AV" + decorated + "@@";
    why.clear();
    const std::vector<std::uintptr_t> cols = Locators(mem, module, decorated, std::nullopt, why);
    if (!why.empty()) return {};
    if (cols.empty()) {
        why = "no complete object locator for " + name;
        return {};
    }
    const auto refs = QwordsOf(mem, module, std::set<std::uintptr_t>(cols.begin(), cols.end()));
    std::vector<std::uintptr_t> out;
    for (const std::uintptr_t col : cols) {
        const auto found = refs.find(col);
        if (found == refs.end() || found->second.size() != 1) {
            why = std::to_string(found == refs.end() ? 0 : found->second.size()) + " vtables for the locator at RVA " +
                  Hex(col - module.base) + " of " + name;
            return {};
        }
        out.push_back(found->second.front() + 8);
    }
    return out;
}

std::vector<std::uintptr_t> AllRttiVtables(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module) {
    const std::vector<std::uintptr_t> cols = ScanLocators(mem, module, std::nullopt, std::nullopt);
    std::vector<std::uintptr_t> out;
    for (const auto& [col, refs] : QwordsOf(mem, module, std::set<std::uintptr_t>(cols.begin(), cols.end())))
        for (const std::uintptr_t ref : refs) out.push_back(ref + 8);
    return out;
}

std::vector<std::uintptr_t> VtableEntries(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, std::uintptr_t vtable) {
    constexpr std::size_t kMaxEntries = 0x400;
    std::vector<std::uintptr_t> out;
    for (std::size_t k = 0; k < kMaxEntries; ++k) {
        const std::uintptr_t entry = mem.Ptr(vtable + k * 8);
        if (!module.InCode(entry)) break;
        out.push_back(entry);
    }
    return out;
}

bool In(const std::vector<cameraunlock::memory::Range>& ranges, std::uintptr_t at) {
    for (const cameraunlock::memory::Range& r : ranges)
        if (r.Contains(at)) return true;
    return false;
}

Sym Sym::Plus(std::int32_t d) const {
    if (d == 0) return *this;
    if (!Known() || step != Step::None) return {};
    return {root, Step::Add, of, d};
}

Sym Sym::At(std::int32_t d) const {
    if (!Known() || step != Step::None) return {};
    return {root, Step::Load, of, d};
}

Regs EntryRegs() {
    Regs r{};
    for (const int reg : {1, 2, 8, 9}) r[reg] = ArgSym(reg);
    return r;
}

namespace {

bool Leaves(const hde64s& h) {
    return OneByte(h, 0xC3) || OneByte(h, 0xC2) || OneByte(h, 0xE9) || OneByte(h, 0xEB) ||
           (OneByte(h, 0xFF) && (h.modrm_reg == 4 || h.modrm_reg == 5));
}

// Where a function returns or tail-jumps: a ret, a jump through a register or
// memory, or a jump out of `part`.
bool Exits(const Insn& insn, cameraunlock::memory::Range part) {
    const hde64s& h = insn.h;
    if (OneByte(h, 0xE9) || OneByte(h, 0xEB)) return !part.Contains(RelTarget(insn));
    return Leaves(h);
}

bool KeptByCalls(int reg) { return reg == 3 || reg == 5 || reg == 6 || reg == 7 || reg >= 12; }

// An epilogue's restore: a pop or a reload from the frame of a register calls
// keep, an xmm register reloaded, the frame pointer r11 or rsp put back, or
// rsp moved up.
bool Restores(const hde64s& h) {
    constexpr int kR11 = 11;
    if (h.opcode >= 0x58 && h.opcode <= 0x5F) return KeptByCalls((h.opcode & 7) | (h.rex_b << 3));
    const std::optional<MemRef> src = BaseDisp(h);
    const bool frame = src && (src->base == kRsp || src->base == kR11);
    if (h.rex_w && OneByte(h, 0x8B) && frame) return KeptByCalls(RegField(h));
    if ((TwoByte(h, 0x28) || TwoByte(h, 0x10)) && !h.p_rep && frame) return true;
    if (h.rex_w && OneByte(h, 0x8D) && RegField(h) == kR11 && src && src->base == kRsp) return true;
    if (const auto mov = MovRegReg(h); mov && mov->first == kRsp && mov->second == kR11) return true;
    return h.rex_w && (OneByte(h, 0x83) || OneByte(h, 0x81)) && h.modrm_reg == 0 && h.modrm_mod == 3 && RmField(h) == kRsp;
}

}  // namespace

std::optional<std::vector<Walked>> Walk(const std::vector<Code>& code, cameraunlock::memory::Range part, const Regs& entry) {
    std::vector<Insn> insns;
    for (std::uintptr_t at = part.begin; at < part.end;) {
        Insn insn;
        if (!Decode(At(code, at, 16), at, insn)) return std::nullopt;
        insns.push_back(insn);
        at += insn.h.len;
    }
    std::vector<bool> restore(insns.size());
    for (std::size_t k = 0; k < insns.size(); ++k)
        if (Exits(insns[k], part))
            for (std::size_t j = k; j-- > 0 && Restores(insns[j].h);) restore[j] = true;
    std::vector<Walked> out;
    out.reserve(insns.size());
    Regs regs = entry;
    for (std::size_t k = 0; k < insns.size(); ++k) {
        const Insn& insn = insns[k];
        out.push_back({insn, regs});
        if (restore[k]) continue;
        const hde64s& h = insn.h;
        if (OneByte(h, 0xE8) || IndirectCall(h) || Leaves(h)) {
            for (const int r : kVolatileRegs) regs[r] = {};
            continue;
        }
        int to = -1;
        Sym value;
        const std::optional<MemRef> mem = BaseDisp(h);
        if (h.rex_w && OneByte(h, 0x8D)) {
            to = RegField(h);
            if (const auto rip = RipTarget(insn)) value = {Sym::Root::Global, Sym::Step::None, static_cast<std::int64_t>(*rip), 0};
            else if (mem && mem->base == kRsp) value = {Sym::Root::Stack, Sym::Step::None, mem->disp, 0};
            else if (mem) value = regs[mem->base].Plus(mem->disp);
        } else if (const auto mov = MovRegReg(h)) {
            to = mov->first;
            value = regs[mov->second];
        } else if (h.rex_w && OneByte(h, 0x8B)) {
            to = RegField(h);
            if (const auto rip = RipTarget(insn)) value = {Sym::Root::GlobalLoad, Sym::Step::None, static_cast<std::int64_t>(*rip), 0};
            else if (mem) value = regs[mem->base].At(mem->disp);
        } else if (OneByte(h, 0xC7) && h.modrm_mod == 3 && h.modrm_reg == 0) {
            to = RmField(h);
            value = {Sym::Root::Imm, Sym::Step::None,
                     h.rex_w ? std::int64_t{static_cast<std::int32_t>(h.imm.imm32)} : std::int64_t{h.imm.imm32}, 0};
        } else if (h.opcode >= 0xB8 && h.opcode <= 0xBF && !h.p_66) {
            to = (h.opcode & 7) | (h.rex_b << 3);
            value = {Sym::Root::Imm, Sym::Step::None,
                     h.rex_w ? static_cast<std::int64_t>(h.imm.imm64) : std::int64_t{h.imm.imm32}, 0};
        } else if (h.rex_w && (OneByte(h, 0x83) || OneByte(h, 0x81)) && h.modrm_mod == 3 && h.modrm_reg == 0) {
            to = RmField(h);
            const std::int32_t imm = OneByte(h, 0x83) ? static_cast<std::int8_t>(h.imm.imm8) : static_cast<std::int32_t>(h.imm.imm32);
            value = regs[to].Plus(imm);
        }
        const std::uint32_t written = Writes(h);
        for (int r = 0; r < 16; ++r)
            if ((written >> r) & 1) regs[r] = {};
        if (to >= 0) regs[to] = value;
        regs[kRsp] = {};
    }
    return out;
}

std::vector<std::uintptr_t> CallsTo(const std::vector<Code>& code, std::uintptr_t target) {
    std::vector<std::uintptr_t> out;
    for (const Code& c : code) {
        const std::size_t n = c.range.end - c.range.begin;
        for (std::size_t i = 0; i + 5 <= n; ++i) {
            const std::uint8_t* p = c.bytes.data() + i;
            if ((p[0] == 0xE8 || p[0] == 0xE9) && c.range.begin + i + 5 + I32(p + 1) == target) out.push_back(c.range.begin + i);
        }
    }
    return out;
}

std::vector<Insn> RipRefs(const std::vector<Code>& code, std::uintptr_t target) {
    std::vector<Insn> out;
    for (const Code& c : code) {
        const std::size_t n = c.range.end - c.range.begin;
        for (std::size_t i = 8; i + 4 <= n; ++i) {
            const std::int64_t d = I32(c.bytes.data() + i);
            for (const std::size_t imm : {0, 1, 2, 4}) {
                if (c.range.begin + i + 4 + imm + d != target) continue;
                for (std::size_t back = 8; back >= 2; --back) {
                    Insn insn;
                    if (Decode(c.bytes.data() + i - back, c.range.begin + i - back, insn) && insn.h.len == back + 4 + imm &&
                        RipTarget(insn) == target) {
                        out.push_back(insn);
                        break;
                    }
                }
            }
        }
    }
    return out;
}

}  // namespace uht::cry
