// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "eye_by_eye.h"

#include <Windows.h>

#include <format>
#include <set>
#include <stdexcept>
#include <utility>

#include <cameraunlock/logging/file_log.h>

#include "stereo_detour.h"
#include "ue_engine.h"

namespace uht::eyes {

namespace {

namespace log = ::cameraunlock::logging;

constexpr const char* kName = "the renderer's BeginRenderingViewFamily";
// IRendererModule's first function, after the eight that every module of the engine has (ABZU, 4.12).
constexpr std::uint8_t kBeginRendering = 0x40;
constexpr int kFrames = 24;

EyeByEye* g_eyeByEye = nullptr;

}  // namespace

EyeByEye::EyeByEye(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::LoadedModule& code) : mem_(mem), code_(code) {
    if (g_eyeByEye) throw std::logic_error("a second EyeByEye");
    g_eyeByEye = this;
}

// The game's Draw may call the engine's, or end by jumping to it and be no caller at all (ABZU). So every function of the
// game's that our own call of its Draw led to is looked through, and none past that call.
void EyeByEye::Find() {
    void* frames[kFrames];
    const USHORT n = RtlCaptureStackBackTrace(0, kFrames, frames, nullptr);
    const std::vector<std::uintptr_t> inside = GamesBetweenOurs(std::span(frames, n), [&](std::uintptr_t at) { return code_.RootOf(at); });
    if (inside.empty()) throw std::runtime_error("the functions that led from the game's Draw to its view are not among the callers");
    std::set<std::uintptr_t> found;
    for (const std::uintptr_t root : inside)
        if (found = ue::CallsOnGlobals(mem_, code_, code_.Map(), root, kBeginRendering); !found.empty()) break;
    if (found.size() != 1)
        throw std::runtime_error(std::format("{} functions look like the one that takes a frame to the engine's renderer, where one is expected", found.size()));
    for (const std::uintptr_t root : inside)
        if (upscalers_ = ue::UpscalersOfFrame(mem_, code_, code_.Map(), root); !upscalers_.empty()) break;
    engines_ = reinterpret_cast<RenderFn>(DetourInPlace(*found.begin(), reinterpret_cast<void*>(&RenderDetour), 0, kName));
    function_ = *found.begin();
}

void EyeByEye::Next(std::uintptr_t family, std::uintptr_t left, std::uintptr_t right, Apart apart) {
    if (!function_) Find();
    if (!on_) {
        if (const std::string why = SwitchInPlace(function_, true, kName); !why.empty()) throw std::runtime_error(why);
        on_ = true;
    }
    std::uintptr_t* into = nullptr;
    if (apart.right) {
        if (apart.upscaled && upscalers_.empty()) throw std::runtime_error("where the engine's frame has its upscalers was not found");
        into = RenderTargetIn(family, apart.both);
        if (!into) throw std::runtime_error("the engine's frame does not say what it is drawn into");
    }
    after_ = std::move(apart.after);
    frame_ = {family, left, right, into, apart.right};
}

bool EyeByEye::Over() { return !std::exchange(frame_.family, 0); }

std::string EyeByEye::LetGo() {
    frame_.family = 0;
    if (!on_) return {};
    std::string why = SwitchInPlace(function_, false, kName);
    on_ = !why.empty();
    return why;
}

void __fastcall EyeByEye::RenderDetour(void* module, void* canvas, std::uintptr_t family) {
    EyeByEye& e = *g_eyeByEye;
    const auto render = [&] { e.engines_(module, canvas, family); };
    if (!family || family != e.frame_.family || !OneByOne(e.frame_, e.upscalers_, render)) return render();
    e.frame_.family = 0;
    if (e.after_) e.after_();
    if (!std::exchange(e.said_, true))
        log::Line("stereo: each eye is a frame of its own to the engine's renderer (RVA 0x%llx)",
                  static_cast<unsigned long long>(e.FunctionRva()));
}

}  // namespace uht::eyes
