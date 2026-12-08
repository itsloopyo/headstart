// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "kind_switch.h"

#include <cstdio>
#include <cstring>
#include <stdexcept>
#include <string>

namespace uht::red::kind_switch {
namespace {

std::string Hex(std::uint32_t v) {
    char b[16];
    std::snprintf(b, sizeof b, "0x%X", v);
    return b;
}

std::int32_t I32(const std::uint8_t* p) {
    std::int32_t v;
    std::memcpy(&v, p, sizeof v);
    return v;
}

// Where the chain sends `kind`: the RVA of the name it loads into rdx.
std::uint32_t Walk(const std::uint8_t* code, std::size_t size, std::uint32_t rva, std::size_t from, std::uint8_t kind) {
    std::uint32_t ecx = kind;
    const std::uint8_t al = kind;
    bool zf = false, cf = false;
    std::size_t at = from;
    for (int steps = 0; steps < 256; ++steps) {
        if (at + 7 > size) throw std::runtime_error("the kind switch runs past its function at " + Hex(rva + static_cast<std::uint32_t>(at)));
        const std::uint8_t* p = code + at;
        const auto jump = [&](bool taken, std::size_t len, std::int32_t rel) { at = taken ? at + len + rel : at + len; };
        if (p[0] == 0x48 && p[1] == 0x8D && p[2] == 0x15) return rva + static_cast<std::uint32_t>(at + 7) + I32(p + 3);
        if ((p[0] == 0x83 || p[0] == 0x81) && (p[1] == 0xF9 || p[1] == 0xE9)) {
            const std::uint32_t imm = p[0] == 0x83 ? static_cast<std::uint32_t>(static_cast<std::int8_t>(p[2]))
                                                   : static_cast<std::uint32_t>(I32(p + 2));
            cf = ecx < imm;
            if (p[1] == 0xE9) ecx -= imm;
            zf = p[1] == 0xE9 ? ecx == 0 : ecx == imm;
            at += p[0] == 0x83 ? 3 : 6;
        } else if (p[0] == 0x84 && p[1] == 0xC0) {
            zf = al == 0, cf = false, at += 2;
        } else if (p[0] == 0x85 && p[1] == 0xC9) {
            zf = ecx == 0, cf = false, at += 2;
        } else if (p[0] >= 0x72 && p[0] <= 0x77) {
            const bool take[] = {cf, !cf, zf, !zf, cf || zf, !cf && !zf};
            jump(take[p[0] - 0x72], 2, static_cast<std::int8_t>(p[1]));
        } else if (p[0] == 0x0F && p[1] >= 0x82 && p[1] <= 0x87) {
            const bool take[] = {cf, !cf, zf, !zf, cf || zf, !cf && !zf};
            jump(take[p[1] - 0x82], 6, I32(p + 2));
        } else if (p[0] == 0xEB) {
            jump(true, 2, static_cast<std::int8_t>(p[1]));
        } else if (p[0] == 0xE9) {
            jump(true, 5, I32(p + 1));
        } else {
            throw std::runtime_error("the kind switch has an instruction it was not seen with at " + Hex(rva + static_cast<std::uint32_t>(at)));
        }
        if (at >= size) throw std::runtime_error("the kind switch jumps out of its function");
    }
    throw std::runtime_error("the kind switch does not reach a name for kind " + std::to_string(kind));
}

}  // namespace

KindSwitch Read(const std::uint8_t* code, std::size_t size, std::uint32_t rva) {
    KindSwitch out;
    // The kind getter's call comes first: mov rax, [rcx], then call [rax + slot].
    std::size_t at = 0;
    bool vtable = false;
    for (; at + 3 <= size && at < 0x20; ++at) {
        if (code[at] == 0x48 && code[at + 1] == 0x8B && code[at + 2] == 0x01) vtable = true;
        if (vtable && code[at] == 0xFF && code[at + 1] == 0x50) {
            out.slot = code[at + 2], at += 3;
            break;
        }
        if (vtable && code[at] == 0xFF && code[at + 1] == 0x90 && at + 6 <= size) {
            out.slot = static_cast<std::uint32_t>(I32(code + at + 2)), at += 6;
            break;
        }
    }
    if (out.slot == 0) throw std::runtime_error("the kind switch makes no call through the type's vtable first");
    if (at + 3 > size || code[at] != 0x0F || code[at + 1] != 0xB6 || code[at + 2] != 0xC8)
        throw std::runtime_error("the kind switch does not widen the kind (movzx ecx, al) after the call");
    at += 3;
    for (int kind = 0; kind < 256; ++kind) out.names[static_cast<std::uint8_t>(kind)] = Walk(code, size, rva, at, static_cast<std::uint8_t>(kind));
    return out;
}

}  // namespace uht::red::kind_switch
