// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "dunia_sights.h"

#include <Windows.h>

#include <atomic>
#include <cstdint>
#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/hooks/hw_breakpoint.h>
#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/logging/log_limit.h>


namespace uht::duniasights {

#if defined(_WIN64)
namespace {

namespace log = ::cameraunlock::logging;

// The pick takes the component in rcx; the other three argument registers are
// handed on as they came, and what it leaves in rax is handed back.
using PickFn = std::uintptr_t (*)(void* component, void* a, void* b, void* c);
using PawnFn = std::uintptr_t (*)(void* component);

// The pick not run for this long: the sights count as down.
constexpr ULONGLONG kFreshMs = 250;

struct State {
    PickFn pick = nullptr;
    PawnFn pawn = nullptr;
    std::uint32_t holder = 0, offset = 0, at = 0;
    std::atomic<bool> up{false};
    std::atomic<ULONGLONG> seen{0};
    log::LogLimit logs{16};
};

State g;

void Note(bool up) {
    if (g.up.exchange(up) != up) {
        if (const char* tail = g.logs.Take()) log::Line("ads: the sights are %s%s", up ? "up" : "down", tail);
    }
    g.seen.store(GetTickCount64(), std::memory_order_relaxed);
}

void OnTest(CONTEXT& context) { Note(reinterpret_cast<const std::uint8_t*>(context.Rax)[g.at] != 0); }

std::uintptr_t PickDetour(void* component, void* a, void* b, void* c) {
    const std::uintptr_t r = g.pick(component, a, b, c);
    if (const std::uintptr_t pawn = g.pawn(component)) {
        // The block, as the accessor the pick calls makes it, read with no
        // weapon in hand too: the object that holds it may then be missing.
        const std::uintptr_t holder = *reinterpret_cast<const std::uintptr_t*>(pawn + g.holder);
        Note(holder && reinterpret_cast<const std::uint8_t*>(holder + g.offset)[g.at] != 0);
    }
    return r;
}

}  // namespace

void Install(const dunia::sights::Pick& pick, bool breakpoint) {
    g.at = pick.at;
    if (breakpoint) {
        ::cameraunlock::hooks::hw_breakpoint::Set(2, pick.test, &OnTest);
        log::Line("ads: a breakpoint on the eye offset's pick reads byte +0x%x of the pawn's block", pick.at);
        return;
    }
    g.pawn = reinterpret_cast<PawnFn>(pick.pawn);
    g.holder = pick.holder;
    g.offset = pick.offset;
    cameraunlock::hooks::InstallHookOrThrow(pick.function, &PickDetour, &g.pick, "the eye offset's pick");
    log::Line("ads: byte +0x%x of the pawn's block is read after each pick of the eye's offset", pick.at);
}

bool SightsUp() { return g.up.load(std::memory_order_relaxed) && GetTickCount64() - g.seen.load(std::memory_order_relaxed) <= kFreshMs; }
#endif

}  // namespace uht::duniasights
