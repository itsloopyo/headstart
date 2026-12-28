// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "process_event_hook.h"

#include <array>
#include <atomic>
#include <stdexcept>
#include <string>
#include <utility>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/hooks/vtable_slot.h>
#include <cameraunlock/logging/file_log.h>

#include "runtime_hooks.h"


namespace uht::process_event {
namespace {

namespace hooks = ::cameraunlock::hooks;
namespace log = ::cameraunlock::logging;

using ProcessEventFn = void(__fastcall*)(std::uintptr_t self, std::uintptr_t function, void* params);
ProcessEventFn g_original = nullptr;
std::uintptr_t g_address = 0;
ByVtables g_byVtables;
std::atomic<bool> g_throughVtables = false;

// ProcessEvent runs for every script call in the game, so a lookup here is a
// handful of compares.
constexpr std::size_t kSlots = 4;
std::array<std::atomic<std::uintptr_t>, kSlots> g_functions{};
std::array<std::atomic<After>, kSlots> g_after{};
std::atomic<std::uintptr_t> g_beforeFunction{0};
std::atomic<BeforeCall> g_before{nullptr};

void __fastcall Detour(std::uintptr_t self, std::uintptr_t function, void* params) {
    if (g_beforeFunction.load(std::memory_order_relaxed) == function && function) g_before.load(std::memory_order_acquire)(self, params);
    g_original(self, function, params);
    for (std::size_t i = 0; i < kSlots; ++i)
        if (g_functions[i].load(std::memory_order_relaxed) == function)
            if (const After after = g_after[i].load(std::memory_order_acquire)) after(self, params);
}

constexpr const char* kNotActors = "ProcessEvent is detoured through vtables, which an actor's events do not go through";

// The detour goes in once. `function` is what it is wanted for.
void Install(std::uintptr_t address, std::uintptr_t function) {
    // The view's callers ask on the game thread, and what is installed after attach on another.
    const std::lock_guard lock(RuntimeHooks());
    if (g_address && g_address != address) throw std::logic_error("ProcessEvent is already detoured at another address");
    if (!g_address) {
        auto& hm = hooks::HookManager::Instance();
        cameraunlock::hooks::InitializeHooksOrThrow();
        void* target = reinterpret_cast<void*>(address);
        const auto created = hm.CreateHook(target, reinterpret_cast<void*>(&Detour), reinterpret_cast<void**>(&g_original));
        if (created == hooks::HookStatus::ErrorMemoryAlloc && g_byVtables.entries) {
            if (g_byVtables.actorEvent(function)) throw std::runtime_error(kNotActors);
            const std::unordered_set<std::uintptr_t> entries = g_byVtables.entries();
            if (entries.empty())
                throw std::runtime_error("no detour on ProcessEvent: MinHook found no memory near it and no vtable holds it");
            g_original = reinterpret_cast<ProcessEventFn>(address);
            // A failure part way leaves the entries written so far on the detour, which calls the original.
            for (const std::uintptr_t entry : entries) hooks::SwapSlot(reinterpret_cast<void**>(entry), reinterpret_cast<void*>(&Detour), "ProcessEvent");
            g_address = address;
            g_throughVtables = true;
            log::Line("process-event: detoured ProcessEvent through %zu vtable entries (no memory near it for MinHook)",
                      entries.size());
        } else {
            if (created != hooks::HookStatus::Ok)
                throw std::runtime_error(std::string("no detour on ProcessEvent: ") + hooks::HookStatusToString(created));
            cameraunlock::hooks::EnableHookOrThrow(target, "ProcessEvent");
            g_address = address;
            log::Line("process-event: detoured ProcessEvent");
        }
    }
    if (g_throughVtables && g_byVtables.actorEvent(function)) throw std::runtime_error(kNotActors);
}

}  // namespace

void SetByVtables(ByVtables byVtables) { g_byVtables = std::move(byVtables); }

void CallAfter(std::uintptr_t address, std::uintptr_t function, After after) {
    std::size_t slot = kSlots;
    for (std::size_t i = 0; i < kSlots && slot == kSlots; ++i)
        if (!g_functions[i].load()) slot = i;
    if (slot == kSlots) throw std::logic_error("every ProcessEvent callback slot is taken");
    Install(address, function);
    // The slot is taken only once the detour is in, and the callback is stored before the
    // function the detour matches it by.
    g_after[slot].store(after, std::memory_order_release);
    g_functions[slot].store(function, std::memory_order_release);
}

void WatchBefore(std::uintptr_t address, std::uintptr_t function, BeforeCall before) {
    Install(address, function);
    g_before.store(before, std::memory_order_release);
}

void Before(std::uintptr_t function) { g_beforeFunction.store(function, std::memory_order_release); }

std::size_t FreeSlots() {
    std::size_t free = 0;
    for (const auto& f : g_functions)
        if (!f.load()) ++free;
    return free;
}

}  // namespace uht::process_event
