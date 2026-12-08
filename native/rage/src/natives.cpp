// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "natives.h"

#include <algorithm>
#include <cstddef>
#include <map>
#include <stdexcept>

#include "image_scan.h"

namespace uht::rage {

std::optional<NativeTable> FindNatives(std::uintptr_t imageBase, std::size_t imageSize, std::size_t minCount,
                                       std::string& why) {
    // lea rdx,[rip+d32] (48 8D 15) at -7, mov rcx,imm64 (48 B9) at 0, then call
    // rel32 (E8) at +10, or for a registration function's last native its
    // epilogue (add rsp,imm8; pops) and jmp rel32 (E9).
    constexpr std::size_t kTail = 16;
    std::map<std::uintptr_t, std::unordered_map<std::uint64_t, std::uintptr_t>> byTarget;
    ForEachReadable(imageBase, imageSize, [&](const std::uint8_t* p, std::size_t n) {
        for (std::size_t i = 7; i + 10 + kTail <= n; ++i) {
            if (p[i] != 0x48 || p[i + 1] != 0xB9) continue;
            if (p[i - 7] != 0x48 || p[i - 6] != 0x8D || p[i - 5] != 0x15) continue;
            std::size_t q = i + 10;
            if (p[q] != 0xE8) {
                if (p[q] != 0x48 || p[q + 1] != 0x83 || p[q + 2] != 0xC4) continue;
                q += 4;
                while (q + 5 <= n) {
                    if (p[q] >= 0x58 && p[q] <= 0x5F) ++q;
                    else if (p[q] == 0x41 && p[q + 1] >= 0x58 && p[q + 1] <= 0x5F) q += 2;
                    else break;
                }
                if (q + 5 > n || p[q] != 0xE9) continue;
            }
            std::uint64_t hash;
            std::memcpy(&hash, p + i + 2, 8);
            const auto at = reinterpret_cast<std::uintptr_t>(p + i);
            const std::uintptr_t handler = at + Rel32(p + i - 4);
            const std::uintptr_t target = reinterpret_cast<std::uintptr_t>(p + q) + 5 + Rel32(p + q + 1);
            byTarget[target].emplace(hash, handler);
        }
    });
    const auto best = std::max_element(byTarget.begin(), byTarget.end(),
                                       [](const auto& a, const auto& b) { return a.second.size() < b.second.size(); });
    if (best == byTarget.end() || best->second.size() < minCount) {
        why = "the registration code has " + std::to_string(best == byTarget.end() ? 0 : best->second.size()) +
              " natives behind one call, fewer than " + std::to_string(minCount) + " (not loaded yet?)";
        return std::nullopt;
    }
    return NativeTable{best->first, std::move(best->second)};
}

std::uint64_t IntArg(std::int64_t v) { return static_cast<std::uint64_t>(v); }

std::uint64_t FloatArg(float v) {
    std::uint32_t bits;
    std::memcpy(&bits, &v, 4);
    return bits;
}

std::uint64_t CallNoArgs(std::uintptr_t handler) { return Call(handler, {}); }

std::uint32_t ReadNativeLow(std::uintptr_t handler) { return static_cast<std::uint32_t>(CallNoArgs(handler)); }

std::uint64_t Call(std::uintptr_t handler, std::initializer_list<std::uint64_t> args) {
    // A native that hands back a Vector3 through a pointer argument writes it
    // into the context's own space (four floats a vector) and records where it
    // goes; the caller copies it there afterwards, three floats in 8-byte slots.
    struct alignas(16) Context {
        void* result;
        std::uint32_t argCount;
        std::uint32_t pad0;
        void* args;
        std::uint32_t dataCount;
        std::uint32_t pad1;
        float* vectorOut[4];
        float vectorSpace[4][4];
        std::uint8_t spare[0x80];
    };
    static_assert(offsetof(Context, vectorOut) == 0x20 && offsetof(Context, vectorSpace) == 0x40);
    constexpr std::size_t kMaxArgs = 16;
    if (args.size() > kMaxArgs) throw std::invalid_argument("a native call takes at most 16 argument slots");
    std::uint64_t result[4] = {};
    std::uint64_t slots[kMaxArgs] = {};
    std::copy(args.begin(), args.end(), slots);
    Context ctx{};
    ctx.result = result;
    ctx.args = slots;
    ctx.argCount = static_cast<std::uint32_t>(args.size());
    reinterpret_cast<void (*)(Context*)>(handler)(&ctx);
    if (ctx.dataCount > 4) throw std::runtime_error("a native recorded more than four Vector3 results");
    for (std::uint32_t i = 0; i < ctx.dataCount; ++i)
        for (int k = 0; k < 3; ++k) ctx.vectorOut[i][k * 2] = ctx.vectorSpace[i][k];
    return result[0];
}

}  // namespace uht::rage
