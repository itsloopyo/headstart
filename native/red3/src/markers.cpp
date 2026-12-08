// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "markers.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <cameraunlock/hooks/code_patch.h>
#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "game.h"

namespace uht::red3::markers {
namespace {

namespace log = ::cameraunlock::logging;
namespace hooks = ::cameraunlock::hooks;
namespace code_patch = ::cameraunlock::hooks::code_patch;
using game::NativeFn;
using ProjectFn = bool(__fastcall*)(void* director, const float* point, float* x, float* y);
using RunFn = bool(__fastcall*)(void* function, void* context, void* parameters, void* result);

struct State {
    found::Markers f;
    found::Player player;
    profile::Markers profile;
    NativeFn viewRatio = nullptr;
    ProjectFn project = nullptr;
    RunFn run = nullptr;
    // The names of the profile's functions, made in the camera calculation
    // the first time a view is drawn, and read by the detours once `named`
    // says they are whole.
    std::vector<std::uint32_t> functions;
    std::array<std::uint32_t, profile::kMostKeptFunctions> kept{};
    std::size_t keptCount = 0;
    std::atomic<bool> named{false};
    std::mutex viewsLock;
    std::optional<std::pair<Camera, Camera>> views;
    std::atomic<bool> saidFirst{false};
    std::atomic<bool> installed{false};
};

State* g = nullptr;
// On the thread a script runs on: how many of the profile's
// game_camera_inside functions are running, and whether a listed function's
// call to the native is.
thread_local int t_kept = 0;
thread_local bool t_listed = false;

bool Listed(const void* frame) {
    if (t_kept != 0 || !g->named.load()) return false;
    const std::uintptr_t function = game::Read<std::uintptr_t>(reinterpret_cast<std::uintptr_t>(frame) + g->f.frameFunction).value_or(0);
    if (!function) return false;
    const std::optional<std::uint32_t> name = game::Read<std::uint32_t>(function + g->f.functionName);
    return name && std::find(g->functions.begin(), g->functions.end(), *name) != g->functions.end();
}

void __fastcall ViewRatio(void* context, void* frame, void* result) {
    t_listed = Listed(frame);
    g->viewRatio(context, frame, result);
    t_listed = false;
}

bool __fastcall Project(void* director, const float* point, float* x, float* y) {
    if (!t_listed || point[3] == 0) return g->project(director, point, x, y);
    std::optional<std::pair<Camera, Camera>> views;
    {
        const std::lock_guard<std::mutex> lock(g->viewsLock);
        views = g->views;
    }
    if (!views) return g->project(director, point, x, y);
    const V3 seen = ThroughDrawn(views->first, views->second, Whole(point[0], point[1], point[2], point[3]));
    alignas(16) const float moved[4] = {static_cast<float>(seen.x), static_cast<float>(seen.y), static_cast<float>(seen.z), 1.0f};
    if (!g->saidFirst.exchange(true)) log::Line("markers: a world position was put on the screen through the drawn view for the first time");
    return g->project(director, moved, x, y);
}

struct Keeping {
    Keeping() { ++t_kept; }
    ~Keeping() { --t_kept; }
};

// Every script function's run comes through here, so it does as little as it
// can: the function the game hands over is the one it is about to read.
bool __fastcall Run(void* function, void* context, void* parameters, void* result) {
    if (!g->named.load(std::memory_order_relaxed)) return g->run(function, context, parameters, result);
    const std::uint32_t name = *reinterpret_cast<const std::uint32_t*>(static_cast<const std::uint8_t*>(function) + g->f.functionName);
    const auto last = g->kept.begin() + g->keptCount;
    if (std::find(g->kept.begin(), last, name) == last) return g->run(function, context, parameters, result);
    const Keeping keeping;
    return g->run(function, context, parameters, result);
}

// The targets this file's hooks went in on, so a failed install takes them off again.
std::vector<void*> g_hooked;

void Hook(std::uint32_t rva, void* detour, void** original, const char* what) {
    cameraunlock::hooks::InitializeHooksOrThrow();
    void* const target = reinterpret_cast<void*>(game::At(rva));
    cameraunlock::hooks::CreateHookOrThrow(target, detour, original, what);
    g_hooked.push_back(target);
    cameraunlock::hooks::EnableHookOrThrow(target, what);
}

}  // namespace

void Install(const found::Markers& markers, const found::Player& player, const profile::Markers& profile) {
    State* const state = new State();
    state->f = markers;
    state->player = player;
    state->profile = profile;
    // Until the names are made every detour hands straight on to the game.
    g = state;
    // MinHook refuses the projection ("Unsupported function"): it opens
    // with a VEX move, vmovss straight after its sub rsp. So it is the
    // one call to it in WorldVectorToViewRatio that is pointed at the detour.
    // Only that caller's listed calls are moved, so nothing else needs it.
    constexpr const char* kProjectCall = "WorldVectorToViewRatio's call to the camera director's projection";
    g->project = reinterpret_cast<ProjectFn>(game::At(markers.project));
    const code_patch::Redirect redirect =
        code_patch::PrepareRedirect(game::At(markers.projectCall), reinterpret_cast<void*>(&Project), game::At(markers.project), kProjectCall);
    try {
        Hook(markers.viewRatio.rva, reinterpret_cast<void*>(&ViewRatio), reinterpret_cast<void**>(&g->viewRatio),
             "the camera director's WorldVectorToViewRatio");
        if (!profile.keptFunctions.empty())
            Hook(markers.run, reinterpret_cast<void*>(&Run), reinterpret_cast<void**>(&g->run), "the script function's run");
        code_patch::ApplyRedirect(redirect, kProjectCall);
    } catch (...) {
        // The state stays: a call already inside a detour still reads its trampoline.
        for (void* target : g_hooked)
            if (const auto s = hooks::HookManager::Instance().DisableHook(target); s != hooks::HookStatus::Ok)
                log::Line("markers: a hook made before the failure stays in, handing straight on to the game: %s", hooks::HookStatusToString(s));
        g_hooked.clear();
        throw;
    }
    state->installed.store(true);
    log::Line("markers: %zu script functions have their screen positions worked out through the drawn view, but inside %zu others",
              profile.functions.size(), profile.keptFunctions.size());
}

void Drawn(const Camera& clean, const Camera& drawn) {
    if (!g || !g->installed.load()) return;
    if (!g->named.load()) {
        for (const std::string& name : g->profile.functions) g->functions.push_back(game::Name(g->player, name.c_str()));
        for (const std::string& name : g->profile.keptFunctions) g->kept[g->keptCount++] = game::Name(g->player, name.c_str());
        g->named.store(true);
    }
    const std::lock_guard<std::mutex> lock(g->viewsLock);
    g->views = std::make_pair(clean, drawn);
}

void NotPosed() {
    if (!g) return;
    const std::lock_guard<std::mutex> lock(g->viewsLock);
    g->views.reset();
}

}  // namespace uht::red3::markers
