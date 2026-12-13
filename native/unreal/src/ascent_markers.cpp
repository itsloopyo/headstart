// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "ascent_markers.h"

#include <atomic>
#include <set>
#include <stdexcept>
#include <string>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "ascent_scan.h"
#include "steering_view.h"

namespace uht::ascent::markers {
namespace {

namespace log = ::cameraunlock::logging;

constexpr const char* kSetPosition = "/Script/TheAscent.TheAscentGameInstance:SetPositionOfWidget3D";

// Far off any screen, in the pixels the game places widgets in.
constexpr float kAway = -100000.0f;

// Where on screen `widget` goes for `point` in the world, moved by `offset`.
// The game calls it on the game thread and, for enemies, on its workers.
using PlaceFn = bool(__fastcall*)(void* widget, const steering::Vec3f* point, const float* offset, float* out);
PlaceFn g_place = nullptr;

bool __fastcall PlaceDetour(void* widget, const steering::Vec3f* point, const float* offset, float* out) {
    view::t_givenView.valid = false;
    const bool placed = g_place(widget, point, offset, out);
    const view::GivenView& v = view::t_givenView;
    if (!placed || !v.valid || !OutOfPicture(v, {point->X, point->Y, point->Z})) return placed;
    out[0] = out[1] = kAway;
    static std::atomic<bool> said{false};
    if (!said.exchange(true)) log::Line("markers: one for something behind the view was kept off the screen");
    return placed;
}

}  // namespace

void Install(const ue::Discovery& discovery, const cu::Reflection& refl, const cameraunlock::memory::LoadedModule& code) {
    try {
        const std::uintptr_t function = discovery.objects.FindPath(kSetPosition);
        if (!function) throw std::runtime_error(std::string(kSetPosition) + " is not loaded");
        const std::uintptr_t thunk = refl.NativeFunc(function);
        if (!code.Map().InCode(thunk) || code.RootOf(thunk) != thunk)
            throw std::runtime_error(std::string(kSetPosition) + " has no native function in the game's code");
        const std::set<std::uintptr_t> found = FindWidgetPlacement(*discovery.objects.mem, code, code.Map(), thunk);
        if (found.size() != 1)
            throw std::runtime_error(std::to_string(found.size()) + " functions look like the one that places widgets in the world");
        cameraunlock::hooks::InstallHookOrThrow(*found.begin(), &PlaceDetour, &g_place, "the placement of widgets in the world");
        log::Line("markers: detoured the placement of widgets in the world at RVA 0x%llx",
                  static_cast<unsigned long long>(*found.begin() - code.Map().base));
    } catch (const std::exception& e) {
        log::Line("markers: enemies behind the first-person view keep a marker on the screen: %s", e.what());
    }
}

}  // namespace uht::ascent::markers
