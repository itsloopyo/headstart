// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "decode.h"

#include <cstring>

#include "code.h"

namespace uht::maxfx::decode {
namespace {

std::uint32_t U32(const std::uint8_t* p) {
    std::uint32_t v;
    std::memcpy(&v, p, 4);
    return v;
}

}  // namespace

std::optional<std::uint32_t> Position(const std::uint8_t* code, std::size_t size) {
    if (size >= 4 && code[0] == 0x8d && code[1] == 0x41 && code[3] == 0xc3) return code[2];
    if (size >= 7 && code[0] == 0x8d && code[1] == 0x81 && code[6] == 0xc3) return U32(code + 2);
    return std::nullopt;
}

std::optional<std::uint32_t> CameraMember(const std::uint8_t* code, std::size_t size) {
    for (std::size_t i = 0; i + 6 <= size; ++i)
        if (code[i] == 0x8d && code[i + 1] == 0xb7) return U32(code + i + 2);
    return std::nullopt;
}

std::optional<std::uint32_t> Parent(const std::uint8_t* code, std::size_t size) {
    for (std::size_t i = 0; i + 8 <= size; ++i)
        if (code[i] == 0x8b && (code[i + 1] == 0x8e || code[i + 1] == 0x8f) && code[i + 6] == 0x85 && code[i + 7] == 0xc9)
            return U32(code + i + 2);
    return std::nullopt;
}

std::optional<std::uint32_t> Rows(const std::uint8_t* code, std::size_t size, std::uint32_t position) {
    namespace x86 = ::uht::obscure::code;
    constexpr std::uint32_t kRowBytes = 12, kMatrixBytes = 4 * kRowBytes;
    int self = -1;
    std::optional<std::uint32_t> found;
    for (std::size_t i = 0; i < size;) {
        x86::Insn in;
        if (!cameraunlock::memory::DecodeX86(code + i, size - i, static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(code + i)), in) ||
            x86::Ret(in))
            break;
        i += in.len;
        if (self < 0) {
            if (in.opcode == 0x8b && in.mod == 3 && in.rm == x86::kEcx && in.reg != x86::kEsp) self = in.reg;
            continue;
        }
        if (in.opcode != 0x8d || !in.HasMemory() || in.base != self || in.index >= 0) continue;
        const std::int64_t at = in.disp;
        if (at < 0 || at > position || position >= at + kMatrixBytes) continue;
        if (found && *found != at) return std::nullopt;
        found = static_cast<std::uint32_t>(at);
    }
    if (!found || position != *found + 3 * kRowBytes) return std::nullopt;
    return found;
}

std::optional<std::uint32_t> Fov(const std::uint8_t* code, std::size_t size) {
    for (std::size_t i = 0; i + 6 <= size; ++i)
        if ((code[i] == 0xd8 || code[i] == 0xd9) && (code[i + 1] == 0x81 || code[i + 1] == 0x91)) return U32(code + i + 2);
    return std::nullopt;
}

std::optional<std::uint32_t> FrontPlane(const std::uint8_t* code, std::size_t size) {
    for (std::size_t i = 0; i + 6 <= size; ++i) {
        const bool fld = code[i] == 0xd9 && code[i + 1] == 0x81;
        const bool mov = code[i] == 0x8b && (code[i + 1] == 0x81 || code[i + 1] == 0x91);
        if (!fld && !mov) continue;
        const std::uint32_t field = U32(code + i + 2);
        for (std::size_t j = i + 6; j + 6 <= size; ++j)
            if (code[j] == 0x89 && (code[j + 1] == 0x81 || code[j + 1] == 0x91) && U32(code + j + 2) == field) return field;
        return std::nullopt;
    }
    return std::nullopt;
}

const std::uint8_t* FirstCall(const std::uint8_t* code, std::size_t size) {
    namespace x86 = ::uht::obscure::code;
    for (std::size_t i = 0; i < size;) {
        x86::Insn in;
        if (!cameraunlock::memory::DecodeX86(code + i, size - i, static_cast<std::uint32_t>(reinterpret_cast<std::uintptr_t>(code + i)), in) ||
            x86::Ret(in))
            return nullptr;
        if (x86::Call(in)) return reinterpret_cast<const std::uint8_t*>(static_cast<std::uintptr_t>(in.target));
        i += in.len;
    }
    return nullptr;
}

std::optional<Tangents> HalfTangents(const std::uint8_t* code, std::size_t size) {
    for (std::size_t i = 0; i + 2 <= size; ++i) {
        if (code[i] != 0xd9 || code[i + 1] != 0xf2) continue;
        std::optional<std::uint32_t> width;
        for (std::size_t j = i + 2; j + 6 <= size; ++j) {
            if (code[j] != 0xd9) continue;
            const bool fst = code[j + 1] == 0x91, fstp = code[j + 1] == 0x99;
            if (!width && (fst || fstp)) width = U32(code + j + 2);
            else if (width && fstp) return Tangents{*width, U32(code + j + 2)};
        }
        return std::nullopt;
    }
    return std::nullopt;
}

std::optional<Flag> RecalculateFlag(const std::uint8_t* code, std::size_t size) {
    for (std::size_t i = 0; i + 7 <= size; ++i)
        if (code[i] == 0x80 && code[i + 1] == 0x89 && code[i + 6] != 0) return Flag{U32(code + i + 2), code[i + 6]};
    return std::nullopt;
}

std::optional<Screen> ViewportScreen(const std::uint8_t* code, std::size_t size) {
    float found[2];
    int n = 0;
    for (std::size_t i = 0; i + 10 <= size && n < 2; ++i) {
        if (code[i] != 0xc7 || code[i + 1] != 0x05 || U32(code + i + 6) == 0) continue;
        std::memcpy(&found[n], code + i + 6, 4);
        if (!(found[n] >= 1 && found[n] <= 16384)) return std::nullopt;
        ++n;
        i += 9;
    }
    if (n < 2) return std::nullopt;
    return Screen{found[0], found[1]};
}

std::string StaticBoolProblem(const std::string& symbol) {
    if (symbol.size() < 2 || symbol[0] != '?') return "'" + symbol + "' is not a decorated C++ name";
    const auto ends = [&](const char* tail) {
        const std::size_t n = std::strlen(tail);
        return symbol.size() > n && symbol.compare(symbol.size() - n, n, tail) == 0;
    };
    if (!ends("@@SI_NXZ") && !ends("@@SA_NXZ"))
        return "'" + symbol + "' is not a static member that takes nothing and gives a bool (@@SI_NXZ or @@SA_NXZ)";
    return {};
}

std::string ClassName(const std::string& decorated) {
    if (decorated.size() < 7 || (decorated.compare(0, 4, ".?AV") != 0 && decorated.compare(0, 4, ".?AU") != 0) || decorated.compare(decorated.size() - 2, 2, "@@") != 0) return {};
    return decorated.substr(4, decorated.size() - 6);
}

}  // namespace uht::maxfx::decode
