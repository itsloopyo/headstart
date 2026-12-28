// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "hud_canvas.h"

#include <algorithm>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <cameraunlock/logging/file_log.h>

#include "process_event_hook.h"
#include "view_scene.h"

namespace uht::hud_canvas {
namespace {

namespace log = ::cameraunlock::logging;
using view::ReadAt;

constexpr const char* kEvent = "ReceiveDrawHUD";

// What the event's detour goes by. Game thread only, as the event is.
Fields g_fields;
std::int32_t g_hudCanvas = 0;
std::uintptr_t g_hud = 0;
Size g_eye{}, g_window{};
bool g_made = false, g_said = false;

void OnDraw(std::uintptr_t hud, void* params) {
    if (hud != g_hud) return;
    const auto canvas = ReadAt<std::uintptr_t>(hud + static_cast<std::uintptr_t>(g_hudCanvas));
    if (!canvas || !Fit(reinterpret_cast<std::uint8_t*>(canvas), static_cast<std::uint8_t*>(params), g_fields, g_eye, g_window)) return;
    if (!std::exchange(g_said, true))
        log::Line("vr: the canvas the HUD draws on is the window's %d x %d, and not the eye's %d x %d", g_window[0], g_window[1], g_eye[0], g_eye[1]);
}

}  // namespace

HudCanvas::HudCanvas(const ue::Discovery& discovery, const cu::Reflection& refl) : d_(discovery), refl_(refl) {
    if (std::exchange(g_made, true)) throw std::logic_error("a second HudCanvas");
    const auto types = d_.objects.FindPaths({"/Script/Engine.PlayerController", "/Script/Engine.HUD", "/Script/Engine.Canvas", "/Script/Engine.HUD:ReceiveDrawHUD"});
    engines_ = types[3];
    const auto at = [&](std::uintptr_t type, const char* name, std::int32_t size) {
        const auto field = type ? refl.Find(type, name) : std::nullopt;
        if (!field || field->size != size) throw std::runtime_error(std::string(name) + " is not reflected as " + std::to_string(size) + " bytes");
        return field->offset;
    };
    myHud_ = at(types[0], "MyHUD", 8);
    g_hudCanvas = at(types[1], "Canvas", 8);
    g_fields = {at(types[2], "SizeX", 4), at(types[2], "SizeY", 4), at(types[2], "ClipX", 4), at(types[2], "ClipY", 4), at(types[3], "SizeX", 4), at(types[3], "SizeY", 4)};
}

// The event as the HUD's own Blueprint has it, or 0 where none in its chain does.
std::uintptr_t HudCanvas::DrawEventOf(std::uintptr_t cls) {
    std::vector<std::uintptr_t> chain;
    for (std::uintptr_t c = cls; c; c = refl_.Super(c)) chain.push_back(c);
    std::uintptr_t nearest = 0;
    std::size_t rank = chain.size();
    d_.objects.ForEach([&](std::uintptr_t object) {
        const auto at = static_cast<std::size_t>(std::find(chain.begin(), chain.end(), d_.objects.Outer(object)) - chain.begin());
        if (at < rank && d_.objects.Name(object) == kEvent && d_.objects.ClassName(object) == "Function") nearest = object, rank = at;
        return rank == 0;
    });
    return nearest == engines_ ? 0 : nearest;
}

void HudCanvas::Follow(std::uintptr_t controller, const Size& eye, const Size& window) {
    const std::uintptr_t object = controller ? ReadAt<std::uintptr_t>(controller + static_cast<std::uintptr_t>(myHud_)) : 0;
    if (!object || eye == window) return;
    const auto index = [](std::uintptr_t o) { return ReadAt<std::int32_t>(o + cu::kUObjectIndex); };
    const std::uintptr_t cls = d_.objects.Class(object);
    const Hud hud{object, cls, index(object), index(cls)};
    if (hud != hud_) {
        hud_ = hud;
        event_ = DrawEventOf(cls);
        if (event_) process_event::WatchBefore(d_.processEvent, event_, &OnDraw);
    }
    if (!event_) return;
    g_hud = object, g_eye = eye, g_window = window;
    process_event::Before(event_);
}

void HudCanvas::Done() { process_event::Before(0); }

}  // namespace uht::hud_canvas
