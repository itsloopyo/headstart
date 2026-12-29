// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <Windows.h>

#include <cstdint>
#include <cstring>
#include <initializer_list>
#include <stdexcept>
#include <string>
#include <vector>

// The engine was built as a whole, so its own code may count on a function to leave alone a register that any function may write.
// What reads the fog on a thing in Kingdom Come: Deliverance II is called so: 0x575FE0 has r10 and r11 from before the call. An
// ordinary detour writes them. This goes in front of one, and puts back everything but rax.
namespace uht::cry {

// Code that calls `function`, which may not throw. Never let go: a thread may be in it.
inline void* KeepingRegisters(void* function) {
    constexpr std::uint8_t kXmms = 6, kFrame = 0x88, kFirst = 0x20;
    std::vector<std::uint8_t> c;
    const auto put = [&c](std::initializer_list<int> bytes) { for (const int b : bytes) c.push_back(static_cast<std::uint8_t>(b)); };
    put({0x51, 0x52, 0x41, 0x50, 0x41, 0x51, 0x41, 0x52, 0x41, 0x53});                                // push rcx, rdx, r8 to r11
    put({0x48, 0x81, 0xEC, kFrame, 0, 0, 0});                                                         // sub rsp, kFrame
    for (int x = 0; x < kXmms; ++x) put({0x0F, 0x29, 0x44 | x << 3, 0x24, kFirst + 16 * x});  // movaps [rsp+..], xmm0 to xmm5
    put({0xFF, 0x15, 0, 0, 0, 0});                                                                    // call [function]
    const std::size_t called = c.size();
    for (int x = 0; x < kXmms; ++x) put({0x0F, 0x28, 0x44 | x << 3, 0x24, kFirst + 16 * x});  // movaps xmm0 to xmm5, [rsp+..]
    put({0x48, 0x81, 0xC4, kFrame, 0, 0, 0});                                                         // add rsp, kFrame
    put({0x41, 0x5B, 0x41, 0x5A, 0x41, 0x59, 0x41, 0x58, 0x5A, 0x59, 0xC3});                          // pop r11 to r8, rdx, rcx; ret
    c.resize((c.size() + 7) & ~std::size_t{7}, 0xCC);
    const auto rel = static_cast<std::int32_t>(c.size() - called);
    std::memcpy(c.data() + called - 4, &rel, 4);
    c.resize(c.size() + 8);
    std::memcpy(c.data() + c.size() - 8, &function, 8);

    void* const at = VirtualAlloc(nullptr, c.size(), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (!at) throw std::runtime_error("VirtualAlloc for a detour failed (" + std::to_string(GetLastError()) + ")");
    std::memcpy(at, c.data(), c.size());
    DWORD old = 0;
    if (!VirtualProtect(at, c.size(), PAGE_EXECUTE_READ, &old)) throw std::runtime_error("VirtualProtect for a detour failed (" + std::to_string(GetLastError()) + ")");
    FlushInstructionCache(GetCurrentProcess(), at, c.size());
    return at;
}

}  // namespace uht::cry
