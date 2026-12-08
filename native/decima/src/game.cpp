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

}  // namespace

void Init(std::uintptr_t imageBase) { g_base = imageBase; }

std::uintptr_t At(std::uint32_t rva) { return g_base + rva; }

std::optional<std::uint8_t> SetBits(std::uintptr_t at, std::uint8_t mask, bool on) {
    __try {
        auto* b = reinterpret_cast<volatile char*>(at);
        return static_cast<std::uint8_t>(on ? _InterlockedOr8(b, static_cast<char>(mask)) : _InterlockedAnd8(b, static_cast<char>(~mask)));
    } __except (cameraunlock::memory::MemoryFaultFilter(GetExceptionInformation())) {
        return std::nullopt;
    }
}

}  // namespace uht::decima::game
