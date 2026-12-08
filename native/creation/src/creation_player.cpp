// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "creation_player.h"

#include <atomic>
#include <chrono>
#include <stdexcept>
#include <thread>

#include <cameraunlock/logging/file_log.h>

#include <cameraunlock/memory/process_memory.h>

namespace uht::creation::player {
namespace {

namespace log = cameraunlock::logging;

const cameraunlock::memory::ProcessMemory g_mem;
std::atomic<bool> g_started{false};
std::atomic<std::uintptr_t> g_vtable{0};
// A static (the object set) or a heap object behind a global (the slot).
std::atomic<std::uintptr_t> g_slot{0};
std::atomic<std::uintptr_t> g_static{0};

}  // namespace

void Find(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map) {
    if (g_started.exchange(true)) return;
    const auto rtti = FindRtti(mem, map, "PlayerCharacter");
    if (!rtti) throw std::runtime_error("the module has no PlayerCharacter vtable, so nothing can start from the player");
    g_vtable.store(rtti->vtable);
    std::thread([map, vtable = rtti->vtable] {
        for (int attempt = 1;; ++attempt) {
            const auto objects = LiveObjects(g_mem, map, vtable);
            if (objects.size() == 1) {
                const auto [object, slot] = *objects.begin();
                if (slot) g_slot.store(slot);
                else g_static.store(object);
                log::Line("player: PlayerCharacter at 0x%llx, %s (attempt %d)", static_cast<unsigned long long>(object),
                          slot ? "behind a global" : "a static in the image", attempt);
                return;
            }
            if (objects.size() > 1) {
                log::Line("player: %zu PlayerCharacter objects, so nothing starts from the player", objects.size());
                return;
            }
            std::this_thread::sleep_for(std::chrono::seconds(2));
        }
    }).detach();
}

std::uintptr_t Current() {
    if (const std::uintptr_t s = g_static.load()) return s;
    const std::uintptr_t slot = g_slot.load();
    const std::uintptr_t p = slot ? g_mem.Ptr(slot) : 0;
    return cameraunlock::memory::PlausiblePtr(p) && g_mem.Ptr(p) == g_vtable.load() ? p : 0;
}

}  // namespace uht::creation::player
