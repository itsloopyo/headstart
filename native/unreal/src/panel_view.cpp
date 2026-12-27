// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "panel_view.h"

#include <Windows.h>

#include <algorithm>
#include <array>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

#include <cameraunlock/logging/file_log.h>

#include "ue_engine.h"

namespace uht::panel {
namespace {

namespace log = ::cameraunlock::logging;
namespace cu = ::cameraunlock::unreal;

// What is on the stack under one of the functions below: the view's own few, and this backend's.
constexpr DWORD kDepth = 16;
// EFunctionFlags::FUNC_Native. A blueprint's function runs through the engine's interpreter, which all of them share.
constexpr std::uint32_t kNative = 0x400;

const std::vector<std::string> kPicks = {
    "/Script/Engine.GameplayStatics:DeprojectScreenToWorld",
    "/Script/Engine.PlayerController:DeprojectScreenPositionToWorld",
    "/Script/Engine.PlayerController:DeprojectMousePositionToWorld",
    "/Script/Engine.PlayerController:GetHitResultUnderCursorByChannel",
    "/Script/Engine.PlayerController:GetHitResultUnderCursorForObjects",
};
const std::vector<std::string> kPuts = {
    "/Script/Engine.GameplayStatics:ProjectWorldToScreen",
    "/Script/Engine.PlayerController:ProjectWorldLocationToScreen",
};

}  // namespace

PanelView::PanelView(const ue::Discovery& discovery, const cu::Reflection& refl, const cameraunlock::memory::LoadedModule& code,
                     const std::vector<std::string>& late)
    : code_(code) {
    const cu::Objects& objects = discovery.objects;
    // The native functions of those names in any class: a game's own library may have one that does the same, as
    // RoboCop's GlobalFunctionLibrary has a ProjectWorldLocationToScreen.
    const auto functions = [&](const std::vector<std::string>& paths) {
        std::unordered_set<std::uint32_t> names;
        std::uintptr_t function = 0;
        for (const std::uintptr_t fn : objects.FindPaths(paths)) {
            if (!fn) continue;
            names.insert(objects.mem->Or0<std::uint32_t>(fn + objects.header.name));
            function = objects.Class(fn);
        }
        std::unordered_set<std::uintptr_t> all;
        objects.ForEach([&](std::uintptr_t fn) {
            if (!names.contains(objects.mem->Or0<std::uint32_t>(fn + objects.header.name)) || objects.Class(fn) != function) return false;
            if (!(objects.mem->Or0<std::uint32_t>(fn + static_cast<std::uintptr_t>(refl.Layout().functionFlags)) & kNative)) return false;
            const std::uintptr_t thunk = refl.NativeFunc(fn);
            if (const std::uintptr_t root = code.RootOf(thunk)) all.insert(root);
            const auto calls = ue::DirectCallsOf(*objects.mem, code, code.Map(), thunk);
            all.insert(calls.begin(), calls.end());
            return false;
        });
        return all;
    };
    const auto picks = functions(kPicks), puts = functions(kPuts);
    // What the thunks of both call is what every native's calls, to read what it is given.
    std::ranges::copy_if(picks, std::inserter(picks_, picks_.end()), [&](std::uintptr_t fn) { return !puts.contains(fn); });
    std::ranges::copy_if(puts, std::inserter(puts_, puts_.end()), [&](std::uintptr_t fn) { return !picks.contains(fn); });
    if (picks_.empty() || puts_.empty()) throw std::runtime_error("the engine's functions between the screen and the world are not in the game's code");
    for (const std::string& path : late) {
        std::unordered_set<std::uintptr_t> own = functions({path});
        std::erase_if(own, [&](std::uintptr_t fn) { return picks.contains(fn) || puts.contains(fn); });
        if (own.empty()) log::Line("vr: [vr] marks_late: %s is not in the game's code, so its marks lag while the HUD's panel moves", path.c_str());
        late_.merge(own);
    }

    const std::uintptr_t info = objects.FindPath("/Script/Engine.MinimalViewInfo");
    const auto location = info ? refl.Find(info, "Location") : std::nullopt;
    const auto aside = info ? refl.Find(info, "OffCenterProjectionOffset") : std::nullopt;
    if (location && aside && (aside->size == 8 || aside->size == 16)) {
        aside_ = aside->offset - location->offset;
        asideReal_ = static_cast<std::size_t>(aside->size) / 2;
    } else {
        log::Line("vr: MinimalViewInfo has no OffCenterProjectionOffset, so a mark on the HUD's panel is off its object by as far as the head leans");
    }
}

bool PanelView::OnStack(const std::unordered_set<std::uintptr_t>& functions) const {
    std::array<void*, kDepth> frames{};
    const USHORT n = RtlCaptureStackBackTrace(1, kDepth, frames.data(), nullptr);
    for (USHORT i = 0; i < n; ++i) {
        const std::uintptr_t root = code_.RootOf(reinterpret_cast<std::uintptr_t>(frames[i]));
        if (root && functions.contains(root)) return true;
    }
    return false;
}

void PanelView::Aside(std::uintptr_t location, const headset::HudSight& sight) const {
    if (!asideReal_) return;
    const auto put = [&](auto* to) {
        using Real = std::remove_reference_t<decltype(*to)>;
        to[0] = static_cast<Real>(sight.aside[0]), to[1] = static_cast<Real>(sight.aside[1]);
    };
    if (asideReal_ == 8) put(reinterpret_cast<double*>(location + aside_));
    else put(reinterpret_cast<float*>(location + aside_));
}

}  // namespace uht::panel
