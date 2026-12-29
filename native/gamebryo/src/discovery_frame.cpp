// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "discovery_steps.h"

namespace uht::gamebryo::discovery {
namespace {

// The flag of the HUD's that a small function answers with, by loading the HUD and a byte of it, or 0.
uint32_t HudFlag(Image& image, uint32_t function, uint32_t hud) {
    constexpr std::size_t kSmall = 24;
    const Code* code = &image.Function(function);
    if (code->size() <= 6)
        for (const Instruction& i : *code)
            if (i.Call()) {
                code = &image.Function(i.Target());
                break;
            }
    if (code->size() > kSmall) return 0;
    for (std::size_t n = 1; n < code->size(); ++n) {
        const Instruction &load = (*code)[n - 1], &test = (*code)[n];
        const bool loads = (load.Op() == 0xA1 || load.Op() == 0x8B) && load.Absolute() == hud;
        const int into = load.Op() == 0xA1 ? 0 : load.decoded.modrm_reg;
        const bool byte = test.decoded.opcode == 0x0F && test.decoded.opcode2 == 0xB6;
        if (loads && byte && test.Base() == into && test.Index() == -1 && test.Disp() > 0) return static_cast<uint32_t>(test.Disp());
    }
    return 0;
}

}  // namespace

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
    std::set<uint32_t> scopes;
    for (const uint32_t world : callers(render)) {
        const auto calls = image.Calls(world);
        if (std::count(calls.begin(), calls.end(), render) != 2) continue;
        std::map<uint32_t, int> choosers;
        for (const uint32_t way : callers(world))
            for (const uint32_t chooser : callers(way)) ++choosers[chooser];
        for (const auto& [chooser, ways] : choosers)
            if (ways == 2) {
                steps.push_back(chooser);
                // One of the ways draws the world inside a scope alone, and asks the HUD whether one is up.
                for (const uint32_t way : callers(world))
                    for (const uint32_t asked : image.Calls(way))
                        if (const uint32_t flag = HudFlag(image, asked, static_cast<uint32_t>(bindings.addr.hudMainMenu))) scopes.insert(flag);
            }
    }
    const uint32_t step = Unique(steps, "the step that draws a frame");
    Require(ReturnsPopping(image, step, 12), "the step that draws a frame takes other arguments than expected");
    Require(GlobalReceiver(image, step, static_cast<uint32_t>(bindings.addr.gameMain), 4),
            "the step that draws a frame is not the game's main object's");
    bindings.addr.renderFrame = step;
    if (scopes.size() == 1) bindings.layout.hudScope = *scopes.begin();
}

}  // namespace uht::gamebryo::discovery
