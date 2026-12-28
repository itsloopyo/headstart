// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <vector>

#include "profile_shared.h"
#include "vr_glass.h"

// What a profile's [vr] section says of the glass of vr_glass.h, the same in every engine that reads all of it.
namespace uht::profile {

template <class Path>
struct BasicGlass {
    // All of these read truthy while the player looks through glass: a scope, binoculars, a visor's zoom. Its picture is then
    // in a round glass before the aim. Iron sights are none.
    std::vector<Path> glass;
    // It has a cross in its middle, where the shot goes. False for a camera.
    bool glassCross = true;
    // It goes when the game magnifies less than this many times: a camera held up narrows some views before it is zoomed.
    double glassLeast = vr::Zoom::kGoes;
    // It comes when the game magnifies this many times. For a game that says of plain sights what it says of a scope, and
    // narrows its view less for them.
    double glassFrom = vr::Zoom::kComes;
};

// `glass`, `glass_cross`, `glass_least` and `glass_from` of `t`, a [vr] table the engine reads its own keys from too.
template <class Path>
void ReadGlass(Reader& r, const PathRules<Path>& rules, const toml::table& t, BasicGlass<Path>& out) {
    out.glass = detail::Paths(r, rules, t, "glass");
    for (const char* key : {"glass_cross", "glass_least", "glass_from"})
        if (t.contains(key) && out.glass.empty()) r.Fail(std::string("[vr] ") + key + " goes with glass");
    out.glassCross = r.Bool(t, "glass_cross").value_or(out.glassCross);
    out.glassLeast = r.Number(t, "glass_least").value_or(out.glassLeast);
    // Nearer to where the glass comes, a zoom that rests there would have it flicker.
    if (!(out.glassLeast >= vr::Zoom::kGoes && out.glassLeast <= 1.15)) r.Fail("[vr] glass_least must be from 1.1 to 1.15");
    out.glassFrom = r.Number(t, "glass_from").value_or(out.glassFrom);
    if (!(out.glassFrom >= vr::Zoom::kComes && out.glassFrom <= 10)) r.Fail("[vr] glass_from must be from 1.2 to 10");
}

}  // namespace uht::profile
