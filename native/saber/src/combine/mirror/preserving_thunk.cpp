// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "combine/mirror/preserving_thunk.h"

#include <windows.h>

#include <cstdint>
#include <cstring>
#include <vector>

namespace uht::saber::combine::mirror {

void* MakePreservingThunk(void* detour, bool pass_caller) {
    std::vector<std::uint8_t> c;
    auto put = [&c](std::initializer_list<std::uint8_t> bytes) { c.insert(c.end(), bytes); };

    // Six pushes leave RSP 8 off a 16-byte boundary; 0x88 more realigns it and
    // holds the 32-byte home area and six XMM registers.
    put({0x51, 0x52, 0x41, 0x50, 0x41, 0x51, 0x41, 0x52, 0x41, 0x53});  // push rcx rdx r8 r9 r10 r11
    put({0x48, 0x81, 0xEC, 0x88, 0x00, 0x00, 0x00});                    // sub rsp, 0x88
    for (std::uint8_t x = 0; x < 6; ++x) {                               // movdqu [rsp+0x20+16x], xmmx
        put({0xF3, 0x0F, 0x7F, static_cast<std::uint8_t>(0x44 | (x << 3)), 0x24,
             static_cast<std::uint8_t>(0x20 + 16 * x)});
    }
    if (pass_caller) put({0x4C, 0x8B, 0x84, 0x24, 0xB8, 0x00, 0x00, 0x00});  // mov r8, [rsp+0xB8]
    put({0x48, 0xB8});                                                        // mov rax, detour
    const auto target = reinterpret_cast<std::uint64_t>(detour);
    for (int i = 0; i < 8; ++i) c.push_back(static_cast<std::uint8_t>(target >> (8 * i)));
    put({0xFF, 0xD0});                                                        // call rax
    for (std::uint8_t x = 0; x < 6; ++x) {                                    // movdqu xmmx, [rsp+0x20+16x]
        put({0xF3, 0x0F, 0x6F, static_cast<std::uint8_t>(0x44 | (x << 3)), 0x24,
             static_cast<std::uint8_t>(0x20 + 16 * x)});
    }
    put({0x48, 0x81, 0xC4, 0x88, 0x00, 0x00, 0x00});                    // add rsp, 0x88
    put({0x41, 0x5B, 0x41, 0x5A, 0x41, 0x59, 0x41, 0x58, 0x5A, 0x59});  // pop r11 r10 r9 r8 rdx rcx
    put({0xC3});                                                        // ret

    void* code = VirtualAlloc(nullptr, c.size(), MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE);
    if (code == nullptr) return nullptr;
    std::memcpy(code, c.data(), c.size());
    DWORD old = 0;
    if (!VirtualProtect(code, c.size(), PAGE_EXECUTE_READ, &old)) {
        VirtualFree(code, 0, MEM_RELEASE);
        return nullptr;
    }
    FlushInstructionCache(GetCurrentProcess(), code, c.size());
    return code;
}

}  // namespace uht::saber::combine::mirror
