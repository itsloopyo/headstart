// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "eye_by_eye.h"

#include <Windows.h>

#include <format>
#include <set>
#include <stdexcept>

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
constexpr int kMissed = 300;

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
    engines_ = reinterpret_cast<RenderFn>(DetourInPlace(*found.begin(), reinterpret_cast<void*>(&RenderDetour), 0, kName));
    function_ = *found.begin();
}

void EyeByEye::Next(std::uintptr_t family, std::uintptr_t left, std::uintptr_t right) {
    if (!function_) Find();
    if (!on_) {
        if (const std::string why = SwitchInPlace(function_, true, kName); !why.empty()) throw std::runtime_error(why);
        on_ = true;
    }
    family_ = family, left_ = left, right_ = right;
}

void EyeByEye::Over() {
    if (!family_) return;
    family_ = 0;
    if (++missed_ == kMissed)
        log::Line("stereo: %d frames with two eyes have not come to the engine's renderer through RVA 0x%llx, so the right eye may lack what the engine draws once",
                  kMissed, static_cast<unsigned long long>(function_ - code_.Map().base));
}

std::string EyeByEye::LetGo() {
    family_ = 0;
    if (!on_) return {};
    std::string why = SwitchInPlace(function_, false, kName);
    on_ = !why.empty();
    return why;
}

void __fastcall EyeByEye::RenderDetour(void* module, void* canvas, std::uintptr_t family) {
    EyeByEye& e = *g_eyeByEye;
    const auto render = [&] { e.engines_(module, canvas, family); };
    if (family && family == e.family_ && OneByOne(*reinterpret_cast<FrameViewList*>(family), e.left_, e.right_, render)) {
        e.family_ = 0;
        e.missed_ = 0;
        if (!std::exchange(e.said_, true))
            log::Line("stereo: each eye is a frame of its own to the engine's renderer (RVA 0x%llx)",
                      static_cast<unsigned long long>(e.function_ - e.code_.Map().base));
        return;
    }
    render();
}

}  // namespace uht::eyes
