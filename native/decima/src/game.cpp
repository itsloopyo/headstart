// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "game.h"

#include <Windows.h>
#include <intrin.h>

#include <cstring>

#include <cameraunlock/memory/safe_memory.h>

namespace uht::decima::game {
namespace {

std::uintptr_t g_base = 0;

#if defined(__clang__)
// The clang-cl build guards only the real calls a __try makes (safe_memory.h), and _Interlocked*
// is an intrinsic, so SetBits makes the update in this function, reached through a pointer clang
// cannot see through. MSVC guards the whole block and keeps the inline form.
char UpdateBits(volatile char* b, char mask, bool on) {
    return on ? _InterlockedOr8(b, mask) : _InterlockedAnd8(b, static_cast<char>(~mask));
}
char (*const volatile g_updateBits)(volatile char*, char, bool) = &UpdateBits;
#endif

}  // namespace

void Init(std::uintptr_t imageBase) { g_base = imageBase; }

std::uintptr_t At(std::uint32_t rva) { return g_base + rva; }

std::optional<std::uint8_t> SetBits(std::uintptr_t at, std::uint8_t mask, bool on) {
    __try {
        auto* b = reinterpret_cast<volatile char*>(at);
#if defined(__clang__)
        return static_cast<std::uint8_t>(g_updateBits(b, static_cast<char>(mask), on));
#else
        return static_cast<std::uint8_t>(on ? _InterlockedOr8(b, static_cast<char>(mask)) : _InterlockedAnd8(b, static_cast<char>(~mask)));
#endif
    } __except (cameraunlock::memory::MemoryFaultFilter(GetExceptionInformation())) {
        return std::nullopt;
    }
}

}  // namespace uht::decima::game
