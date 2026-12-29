// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "creation_menus.h"

#include <Windows.h>

#include <algorithm>
#include <array>
#include <atomic>
#include <memory>
#include <stdexcept>
#include <string>
#include <string_view>
#include <vector>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

namespace uht::creation::menus {
namespace {

namespace log = cameraunlock::logging;

using Fn = std::uint64_t (*)(void*, std::uint64_t, std::uint64_t, std::uint64_t);

struct Watched {
    profile::Menu cfg;
    std::uintptr_t vtable = 0;
    std::atomic<bool> open{false};
    std::atomic<ULONGLONG> closedAt{0};
};

// A menu base class shares one opened and one closed virtual among many
// menus, so each distinct function is detoured once and acts for the menus
// whose vtable is watched.
struct Target {
    std::uintptr_t at = 0;
    Fn original = nullptr;
    std::vector<std::pair<Watched*, bool>> acts;  // the menu, and whether this is its opened slot
};

constexpr std::size_t kTargets = 8;
std::vector<std::unique_ptr<Watched>> g_watched;
// HeldBy runs on the render thread before Install finishes, so it reads g_watched only once
// this says the list is whole and every hook went in. What a failed Install made is kept
// alive, as a detour enabled before the failure may still be inside one of its calls.
std::atomic<bool> g_ready{false};
std::array<Target, kTargets> g_targets;
std::size_t g_targetCount = 0;
void (*g_onFreeze)(const char*) = nullptr;

template <std::size_t N>
std::uint64_t Detour(void* menu, std::uint64_t a, std::uint64_t b, std::uint64_t c) {
    Target& t = g_targets[N];
    const std::uintptr_t vt = menu ? *static_cast<std::uintptr_t*>(menu) : 0;
    for (auto& [w, opened] : t.acts)
        if (opened && w->vtable == vt && !w->open.exchange(true)) {
            log::Line("menus: %s opened", w->cfg.className.c_str());
            if (w->cfg.freezes) g_onFreeze(w->cfg.className.c_str());
        }
    const std::uint64_t r = t.original(menu, a, b, c);
    for (auto& [w, opened] : t.acts)
        if (!opened && w->vtable == vt && w->open.exchange(false)) {
            w->closedAt.store(GetTickCount64());
            log::Line("menus: %s closed", w->cfg.className.c_str());
        }
    return r;
}

template <std::size_t... I>
constexpr std::array<void*, kTargets> Detours(std::index_sequence<I...>) {
    return {reinterpret_cast<void*>(&Detour<I>)...};
}
const std::array<void*, kTargets> kDetours = Detours(std::make_index_sequence<kTargets>{});

Target& TargetFor(std::uintptr_t at) {
    for (std::size_t i = 0; i < g_targetCount; ++i)
        if (g_targets[i].at == at) return g_targets[i];
    if (g_targetCount == kTargets) throw std::runtime_error("[[menu]] names more than 8 distinct opened and closed virtuals");
    Target& t = g_targets[g_targetCount++];
    t.at = at;
    return t;
}

}  // namespace

void Install(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const std::vector<profile::Menu>& menus, const code::MenuStack& stack,
             void (*onFreeze)(const char*)) {
    g_onFreeze = onFreeze;
    for (const profile::Menu& m : menus) {
        const auto rtti = FindRtti(mem, map, m.className);
        if (!rtti) throw std::runtime_error("[[menu]] " + m.className + " has no vtable in the module");
        auto w = std::make_unique<Watched>();
        w->cfg = m;
        w->vtable = rtti->vtable;
        for (const auto& [slot, opened] : {std::pair{stack.opened, true}, std::pair{stack.closed, false}}) {
            const std::uintptr_t fn = mem.Ptr(rtti->vtable + slot * 8);
            if (!map.InCode(fn))
                throw std::runtime_error("[[menu]] " + m.className + " slot " + std::to_string(slot) + " is not code");
            TargetFor(fn).acts.emplace_back(w.get(), opened);
        }
        g_watched.push_back(std::move(w));
    }
    // All or none: a menu whose open is watched and whose close is not would hold the pose for good.
    std::size_t enabled = 0;
    try {
        for (std::size_t i = 0; i < g_targetCount; ++i)
            cameraunlock::hooks::CreateHookOrThrow(reinterpret_cast<void*>(g_targets[i].at), kDetours[i], &g_targets[i].original, "a menu virtual");
        for (; enabled < g_targetCount; ++enabled)
            cameraunlock::hooks::EnableHookOrThrow(reinterpret_cast<void*>(g_targets[enabled].at), "a menu virtual");
    } catch (...) {
        auto& hm = cameraunlock::hooks::HookManager::Instance();
        for (std::size_t i = 0; i < enabled; ++i)
            if (const auto s = hm.DisableHook(reinterpret_cast<void*>(g_targets[i].at)); s != cameraunlock::hooks::HookStatus::Ok)
                log::Line("menus: a menu virtual's detour could not be disabled: %s", cameraunlock::hooks::HookStatusToString(s));
        throw;
    }
    g_ready.store(true, std::memory_order_release);
    for (const auto& w : g_watched)
        if (w->cfg.stockSights)
            log::Line("menus: watching %s (opened slot 0x%x, closed slot 0x%x, stock sights while it is up)", w->cfg.className.c_str(),
                      stack.opened, stack.closed);
        else
            log::Line("menus: watching %s (opened slot 0x%x, closed slot 0x%x, held %d ms after%s)", w->cfg.className.c_str(),
                      stack.opened, stack.closed, w->cfg.holdAfterMs, w->cfg.freezes ? ", the pose off at once" : "");
}

bool Frozen() {
    if (!g_ready.load(std::memory_order_acquire)) return false;
    return std::ranges::any_of(g_watched, [](const auto& w) { return w->cfg.freezes && w->open.load(); });
}

std::string HeldBy() {
    if (!g_ready.load(std::memory_order_acquire)) return {};
    const ULONGLONG now = GetTickCount64();
    for (const auto& w : g_watched) {
        if (w->cfg.stockSights) continue;
        if (w->open.load()) return w->cfg.reason;
        const ULONGLONG closed = w->closedAt.load();
        if (closed && now - closed < static_cast<ULONGLONG>(w->cfg.holdAfterMs)) return w->cfg.reason + " (just closed)";
    }
    return {};
}

std::string_view StockSights() {
    if (!g_ready.load(std::memory_order_acquire)) return {};
    for (const auto& w : g_watched)
        if (w->cfg.stockSights && w->open.load()) return w->cfg.reason;
    return {};
}

}  // namespace uht::creation::menus
