// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "skip.h"

#include <Windows.h>

#include <algorithm>
#include <cstring>
#include <initializer_list>
#include <stdexcept>
#include <string>

#include <cameraunlock/hooks/hook_manager.h>

namespace uht::saber::gs {

void MakeSkip(void* at, const void* to, const std::uint8_t* skip, const char* what) {
    // A hook is refused where what it leads to cannot be run yet, and what this leads back to is known once it is made.
    auto* const page = static_cast<std::uint8_t*>(VirtualAlloc(nullptr, 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_EXECUTE_READWRITE));
    if (!page) throw std::runtime_error("VirtualAlloc failed, error " + std::to_string(GetLastError()));
    void* goOn = nullptr;
    cameraunlock::hooks::CreateHookOrThrow(at, static_cast<void*>(page), &goOn, what);
    std::uint8_t* put = page;
    const auto bytes = [&](std::initializer_list<std::uint8_t> b) { put = std::copy(b.begin(), b.end(), put); };
    const auto address = [&](const void* a) { std::memcpy(put, &a, sizeof a), put += sizeof a; };
    bytes({0x50, 0x48, 0xb8}), address(skip);           // push rax; mov rax, skip
    bytes({0x80, 0x38, 0x00, 0x58, 0x74, 0x0e});        // cmp byte [rax], 0; pop rax; je over the next
    bytes({0xff, 0x25, 0, 0, 0, 0}), address(to);       // jmp to
    bytes({0xff, 0x25, 0, 0, 0, 0}), address(goOn);     // jmp goOn
    DWORD was = 0;
    if (!VirtualProtect(page, 0x1000, PAGE_EXECUTE_READ, &was)) throw std::runtime_error("VirtualProtect failed, error " + std::to_string(GetLastError()));
    FlushInstructionCache(GetCurrentProcess(), page, 0x1000);
}

}  // namespace uht::saber::gs
