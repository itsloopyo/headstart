// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "iv_natives.h"

#include <algorithm>
#include <cstring>
#include <map>
#include <stdexcept>

#include "image_scan.h"

namespace uht::rage::iv {
namespace {

// What the calls to one registration function hand it.
struct Calls {
    std::unordered_map<std::uint32_t, std::uintptr_t> direct;  // hash -> the pushed address
    std::unordered_map<std::uint32_t, std::uintptr_t> cells;   // hash -> the handler stored in the pushed cell
};
using ByTarget = std::map<std::uintptr_t, Calls>;

// How far before the pushes Max Payne 3 stores the handler in its cell (10 to
// 14 bytes in 1.0.0.x, with a test of the cell's guard between).
constexpr std::size_t kCellStoreReach = 0x30;

// push imm32 (68) handler or cell, push imm32 (68) hash, call rel32 (E8), with
// every address as the loaded image has it (`at` is where p[0] sits); for a
// cell, the mov dword [cell + 4], imm32 (C7 05) before it.
void Scan(const std::uint8_t* p, std::size_t n, std::uintptr_t at, std::uintptr_t imageBase, std::size_t imageSize,
          ByTarget& byTarget) {
    for (std::size_t i = 0; i + 15 <= n; ++i) {
        if (p[i] != 0x68 || p[i + 5] != 0x68 || p[i + 10] != 0xE8) continue;
        std::uint32_t pushed, hash;
        std::memcpy(&pushed, p + i + 1, 4);
        std::memcpy(&hash, p + i + 6, 4);
        if (pushed < imageBase || pushed >= imageBase + imageSize) continue;
        const std::uintptr_t target = at + i + 15 + static_cast<std::uintptr_t>(Rel32(p + i + 11));
        Calls& calls = byTarget[target];
        calls.direct.emplace(hash, pushed);
        const std::uint32_t slot = pushed + 4;
        for (std::size_t back = 10; back <= kCellStoreReach && back <= i; ++back) {
            const std::uint8_t* q = p + i - back;
            if (q[0] == 0xC7 && q[1] == 0x05 && U32(q + 2) == slot) {
                const std::uint32_t handler = U32(q + 6);
                if (handler >= imageBase && handler < imageBase + imageSize) calls.cells.emplace(hash, handler);
                break;
            }
        }
    }
}

std::optional<NativeTable> Best(ByTarget& byTarget, std::size_t minCount, std::string& why) {
    const auto best = std::max_element(byTarget.begin(), byTarget.end(),
                                       [](const auto& a, const auto& b) { return a.second.direct.size() < b.second.direct.size(); });
    if (best == byTarget.end() || best->second.direct.size() < minCount) {
        why = "the registration code has " + std::to_string(best == byTarget.end() ? 0 : best->second.direct.size()) +
              " natives behind one call, fewer than " + std::to_string(minCount) + " (not loaded yet?)";
        return std::nullopt;
    }
    Calls& calls = best->second;
    if (calls.cells.empty()) return NativeTable{best->first, Registration::Direct, std::move(calls.direct)};
    if (calls.cells.size() == calls.direct.size())
        return NativeTable{best->first, Registration::Cell, std::move(calls.cells)};
    // A table read half as cells and half as handlers would call data.
    throw std::runtime_error("natives: the registration code stores a handler in the cell of " +
                             std::to_string(calls.cells.size()) + " of its " + std::to_string(calls.direct.size()) +
                             " natives, neither none nor all");
}

}  // namespace

std::optional<NativeTable> FindNatives(std::uintptr_t imageBase, std::size_t imageSize, std::size_t minCount,
                                       std::string& why) {
    ByTarget byTarget;
    ForEachReadable(imageBase, imageSize, [&](const std::uint8_t* p, std::size_t n) {
        Scan(p, n, reinterpret_cast<std::uintptr_t>(p), imageBase, imageSize, byTarget);
    });
    return Best(byTarget, minCount, why);
}

std::optional<NativeTable> FindNativesIn(const std::uint8_t* image, std::size_t size, std::uintptr_t imageBase,
                                         std::size_t minCount, std::string& why) {
    ByTarget byTarget;
    Scan(image, size, imageBase, imageBase, size, byTarget);
    return Best(byTarget, minCount, why);
}

std::uint32_t CallNoArgs(std::uintptr_t handler) {
    struct alignas(16) Context {
        void* result;
        std::uint32_t argCount;
        void* args;
        std::uint32_t dataCount;
        std::uint8_t spare[0x80];
    };
    alignas(16) std::uint32_t result[4] = {};
    alignas(16) std::uint32_t none[4] = {};
    Context ctx{};
    ctx.result = result;
    ctx.args = none;
    reinterpret_cast<void(__cdecl*)(Context*)>(handler)(&ctx);
    return result[0];
}

std::uint32_t CallNoArgsCell(std::uintptr_t handler) {
    struct alignas(16) Context {
        std::uint32_t spare0;
        void* result;
        std::uint32_t argCount;
        void* args;
        std::uint8_t spare[0x80];
    };
    alignas(16) std::uint32_t result[4] = {};
    alignas(16) std::uint32_t none[4] = {};
    Context ctx{};
    ctx.result = result;
    ctx.args = none;
    reinterpret_cast<void(__cdecl*)(Context*)>(handler)(&ctx);
    return result[0];
}

NativeReader ReaderFor(Registration r) { return r == Registration::Cell ? &CallNoArgsCell : &CallNoArgs; }

}  // namespace uht::rage::iv
