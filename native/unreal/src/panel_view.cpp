// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "panel_view.h"

#include <Windows.h>

#include <algorithm>
#include <array>
#include <format>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

#include <cameraunlock/logging/file_log.h>

#include "stereo_rules.h"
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
    "/Script/UMG.WidgetLayoutLibrary:ProjectWorldLocationToWidgetPosition",
};

// What the native functions of those names run, in any class: a game's own library may have one that does the same, as
// RoboCop's GlobalFunctionLibrary has a ProjectWorldLocationToScreen.
std::unordered_set<std::uintptr_t> NativesOf(const cu::Objects& objects, const cu::Reflection& refl, const cameraunlock::memory::CodeMap& code,
                                             const cameraunlock::memory::ModuleMap& module, const std::vector<std::string>& paths) {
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
        const auto calls = ue::DirectCallsOf(*objects.mem, code, module, thunk);
        all.insert(calls.begin(), calls.end());
        return false;
    });
    return all;
}

}  // namespace

Crossings CrossingsOf(const cu::Objects& objects, const cu::Reflection& refl, const cameraunlock::memory::CodeMap& code,
                      const cameraunlock::memory::ModuleMap& module) {
    Crossings all{NativesOf(objects, refl, code, module, kPicks), NativesOf(objects, refl, code, module, kPuts), {}};
    std::ranges::copy_if(all.picks, std::inserter(all.shared, all.shared.end()), [&](std::uintptr_t fn) { return all.puts.contains(fn); });
    for (const std::uintptr_t fn : all.shared) all.picks.erase(fn), all.puts.erase(fn);
    return all;
}

std::unordered_set<std::uintptr_t> OwnFunctionsOf(const cu::Objects& objects, const cu::Reflection& refl, const cameraunlock::memory::CodeMap& code,
                                                  const cameraunlock::memory::ModuleMap& module, const std::string& path) {
    // Nothing marks a vtable's end where the exe has no RTTI: it ends at the latest where another object's begins.
    std::unordered_set<std::uintptr_t> starts;
    objects.ForEach([&](std::uintptr_t object) { return starts.insert(objects.mem->Ptr(object)), false; });
    const auto functions = [&](std::uintptr_t cls) {
        std::string name = objects.PathName(cls);
        name.insert(name.rfind('.') + 1, "Default__");
        const std::uintptr_t made = objects.FindPath(name);
        if (!made) return std::vector<std::uintptr_t>{};
        const std::uintptr_t table = objects.mem->Ptr(made);
        std::vector<std::uintptr_t> all = ue::VtableEntries(*objects.mem, module, table);
        for (std::size_t i = 1; i < all.size(); ++i)
            if (starts.contains(table + i * sizeof(std::uintptr_t))) all.resize(i);
        return all;
    };
    std::unordered_set<std::uintptr_t> own;
    const std::uintptr_t cls = objects.FindPath(path), parent = cls ? refl.Super(cls) : 0;
    if (!parent) return own;
    const std::vector<std::uintptr_t> games = functions(cls), parents = functions(parent);
    for (std::size_t slot = 0; slot < games.size(); ++slot) {
        if (!eyes::Overridden(games, parents, slot)) continue;
        const std::uintptr_t root = code.RootOf(games[slot]);
        own.insert(root ? root : games[slot]);
    }
    return own;
}

PanelView::PanelView(const ue::Discovery& discovery, const cu::Reflection& refl, const cameraunlock::memory::LoadedModule& code,
                     const std::vector<std::string>& late, const std::vector<std::string>& by)
    : code_(code) {
    const cu::Objects& objects = discovery.objects;
    const cameraunlock::memory::ModuleMap& module = code.Map();
    Crossings crossings = CrossingsOf(objects, refl, code, module);
    picks_ = std::move(crossings.picks), puts_ = std::move(crossings.puts);
    if (picks_.empty() || puts_.empty()) throw std::runtime_error("the engine's functions between the screen and the world are not in the game's code");
    for (const std::string& path : late) {
        std::unordered_set<std::uintptr_t> own = NativesOf(objects, refl, code, module, {path});
        std::erase_if(own, [&](std::uintptr_t fn) { return picks_.contains(fn) || puts_.contains(fn) || crossings.shared.contains(fn); });
        if (own.empty()) log::Line("vr: [vr] marks_late: %s is not in the game's code, so its marks lag while the HUD's panel moves", path.c_str());
        late_.merge(own);
    }

    for (const std::string& path : by) {
        const std::unordered_set<std::uintptr_t> own = OwnFunctionsOf(objects, refl, code, module, path);
        if (own.empty()) log::Line("vr: [vr] marks_by: %s has no functions of its own in the game's code, so its marks are off their objects", path.c_str());
        else {
            std::string at;
            for (const std::uintptr_t fn : own) at += std::format("{}0x{:x}", at.empty() ? "" : ", ", fn - module.base);
            log::Line("vr: the marks that %s lays out are put on the HUD's panel, by its own functions at RVA %s", path.c_str(), at.c_str());
        }
        by_.insert(own.begin(), own.end());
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
