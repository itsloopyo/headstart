// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "script_tick.h"

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>


namespace uht::rage::script {
namespace {

using Handler = void (*)(void*);
Handler g_original = nullptr;
std::function<void()> g_work;
thread_local bool t_inside = false;

void Detour(void* ctx) {
    g_original(ctx);
    if (t_inside) return;
    t_inside = true;
    g_work();
    t_inside = false;
}

}  // namespace

void Install(std::uintptr_t handler, std::function<void()> work) {
    g_work = std::move(work);
    cameraunlock::hooks::InstallHookOrThrow(handler, reinterpret_cast<void*>(&Detour), reinterpret_cast<void**>(&g_original), "the script tick native");
    cameraunlock::logging::Line("script: work runs inside the tick native, on the script thread that calls it");
}

}  // namespace uht::rage::script
