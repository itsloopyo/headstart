// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "discovery_steps.h"

namespace uht::gamebryo::discovery {

// The game's main object draws a frame through a step that takes the texture to draw into (null for the screen) and two
// flags. It picks one of two ways to draw the world, and both of those call the one function that draws the world's scene.
// That function hands the accumulator two lists of what is left over at the end, and nothing else that does so twice is
// called from two places which have a caller in common.
void DiscoverFrame(Image& image, Bindings& bindings) {
    const auto callers = [&image](uint32_t function) {
        std::set<uint32_t> found;
        for (const uint32_t site : image.CallSites(function))
            for (const uint32_t entry : image.Enclosing(site)) found.insert(entry);
        return found;
    };
    const auto render = static_cast<uint32_t>(bindings.addr.renderAccumulator);
    std::vector<uint32_t> steps;
    for (const uint32_t world : callers(render)) {
        const auto calls = image.Calls(world);
        if (std::count(calls.begin(), calls.end(), render) != 2) continue;
        std::map<uint32_t, int> choosers;
        for (const uint32_t way : callers(world))
            for (const uint32_t chooser : callers(way)) ++choosers[chooser];
        for (const auto& [chooser, ways] : choosers)
            if (ways == 2) steps.push_back(chooser);
    }
    const uint32_t step = Unique(steps, "the step that draws a frame");
    Require(ReturnsPopping(image, step, 12), "the step that draws a frame takes other arguments than expected");
    Require(GlobalReceiver(image, step, static_cast<uint32_t>(bindings.addr.gameMain), 4),
            "the step that draws a frame is not the game's main object's");
    bindings.addr.renderFrame = step;
}

}  // namespace uht::gamebryo::discovery
