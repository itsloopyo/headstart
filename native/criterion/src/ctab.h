// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

// A compiled Direct3D 9 shader's constant table (the CTAB comment block the
// HLSL compiler writes after the version token): each constant's name and the
// registers it takes. Burnout Paradise's shaders all carry one (read from its
// ShaderCache, 2026-11-05), so the backend names a shader's camera constants
// from it, the register differing from shader to shader.
namespace uht::criterion::ctab {

// D3DXREGISTER_SET: only float4 registers carry matrices.
inline constexpr std::uint16_t kFloat4 = 2;

struct Constant {
    std::string name;
    std::uint16_t set = 0;
    std::uint16_t reg = 0;
    std::uint16_t count = 0;
};

// The constants of the shader `code` (`bytes` long). Empty when it has no
// table; a table that runs past the code or names past it ends the read there.
inline std::vector<Constant> Read(const void* code, std::size_t bytes) {
    std::vector<Constant> out;
    const auto* b = static_cast<const unsigned char*>(code);
    const auto u32 = [&](std::size_t at) {
        std::uint32_t v;
        std::memcpy(&v, b + at, 4);
        return v;
    };
    const auto u16 = [&](std::size_t at) {
        std::uint16_t v;
        std::memcpy(&v, b + at, 2);
        return v;
    };
    std::size_t at = 4;  // past the version token
    while (at + 8 <= bytes) {
        const std::uint32_t token = u32(at);
        if ((token & 0xFFFF) != 0xFFFE) break;  // comments come first; the first instruction ends them
        const std::size_t length = static_cast<std::size_t>(token >> 16) * 4;
        const std::size_t body = at + 4;
        if (body + length > bytes) break;
        if (length >= 4 + 28 && std::memcmp(b + body, "CTAB", 4) == 0) {
            const std::size_t t = body + 4;  // offsets in the table count from here
            const std::size_t size = length - 4;
            const std::uint32_t count = u32(t + 12);
            const std::uint32_t info = u32(t + 16);
            // A table that claims more entries than it holds is read no further.
            if (info > size || count > (size - info) / 20) return out;
            for (std::uint32_t i = 0; i < count; ++i) {
                const std::size_t c = info + static_cast<std::size_t>(i) * 20;
                if (c + 20 > size) break;
                const std::uint32_t name = u32(t + c);
                if (name >= size) break;
                const char* text = reinterpret_cast<const char*>(b + t + name);
                const std::size_t room = size - name;
                const std::size_t n = strnlen(text, room);
                if (n == room) break;
                out.push_back({std::string(text, n), u16(t + c + 4), u16(t + c + 6), u16(t + c + 8)});
            }
            return out;
        }
        at = body + length;
    }
    return out;
}

}  // namespace uht::criterion::ctab
