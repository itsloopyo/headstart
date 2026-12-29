// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <compare>
#include <optional>

#include "discovery_steps.h"

namespace uht::gamebryo::discovery {
namespace {

// `load` takes the HUD from its global, and `test` reads a byte of it: movzx r,[hud+F] (New Vegas), or mov r8,[hud+F] or
// cmp byte [hud+F],0 where the compiler was let to. F, or 0.
uint32_t HudByte(const Instruction& load, const Instruction& test, uint32_t hud) {
    if ((load.Op() != 0xA1 && load.Op() != 0x8B) || load.Absolute() != hud) return 0;
    const int into = load.Op() == 0xA1 ? 0 : load.decoded.modrm_reg;
    const bool byte = (test.Op() == 0x0F && test.decoded.opcode2 == 0xB6) || test.Op() == 0x8A ||
                      (test.Op() == 0x80 && test.decoded.modrm_reg == 7 && test.decoded.imm.imm8 == 0);
    return byte && test.Base() == into && test.Index() == -1 && test.Disp() > 0 ? static_cast<uint32_t>(test.Disp()) : 0;
}

// The flag of the HUD's that a small function answers with, or 0.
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
    for (std::size_t n = 1; n < code->size(); ++n)
        if (const uint32_t flag = HudByte((*code)[n - 1], (*code)[n], hud)) return flag;
    return 0;
}

struct FrameEnd {
    uint32_t function = 0, renderer = 0, state = 0;
    auto operator<=>(const FrameEnd&) const = default;
};

// A small function that ends the renderer's frame where its state is 2, for one drawn into a texture, and makes the state 0.
std::optional<FrameEnd> EndsFrame(Image& image, uint32_t function) {
    constexpr std::size_t kSmall = 24;
    const Code& code = image.Function(function);
    if (code.size() > kSmall) return std::nullopt;
    FrameEnd end{function};
    int reg = -1, zero = -1;
    bool compared = false;
    for (const Instruction& i : code) {
        const bool clears = (i.Op() == 0x33 || i.Op() == 0x31) && i.decoded.modrm_mod == 3 && i.decoded.modrm_reg == i.decoded.modrm_rm;
        const auto field = [&] { return reg != -1 && i.Base() == reg && i.Index() == -1; };
        if ((i.Op() == 0x8B || i.Op() == 0xA1) && i.Absolute() && reg == -1) {
            end.renderer = i.Absolute(), reg = i.Op() == 0xA1 ? 0 : i.decoded.modrm_reg;
        } else if (i.Op() == 0x83 && i.decoded.modrm_reg == 7 && i.decoded.imm.imm8 == 2 && field() && !compared) {
            end.state = static_cast<uint32_t>(i.Disp()), compared = true;
        } else if (compared && i.Op() == 0xC7 && field() && static_cast<uint32_t>(i.Disp()) == end.state) {
            return i.decoded.imm.imm32 == 0 ? std::optional(end) : std::nullopt;
        } else if (compared && i.Op() == 0x89 && field() && static_cast<uint32_t>(i.Disp()) == end.state) {
            return i.decoded.modrm_reg == zero ? std::optional(end) : std::nullopt;
        } else if (clears && i.decoded.modrm_reg != reg) {
            zero = i.decoded.modrm_reg;
        } else if (zero != -1 && Writes(i, zero)) {
            zero = -1;
        }
    }
    return std::nullopt;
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
    std::set<FrameEnd> ends;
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
                for (const uint32_t way : callers(world)) {
                    const Code& code = image.Function(way);
                    for (std::size_t n = 1; n < code.size(); ++n)
                        if (const uint32_t flag = HudByte(code[n - 1], code[n], static_cast<uint32_t>(bindings.addr.hudMainMenu))) scopes.insert(flag);
                    for (const uint32_t called : image.Calls(way)) {
                        if (const uint32_t flag = HudFlag(image, called, static_cast<uint32_t>(bindings.addr.hudMainMenu))) scopes.insert(flag);
                        for (const uint32_t inner : image.Calls(called))
                            if (const auto end = EndsFrame(image, inner)) ends.insert(*end);
                    }
                }
            }
    }
    const uint32_t step = Unique(steps, "the step that draws a frame");
    Require(ReturnsPopping(image, step, 12), "the step that draws a frame takes other arguments than expected");
    Require(GlobalReceiver(image, step, static_cast<uint32_t>(bindings.addr.gameMain), 4),
            "the step that draws a frame is not the game's main object's");
    Require(ends.size() == 1, "the function that ends a frame drawn into a texture was not found alone");
    bindings.addr.endFrame = ends.begin()->function;
    bindings.addr.renderer = ends.begin()->renderer;
    bindings.layout.rendererFrame = ends.begin()->state;
    bindings.addr.renderFrame = step;
    if (scopes.size() == 1) bindings.layout.hudScope = *scopes.begin();
}

}  // namespace uht::gamebryo::discovery
