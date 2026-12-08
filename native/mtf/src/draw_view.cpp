// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "draw_view.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <cstring>
#include <mutex>
#include <set>
#include <stdexcept>
#include <string>

#include <cameraunlock/logging/file_log.h>

#include "hook.h"

namespace uht::mtf::draw_view {
namespace {

namespace log = ::cameraunlock::logging;

// How many distinct getters of a kind the camera classes may give, and how
// many distinct updates the render system's classes.
constexpr int kMaxGetters = 8;
constexpr int kMaxRenders = 4;

using Matrix = std::array<float, 16>;
using GetterFn = float*(__fastcall*)(void* self, void* edx, float* out);
using RenderFn = void(__fastcall*)(void* self, void* edx);

std::array<GetterFn, kMaxGetters> g_view{}, g_projection{};
std::array<RenderFn, kMaxRenders> g_render{};
// The view getter's vtable slot; 0 until the hooks are on.
std::atomic<int> g_slot{0};

// How deep the game is in the render system's update.
std::atomic<int> g_rendering{0};

// Each camera the frame was posed on (0: none), and under the lock what it
// answered posed.
struct Kept {
    std::atomic<std::uintptr_t> camera{0};
    Matrix view{}, projection{};
};
std::array<Kept, kMostViews> g_kept;
std::mutex g_lock;
// Keep is asking the camera itself, which must answer from its fields.
thread_local bool t_keeping = false;
bool g_saidGiven = false;

#ifdef UHT_DEV_INPUT
std::atomic<bool> g_held{false};
#endif

bool Give(const void* self, bool projection, float* out) {
    if (!g_rendering.load() || t_keeping) return false;
    const auto camera = reinterpret_cast<std::uintptr_t>(self);
    const auto kept = std::find_if(g_kept.begin(), g_kept.end(), [&](const Kept& k) { return k.camera.load() == camera; });
    if (kept == g_kept.end()) return false;
#ifdef UHT_DEV_INPUT
    if (g_held.load()) return false;
#endif
    std::lock_guard<std::mutex> lock(g_lock);
    if (kept->camera.load() != camera) return false;
    std::memcpy(out, (projection ? kept->projection : kept->view).data(), sizeof(Matrix));
    if (!g_saidGiven) {
        g_saidGiven = true;
        log::Line("draw: the renderer asked the camera for its view and got the head's (said once)");
    }
    return true;
}

template <int N>
float* __fastcall View(void* self, void* edx, float* out) {
    return Give(self, false, out) ? out : g_view[N](self, edx, out);
}

template <int N>
float* __fastcall Projection(void* self, void* edx, float* out) {
    return Give(self, true, out) ? out : g_projection[N](self, edx, out);
}

template <int N>
void __fastcall Render(void* self, void* edx) {
    ++g_rendering;
    g_render[N](self, edx);
    --g_rendering;
}

void* ViewAt(int i) {
    switch (i) {
        case 0: return reinterpret_cast<void*>(&View<0>);
        case 1: return reinterpret_cast<void*>(&View<1>);
        case 2: return reinterpret_cast<void*>(&View<2>);
        case 3: return reinterpret_cast<void*>(&View<3>);
        case 4: return reinterpret_cast<void*>(&View<4>);
        case 5: return reinterpret_cast<void*>(&View<5>);
        case 6: return reinterpret_cast<void*>(&View<6>);
        case 7: return reinterpret_cast<void*>(&View<7>);
    }
    throw std::logic_error("no detour for that many view getters");
}

void* ProjectionAt(int i) {
    switch (i) {
        case 0: return reinterpret_cast<void*>(&Projection<0>);
        case 1: return reinterpret_cast<void*>(&Projection<1>);
        case 2: return reinterpret_cast<void*>(&Projection<2>);
        case 3: return reinterpret_cast<void*>(&Projection<3>);
        case 4: return reinterpret_cast<void*>(&Projection<4>);
        case 5: return reinterpret_cast<void*>(&Projection<5>);
        case 6: return reinterpret_cast<void*>(&Projection<6>);
        case 7: return reinterpret_cast<void*>(&Projection<7>);
    }
    throw std::logic_error("no detour for that many projection getters");
}

void* RenderAt(int i) {
    switch (i) {
        case 0: return reinterpret_cast<void*>(&Render<0>);
        case 1: return reinterpret_cast<void*>(&Render<1>);
        case 2: return reinterpret_cast<void*>(&Render<2>);
        case 3: return reinterpret_cast<void*>(&Render<3>);
    }
    throw std::logic_error("no detour for that many render updates");
}

struct Found {
    Getters getters;
    // Every class of render system's update, once each.
    std::set<std::uintptr_t> renders;
};

Found Find(const image::Image& img, const dti::Registry& reg, const CameraFields& fields, int updateSlot) {
    const dti::Class* camera = reg.Named("uCamera");
    const dti::Class* render = reg.Named("sRender");
    const dti::Class* system = reg.Named("cSystem");
    if (!camera || !render || !system) throw std::runtime_error("the registry has no uCamera, sRender or cSystem");
    // cSystem's own entries at the update slot, which every system overrides.
    std::set<std::uint32_t> base;
    for (std::uintptr_t vt : system->vtables) {
        std::uint32_t fn = 0;
        if (img.U32(vt + 4 * updateSlot, fn)) base.insert(fn);
    }
    std::set<std::uint32_t> every;
    for (const auto& [dti, cls] : reg.All())
        for (std::uintptr_t vt : cls.vtables) every.insert(static_cast<std::uint32_t>(vt));
    Found found;
    found.getters = FindGetters(img, reg.VtablesUnder(*camera), every, fields, reg.GetDtiSlot());
    if (found.getters.view.size() > kMaxGetters || found.getters.projection.size() > kMaxGetters)
        throw std::runtime_error("the camera classes give more getters than are hooked");
    for (std::uintptr_t fn : found.getters.view)
        if (found.getters.projection.count(fn)) throw std::runtime_error("a camera class answers its view and its projection from one function");
    for (std::uint32_t vt : reg.VtablesUnder(*render)) {
        std::uint32_t fn = 0;
        if (!img.U32(vt + 4 * updateSlot, fn) || !img.InCode(fn)) throw std::runtime_error("a render system's update is not code");
        if (base.count(fn)) throw std::runtime_error("a render system leaves cSystem's entry at the update slot " + std::to_string(updateSlot));
        found.renders.insert(fn);
    }
    if (found.renders.empty()) throw std::runtime_error("no class of render system has a vtable");
    if (found.renders.size() > kMaxRenders) throw std::runtime_error("the render system's classes give more updates than are hooked");
    return found;
}

}  // namespace

void Install(const image::Image& img, const dti::Registry& reg, const CameraFields& fields, int updateSlot) {
    Found found;
    try {
        found = Find(img, reg, fields, updateSlot);
    } catch (const std::runtime_error& e) {
        log::Line("draw: the renderer keeps the game's own view, so shadows are fitted to it and not to the head's: %s", e.what());
        return;
    }
    int i = 0;
    for (std::uintptr_t fn : found.getters.view) {
        Hook(img, fn, ViewAt(i), reinterpret_cast<void**>(&g_view[i]), "a camera's view getter");
        ++i;
    }
    i = 0;
    for (std::uintptr_t fn : found.getters.projection) {
        Hook(img, fn, ProjectionAt(i), reinterpret_cast<void**>(&g_projection[i]), "a camera's projection getter");
        ++i;
    }
    i = 0;
    for (std::uintptr_t fn : found.renders) {
        Hook(img, fn, RenderAt(i), reinterpret_cast<void**>(&g_render[i]), "the render system's update");
        ++i;
    }
    g_slot = found.getters.slot;
    log::Line("draw: while the render system's update runs (%zu hooked, %s the first) a posed camera answers with the head's view, from "
              "%zu view and %zu projection getters at vtable slots %d and %d; %d camera vtables have no getter there and answer as the game does",
              found.renders.size(), img.Name(*found.renders.begin()).c_str(), found.getters.view.size(), found.getters.projection.size(),
              found.getters.slot, found.getters.slot + 1, found.getters.without);
}

void Keep(int view, std::uintptr_t camera) {
    const int slot = g_slot.load();
    if (!slot) return;
    const GetterFn* vtable = *reinterpret_cast<const GetterFn* const*>(camera);
    // The game's own callers hand these an aligned 4x4.
    alignas(16) Matrix keptView{}, keptProjection{};
    t_keeping = true;
    vtable[slot](reinterpret_cast<void*>(camera), nullptr, keptView.data());
    vtable[slot + 1](reinterpret_cast<void*>(camera), nullptr, keptProjection.data());
    t_keeping = false;
    std::lock_guard<std::mutex> lock(g_lock);
    Kept& kept = g_kept.at(view);
    kept.camera = camera;
    kept.view = keptView;
    kept.projection = keptProjection;
}

void Drop(int view) {
    std::lock_guard<std::mutex> lock(g_lock);
    g_kept.at(view).camera = 0;
}

#ifdef UHT_DEV_INPUT
void DevHold(bool held) {
    if (g_held.exchange(held) != held) log::Line("draw: the lab's switch %s", held ? "holds the head's view back from the renderer" : "lets it go again");
}
#endif

}  // namespace uht::mtf::draw_view
