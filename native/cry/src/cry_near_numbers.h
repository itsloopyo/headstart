// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <Windows.h>

#include <cstdint>
#include <cstring>
#include <stdexcept>
#include <string>

// Numbers of ours for code of the engine's that reads its own by how far they are from the instruction. That distance has 32 bits,
// so ours have to be near that code.
namespace uht::cry::near_numbers {

// A page of zeros that every byte from `code` to `code` + `size` can name. Never let go: the engine's code reads it.
inline void* Page(std::uintptr_t code, std::size_t size) {
    constexpr std::uintptr_t kReach = 0x7FFF0000, kStep = 0x10000;
    const std::uintptr_t end = code + size;
    for (std::uintptr_t at = (end + kStep - 1) & ~(kStep - 1); at + kStep - code < kReach; at += kStep)
        if (void* const page = VirtualAlloc(reinterpret_cast<void*>(at), 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE)) return page;
    for (std::uintptr_t at = (code & ~(kStep - 1)) - kStep; at > kStep && end - at < kReach; at -= kStep)
        if (void* const page = VirtualAlloc(reinterpret_cast<void*>(at), 0x1000, MEM_COMMIT | MEM_RESERVE, PAGE_READWRITE)) return page;
    throw std::runtime_error("no memory is free near the engine's code");
}

// `distance` is the last four bytes of an instruction, which from now on names `number`. Only the thread that runs that code may
// do it, as no other one can then be halfway through the instruction.
inline void Name(void* distance, const void* number) {
    const std::intptr_t far_ = reinterpret_cast<std::intptr_t>(number) - (reinterpret_cast<std::intptr_t>(distance) + 4);
    const auto rel = static_cast<std::int32_t>(far_);
    if (rel != far_) throw std::runtime_error("a number is too far from the code that is to read it");
    DWORD old = 0;
    if (!VirtualProtect(distance, 4, PAGE_EXECUTE_READWRITE, &old)) throw std::runtime_error("VirtualProtect for the engine's code failed (" + std::to_string(GetLastError()) + ")");
    std::memcpy(distance, &rel, 4);
    VirtualProtect(distance, 4, old, &old);
    FlushInstructionCache(GetCurrentProcess(), distance, 4);
}

}  // namespace uht::cry::near_numbers
