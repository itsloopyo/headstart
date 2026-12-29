// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <Windows.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>

// What the renderer's answer for its screen is detoured to. That function writes rax alone and its callers count on it: 0xC18E74 of
// Kingdom Come: Deliverance II reads the rdx and r8 it had before the call. An ordinary detour may write both, and crashed the
// game (2026-12-29). So this one is written out, and writes rax alone as well.
namespace uht::cry {

struct ScreenStub {
    // The function's own way on, which the hook fills in.
    void* original = nullptr;
    // Answered with on the thread below, and nowhere else.
    std::atomic<const void*> screen{nullptr};
    std::atomic<std::uint32_t> thread{0};
};

// Where the code is, and what it goes by a page further on. Never let go: a thread may be in it.
struct ScreenDetour {
    void* code = nullptr;
    ScreenStub* data = nullptr;

    static ScreenDetour Make() {
        constexpr std::uint32_t kPage = 0x1000;
        std::array<std::uint8_t, 31> c{
            0x65, 0x48, 0x8B, 0x04, 0x25, 0x48, 0, 0, 0,  // mov rax, gs:[0x48]: this thread's id
            0x3B, 0x05, 0, 0, 0, 0,                       // cmp eax, [thread]
            0x75, 0x08,                                   // jne to the last one
            0x48, 0x8B, 0x05, 0, 0, 0, 0,                 // mov rax, [screen]
            0xC3,                                         // ret
            0xFF, 0x25, 0, 0, 0, 0};                      // jmp [original]
        const auto point = [&c](std::size_t at, std::size_t field) {
            const std::uint32_t rel = kPage + static_cast<std::uint32_t>(field) - static_cast<std::uint32_t>(at + 4);
            std::memcpy(c.data() + at, &rel, 4);
        };
        point(11, offsetof(ScreenStub, thread));
        point(20, offsetof(ScreenStub, screen));
        point(27, offsetof(ScreenStub, original));
        auto* const at = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, 2 * kPage, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE));
        if (!at) throw std::runtime_error("VirtualAlloc for the screen's detour failed (" + std::to_string(GetLastError()) + ")");
        std::memcpy(at, c.data(), c.size());
        DWORD old = 0;
        if (!VirtualProtect(at, kPage, PAGE_EXECUTE_READ, &old))
            throw std::runtime_error("VirtualProtect for the screen's detour failed (" + std::to_string(GetLastError()) + ")");
        FlushInstructionCache(GetCurrentProcess(), at, c.size());
        return {at, new (at + kPage) ScreenStub};
    }
};

}  // namespace uht::cry
