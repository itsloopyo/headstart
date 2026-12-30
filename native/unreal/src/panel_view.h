// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <cstdint>
#include <string>
#include <unordered_set>
#include <vector>

#include <cameraunlock/memory/process_memory.h>
#include <cameraunlock/unreal/ue_reflection.h>

#include "discovery.h"
#include "headset_math.h"

// The view the game's widgets lay out the marks they pin to the world by (a waypoint, a name over a head), for a
// player who stands inside the game and sees the HUD on its panel.
//
// Slate ticks and paints after the frame's Draw, and the game's own code runs before it, so what asks for the view in
// between is a widget. One may still be picking, by a line through the crosshair or the mouse: the engine's functions
// for that go by the clean view, as the game's own code does. That code may lay out marks too, as RoboCop's does, by
// the engine's functions that put a point of the world on the screen. Another game may choose what to lock on to by
// those, so a profile has to say so ([vr] marks_before_draw), or name the class of the game's that lays them out ([vr]
// marks_by).
namespace uht::panel {

// The code of the engine's natives that go between the screen and the world.
struct Crossings {
    // Those that pick through the screen, and those that put a point of the world on it.
    std::unordered_set<std::uintptr_t> picks, puts;
    // What both kinds call, as every native does, to read what it is given.
    std::unordered_set<std::uintptr_t> shared;
};
Crossings CrossingsOf(const ::cameraunlock::unreal::Objects& objects, const ::cameraunlock::unreal::Reflection& refl,
                      const ::cameraunlock::memory::CodeMap& code, const ::cameraunlock::memory::ModuleMap& module);

// The functions that the class at `path` has in place of its parent's, by their code's start; none where the class or its
// parent has no class default.
std::unordered_set<std::uintptr_t> OwnFunctionsOf(const ::cameraunlock::unreal::Objects& objects, const ::cameraunlock::unreal::Reflection& refl,
                                                  const ::cameraunlock::memory::CodeMap& code, const ::cameraunlock::memory::ModuleMap& module,
                                                  const std::string& path);

class PanelView {
public:
    // `late` is [vr] marks_late and `by` is [vr] marks_by. `code` must outlive it. Throws when the engine's functions that pick through the screen are not found.
    PanelView(const ue::Discovery& discovery, const ::cameraunlock::unreal::Reflection& refl, const ::cameraunlock::memory::LoadedModule& code,
              const std::vector<std::string>& late, const std::vector<std::string>& by);

    // Whether one of those that pick is on the stack.
    bool Picks() const { return OnStack(picks_); }

    // Whether one of those that put a point on the screen is.
    bool Puts() const { return OnStack(puts_); }

    // Whether the code at `asker` is one of a class that lays out the game's marks. What such a function calls is not: that may
    // pick what to aim at or to use.
    bool Lays(std::uintptr_t asker) const { return !by_.empty() && asker && by_.contains(code_.RootOf(asker)); }

    // Whether one of the game's that lay out a mark which is seen from the next frame on is.
    bool Late() const { return !late_.empty() && OnStack(late_); }

    // Puts how far the panel's middle is off the view's own axis on the view info whose Location is at `location`.
    void Aside(std::uintptr_t location, const headset::HudSight& sight) const;

private:
    bool OnStack(const std::unordered_set<std::uintptr_t>& functions) const;

    const ::cameraunlock::memory::LoadedModule& code_;
    std::unordered_set<std::uintptr_t> picks_;
    std::unordered_set<std::uintptr_t> puts_;
    std::unordered_set<std::uintptr_t> late_;
    std::unordered_set<std::uintptr_t> by_;
    // MinimalViewInfo.OffCenterProjectionOffset from Location, and its component's size; 0 in an engine without it.
    std::ptrdiff_t aside_ = 0;
    std::size_t asideReal_ = 0;
};

}  // namespace uht::panel
