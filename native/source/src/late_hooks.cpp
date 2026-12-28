// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "late_hooks.h"

#include <algorithm>
#include <exception>
#include <stdexcept>
#include <string>
#include <utility>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

namespace uht::source {
namespace {

namespace log = cameraunlock::logging;
namespace hooks = cameraunlock::hooks;

void Disable(void* target, const char* what) {
    const hooks::HookStatus s = hooks::HookManager::Instance().DisableHook(target);
    if (s != hooks::HookStatus::Ok) log::Line("3d: the hook on %s did not come out (%s); it passes everything on", what, hooks::HookStatusToString(s));
}

}  // namespace

bool LateHooks::Settle(bool canTakeOut) {
    const auto allowed = [this] { return wanted_() && Allows(server_()); };
    const bool wanted = wanted_();
    if (!wanted && !In() && !held_) return false;
    const Server on = server_();
    const bool should = wanted && Allows(on);
    const bool held = on == Server::Others ? wanted || held_ : held_ && !Allows(on);
    if (should == In() && held == held_) return In();
    const std::lock_guard<std::mutex> hold(lock_);
    if (held_.exchange(held) != held) others_(held);
    // Looked at again, as the other thread may have been at it meanwhile.
    if (should && !In() && allowed()) PutIn();
    else if (!should && In() && canTakeOut) TakeOut();
    return In();
}

void LateHooks::PutIn() {
    for (LateHook& h : hooks_) placed_.push_back({std::move(h)});
    hooks_.clear();
    hooks::InitializeHooksOrThrow();
    for (Placed& p : placed_) {
        if (p.failed) continue;
        try {
            if (!p.made) hooks::CreateHookOrThrow(reinterpret_cast<void*>(p.hook.target), p.hook.detour, p.hook.original, p.hook.what);
            p.made = true;
            hooks::EnableHookOrThrow(reinterpret_cast<void*>(p.hook.target), p.hook.what);
        } catch (const std::exception& e) {
            p.failed = true;
            p.hook.without(e.what());
        }
    }
    if (!wanted_()) return TakeOut();
    for (void* const target : std::exchange(also_, {}))
        if (const hooks::HookStatus s = hooks::HookManager::Instance().EnableHook(target); s != hooks::HookStatus::Ok)
            log::Line("3d: a hook on the game's Direct3D did not go in again: %s", hooks::HookStatusToString(s));
    in_.store(true, std::memory_order_release);
    log::Line("3d: hooked in the game for 3D and VR: %s", Named().c_str());
}

void LateHooks::TakeOut() {
    in_.store(false, std::memory_order_release);
    for (const Placed& p : placed_)
        if (p.made && !p.failed) Disable(reinterpret_cast<void*>(p.hook.target), p.hook.what);
    log::Line("3d: unhooked again: %s", Named().c_str());
}

std::string LateHooks::Named() const {
    std::string all;
    for (const Placed& p : placed_)
        if (p.made && !p.failed) all += (all.empty() ? "" : ", ") + std::string(p.hook.what);
    return all.empty() ? "nothing" : all;
}

void LateHooks::AlsoOut(std::initializer_list<void*> targets) {
    const std::lock_guard<std::mutex> hold(lock_);
    if (In()) return;
    const std::size_t had = also_.size();
    for (void* const target : targets) {
        if (std::ranges::find(also_, target) != also_.end()) continue;
        if (hooks::HookManager::Instance().DisableHook(target) == hooks::HookStatus::Ok) also_.push_back(target);
    }
    if (also_.size() > had) log::Line("3d: %zu hooks on the game's Direct3D are out as well", also_.size() - had);
}

}  // namespace uht::source
