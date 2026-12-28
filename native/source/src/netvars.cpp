// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "netvars.h"

#include <cstring>
#include <set>
#include <stdexcept>
#include <utility>
#include <vector>

#ifdef _WIN64
#include "walk_x64.h"
#else
#include <hde/hde32.h>
#endif

namespace uht::source {
namespace {

Va Address(const void* p) { return reinterpret_cast<Va>(p); }

bool StringIn(const Image& image, const char* s) {
    if (!image.InImage(Address(s))) return false;
    for (Va at = Address(s); image.InImage(at); ++at)
        if (image.Read<char>(at) == '\0') return true;
    return false;
}

void Collect(const RecvTable& table, const std::string& name, std::uint32_t base, std::vector<FoundProp>& out) {
    for (int i = 0; i < table.count; ++i) {
        const RecvProp& p = table.props[i];
        const std::uint32_t at = base + static_cast<std::uint32_t>(p.offset);
        if (p.name && name == p.name) out.push_back({&p, at});
        if (p.type == kDataTable && p.dataTable) Collect(*p.dataTable, name, at, out);
    }
}

}  // namespace

std::vector<const ClientClass*> Classes(const Image& client, Va head) {
    std::vector<const ClientClass*> out;
    std::set<Va> seen;
    for (Va at = head; at; at = Address(static_cast<const ClientClass*>(client.Ptr(at))->next)) {
        if (!client.InImage(at, sizeof(ClientClass))) throw std::runtime_error("ClientClass " + Hex(at) + " is not in client.dll");
        if (!seen.insert(at).second) throw std::runtime_error("the ClientClass list loops back to " + Hex(at));
        const auto* c = static_cast<const ClientClass*>(client.Ptr(at));
        if (!StringIn(client, c->name)) throw std::runtime_error("ClientClass " + Hex(at) + " has no name in client.dll");
        if (!client.InImage(Address(c->table), sizeof(RecvTable)))
            throw std::runtime_error(std::string("ClientClass ") + c->name + " has no RecvTable in client.dll");
        if (!StringIn(client, c->table->name) || std::strncmp(c->table->name, "DT_", 3) != 0)
            throw std::runtime_error(std::string("ClientClass ") + c->name + "'s RecvTable is not named DT_");
        out.push_back(c);
    }
    if (out.empty()) throw std::runtime_error("GetAllClasses handed out no ClientClass");
    return out;
}

std::optional<FoundProp> FindProp(const RecvTable& table, const std::string& name) {
    std::vector<FoundProp> found;
    Collect(table, name, 0, found);
    if (found.empty()) return std::nullopt;
    for (const FoundProp& f : found)
        if (f.offset != found[0].offset)
            throw std::runtime_error(name + " is in " + table.name + " at +" + Hex(found[0].offset) + " and at +" + Hex(f.offset) +
                                     "; name the table it is in");
    return found[0];
}

namespace {

#ifndef _WIN64

int PlainStoreWidth(const Image& image, std::uint32_t proxy);

// Whether the straight run from `at` (to a ret, a jump or `end`) stores
// through a register that holds pOut, following loads of the arguments as
// `argument` reads them. Any instruction that cannot be followed counts as a
// store, so a wrapper is only taken as a forward when it plainly is one.
template <typename Argument>
bool StoresThroughOut(const Image& image, std::uint32_t at, std::uint32_t end, int (&holds)[8], const Argument& argument) {
    while (at < end && image.InCode(at)) {
        hde32s h{};
        const unsigned len = hde32_disasm(image.Ptr(at), &h);
        if (h.flags & F_ERROR) return true;
        const std::uint8_t op = h.opcode;
        if (op == 0xC3 || op == 0xC2 || op == 0xE9 || op == 0xEB) return false;
        const bool store = op == 0x88 || op == 0x89 || op == 0xC6 || op == 0xC7;
        if (store && h.modrm_mod != 3) {
            const int base = h.modrm_rm == 4 ? h.sib_base : h.modrm_rm;
            if (!(h.modrm_mod == 0 && base == 5) && holds[base] == 2) return true;
        }
        if (op == 0x8B && h.modrm_mod != 3) holds[h.modrm_reg] = argument(h);
        else if (op == 0x8B || op == 0x8D || (op >= 0x58 && op <= 0x5F) || (op >= 0xB8 && op <= 0xBF) || op == 0xE8 ||
                 (op == 0xFF && (h.modrm_reg == 2 || h.modrm_reg == 3))) {
            // Changes a register: what it held is no longer known.
            if (op >= 0x58 && op <= 0x5F) holds[op - 0x58] = -1;
            else if (op >= 0xB8 && op <= 0xBF) holds[op - 0xB8] = -1;
            else if (op == 0x8B || op == 0x8D) holds[h.modrm_reg] = -1;
            else holds[0] = holds[1] = holds[2] = -1;
        }
        at += len;
    }
    return false;
}

// The width a proxy stores by forwarding its arguments: push ebp; mov ebp, esp
// first, then loads of [ebp+8], [ebp+0xC] and [ebp+0x10] into registers or
// pushes of them, and a direct call with pData, pStruct and pOut the last three
// pushed (pOut first). Anything else before that call (a prefix included), a
// callee that calls out itself, or a store through pOut on the straight run
// after the call (which could be of another width) is not a forward: 0.
int ForwardedWidth(const Image& image, std::uint32_t proxy) {
    constexpr std::uint32_t kLimit = 0x40;
    int holds[8];  // which argument (0 pData, 1 pStruct, 2 pOut) each register holds, or -1
    for (int& r : holds) r = -1;
    std::vector<int> pushed;
    bool frame = false;
    const auto argument = [&](const hde32s& h) {
        const int d = static_cast<std::int8_t>(h.disp.disp8);
        return frame && h.modrm_mod == 1 && h.modrm_rm == 5 && (d == 8 || d == 0xC || d == 0x10) ? (d - 8) / 4 : -1;
    };
    for (std::uint32_t at = proxy; at < proxy + kLimit && image.InCode(at);) {
        hde32s h{};
        const unsigned len = hde32_disasm(image.Ptr(at), &h);
        if (h.flags & (F_ERROR | F_PREFIX_ANY)) return 0;
        const std::uint32_t next = at + len;
        const std::uint8_t op = h.opcode;
        if (op == 0x55 && at == proxy) {
            pushed.push_back(-1);
        } else if (!frame && pushed.size() == 1 && ((op == 0x8B && h.modrm == 0xEC) || (op == 0x89 && h.modrm == 0xE5))) {
            frame = true;
        } else if (op == 0x8B && h.modrm_mod == 1 && h.modrm_rm == 5 && frame) {
            holds[h.modrm_reg] = argument(h);
        } else if (op >= 0x50 && op <= 0x57) {
            pushed.push_back(holds[op - 0x50]);
        } else if (op == 0xFF && h.modrm_reg == 6 && frame) {
            pushed.push_back(argument(h));
        } else if (op == 0xE8) {
            const std::size_t n = pushed.size();
            if (n < 3 || pushed[n - 1] != 0 || pushed[n - 2] != 1 || pushed[n - 3] != 2) return 0;
            // The call keeps ebx, esi, edi and ebp; eax, ecx and edx come back changed.
            holds[0] = holds[1] = holds[2] = -1;
            if (StoresThroughOut(image, next, proxy + kLimit, holds, argument)) return 0;
            return PlainStoreWidth(image, image.Through(next + h.imm.imm32));
        } else {
            return 0;
        }
        at = next;
    }
    return 0;
}

int PlainStoreWidth(const Image& image, std::uint32_t proxy) {
    constexpr std::uint32_t kLimit = 0x80;
    std::set<int> widths;
    std::set<std::uint32_t> seen;
    std::vector<std::uint32_t> todo{proxy};
    while (!todo.empty()) {
        std::uint32_t at = todo.back();
        todo.pop_back();
        while (true) {
            if (at < proxy || at >= proxy + kLimit || !image.InCode(at) || !seen.insert(at).second) break;
            hde32s h{};
            const unsigned len = hde32_disasm(image.Ptr(at), &h);
            if (h.flags & F_ERROR) return 0;
            const std::uint32_t next = at + len;
            const std::uint8_t op = h.opcode;
            if (op == 0xC3 || op == 0xC2 || op == 0xCC) break;
            // A tail jump through a pointer ends the proxy: Garry's Mod's
            // m_iObserverMode proxy stores the field, then hands the change on
            // through a vtable (jmp [reg+d]). A jump through a table indexed by
            // a register is a switch whose cases are not followed, so it fails
            // as a call does.
            const bool indexed = h.modrm_rm == 4 && h.sib_index != 4;
            if (op == 0xFF && h.modrm_reg == 4 && h.modrm_mod != 3 && !indexed) break;
            if (op == 0xE8 || (op == 0xFF && h.modrm_reg >= 2 && h.modrm_reg <= 5)) return 0;
            if (op == 0xE9 || op == 0xEB) {
                todo.push_back(op == 0xE9 ? next + h.imm.imm32 : next + static_cast<std::int8_t>(h.imm.imm8));
                break;
            }
            if ((op >= 0x70 && op <= 0x7F) || op == 0xE3) todo.push_back(next + static_cast<std::int8_t>(h.imm.imm8));
            else if (op == 0x0F && h.opcode2 >= 0x80 && h.opcode2 <= 0x8F) todo.push_back(next + h.imm.imm32);
            const bool store = op == 0x88 || op == 0x89 || op == 0xC6 || op == 0xC7;
            if (store && h.modrm_mod != 3) {
                // Spills to the stack and writes to a global are not the field.
                const int base = h.modrm_rm == 4 ? h.sib_base : h.modrm_rm;
                const bool absolute = h.modrm_mod == 0 && base == 5;
                const bool stack = !absolute && (base == 4 || base == 5);
                if (!absolute && !stack) widths.insert(op == 0x88 || op == 0xC6 ? 1 : (h.flags & F_PREFIX_66) ? 2 : 4);
            }
            at = next;
        }
    }
    return widths.size() == 1 ? *widths.begin() : 0;
}

#else

using x64::Decode;
using x64::Insn;

constexpr int kRcx = 1, kRdx = 2, kRsp = 4, kRbp = 5, kR8 = 8;

bool Volatile(int reg) { return reg <= 2 || (reg >= 8 && reg <= 11); }

bool Store(const Insn& i) { return (i.opcode == 0x88 || i.opcode == 0x89 || i.opcode == 0xC6 || i.opcode == 0xC7) && i.Memory(); }

// A store into the field, not a spill to the frame or a write to a global.
bool FieldStore(const Insn& i) { return Store(i) && i.base != Insn::kRip && i.base != kRsp && i.base != kRbp && i.base != Insn::kNone; }

int PlainStoreWidth(const Image& image, Va proxy) {
    constexpr Va kLimit = 0x80;
    std::set<int> widths;
    std::set<Va> seen;
    std::vector<Va> todo{proxy};
    while (!todo.empty()) {
        Va at = todo.back();
        todo.pop_back();
        while (at >= proxy && at < proxy + kLimit && image.InCode(at) && seen.insert(at).second) {
            const Insn i = Decode(image, at);
            const std::uint8_t op = i.opcode;
            if (op == 0xC3 || op == 0xC2 || op == 0xCC) break;
            // A tail jump through a pointer ends the proxy, as in the 32-bit
            // build; through a table indexed by a register it is a switch.
            if (op == 0xFF && i.reg == 4 && i.Memory() && i.index < 0) break;
            if (op == 0xE8 || (op == 0xFF && i.reg >= 2 && i.reg <= 5)) return 0;
            if (op == 0xE9 || op == 0xEB) {
                todo.push_back(i.next + static_cast<Va>(i.imm));
                break;
            }
            if ((op >= 0x70 && op <= 0x7F) || (op == 0x0F && i.opcode2 >= 0x80 && i.opcode2 <= 0x8F))
                todo.push_back(i.next + static_cast<Va>(i.imm));
            if (FieldStore(i)) widths.insert(i.Width());
            at = i.next;
        }
    }
    return widths.size() == 1 ? *widths.begin() : 0;
}

// A proxy that calls another with its own pData, pStruct and pOut: before its
// first call it only saves registers, makes its frame and copies the
// arguments to registers the call keeps, leaving rcx, rdx and r8 as they
// came. After the call, a store through a copy of pOut on the straight run
// (which could be of another width) makes it no forward.
int ForwardedWidth(const Image& image, Va proxy) {
    constexpr Va kLimit = 0x40;
    std::set<int> outs{kR8};  // registers holding pOut
    for (Va at = proxy; at < proxy + kLimit && image.InCode(at);) {
        const Insn i = Decode(image, at);
        const std::uint8_t op = i.opcode;
        at = i.next;
        if (op >= 0x50 && op <= 0x57) continue;  // push
        if (op == 0x83 && i.mod == 3 && i.rm == kRsp && i.reg == 5) continue;  // sub rsp, n
        if (op == 0x89 && i.Memory() && i.base == kRsp && i.index < 0) continue;  // a register saved to the home slots
        if (op == 0x8B && i.rexW && i.mod == 3 && !Volatile(i.reg) && (i.rm == kRcx || i.rm == kRdx || i.rm == kR8)) {
            if (i.rm == kR8) outs.insert(i.reg);
            continue;
        }
        if (op != 0xE8) return 0;
        for (int r = 0; r < 16; ++r)
            if (Volatile(r)) outs.erase(r);
        for (Va after = at; after < proxy + kLimit && image.InCode(after);) {
            const Insn j = Decode(image, after);
            if (j.opcode == 0xC3 || j.opcode == 0xE9 || j.opcode == 0xEB || (j.opcode == 0xFF && j.reg == 4)) break;
            if (Store(j) && outs.count(j.base)) return 0;
            after = j.next;
        }
        return PlainStoreWidth(image, image.Through(at + static_cast<Va>(i.imm)));
    }
    return 0;
}

#endif

}  // namespace

int StoreWidth(const Image& image, Va proxy) {
    proxy = image.Through(proxy);
    if (const int forwarded = ForwardedWidth(image, proxy)) return forwarded;
    return PlainStoreWidth(image, proxy);
}

#ifdef _WIN64
int StoreWidthPastCalls(const Image&, Va) { return 0; }
#else
int StoreWidthPastCalls(const Image& image, Va entry) {
    constexpr std::uint32_t kLimit = 0x80;
    const std::uint32_t proxy = image.Through(entry);
    // push ebp; mov ebp, esp
    if (!image.InCode(proxy) || std::memcmp(image.Ptr(proxy), "\x55\x8B\xEC", 3) != 0) return 0;
    struct Run {
        std::uint32_t at;
        unsigned out;  // the registers that hold pOut, a bit each
    };
    std::set<int> widths;
    std::set<std::pair<std::uint32_t, unsigned>> seen;
    std::vector<Run> todo{{proxy + 3, 0}};
    while (!todo.empty()) {
        Run run = todo.back();
        todo.pop_back();
        while (seen.insert({run.at, run.out}).second) {
            if (run.at < proxy || run.at >= proxy + kLimit || !image.InCode(run.at)) return 0;
            hde32s h{};
            const unsigned len = hde32_disasm(image.Ptr(run.at), &h);
            if (h.flags & F_ERROR) return 0;
            const std::uint32_t next = run.at + len;
            const std::uint8_t op = h.opcode;
            if (op == 0xC3) break;
            const bool memory = (h.flags & F_MODRM) && h.modrm_mod != 3;
            const bool isOut = memory && h.modrm_mod == 1 && h.modrm_rm == 5 && h.disp.disp8 == 0x10;
            const unsigned reg = 1u << h.modrm_reg;
            if (op == 0xE9 || op == 0xEB) {
                run.at = op == 0xE9 ? next + h.imm.imm32 : next + static_cast<std::int8_t>(h.imm.imm8);
                continue;
            }
            if (op >= 0x70 && op <= 0x7F) {
                todo.push_back({next + static_cast<std::int8_t>(h.imm.imm8), run.out});
            } else if (op >= 0x50 && op <= 0x57) {
                if (run.out & (1u << (op - 0x50))) return 0;
            } else if (op >= 0x58 && op <= 0x5F) {
                run.out &= ~(1u << (op - 0x58));
            } else if (op == 0xE8 || (op == 0xFF && h.modrm_reg == 2)) {
                run.out &= ~7u;  // eax, ecx and edx come back changed
            } else if (op == 0x88 || op == 0x89 || op == 0xC6 || op == 0xC7) {
                if (!memory || h.modrm_mod != 0 || h.modrm_rm == 4 || h.modrm_rm == 5 || !(run.out & (1u << h.modrm_rm))) return 0;
                if (op == 0x89 && (run.out & reg)) return 0;
                widths.insert(op == 0x88 || op == 0xC6 ? 1 : (h.flags & F_PREFIX_66) ? 2 : 4);
            } else if (op == 0x8B) {
                if (isOut) run.out |= reg;
                else if (!memory && (run.out & (1u << h.modrm_rm))) return 0;
                else run.out &= ~reg;
            } else if (op == 0x8D) {
                run.out &= ~reg;
            } else if (op != 0x83 && op != 0x81 && op != 0x3B && op != 0x39 && op != 0x85) {
                return 0;
            } else if (op == 0x83 || op == 0x81) {
                if (h.modrm_reg != 7) return 0;  // anything but cmp
            }
            run.at = next;
        }
    }
    return widths.size() == 1 ? *widths.begin() : 0;
}
#endif

}  // namespace uht::source
