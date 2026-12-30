// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <array>
#include <compare>
#include <optional>

#include "discovery_steps.h"

namespace uht::gamebryo::discovery {
namespace {

// A byte of the HUD's that `code` reads: its global is loaded, and at most two instructions on (a null test, where there is
// one) movzx r,[hud+F] (New Vegas), mov r8,[hud+F] or cmp byte [hud+F],0 (Fallout 3) follows. Every F is added to `flags`.
void HudBytes(const Code& code, uint32_t hud, std::set<uint32_t>& flags) {
    for (std::size_t n = 0; n < code.size(); ++n) {
        const Instruction& load = code[n];
        if ((load.Op() != 0xA1 && load.Op() != 0x8B) || load.Absolute() != hud) continue;
        const int into = load.Op() == 0xA1 ? 0 : load.decoded.modrm_reg;
        for (std::size_t k = n + 1; k < code.size() && k <= n + 3; ++k) {
            const Instruction& test = code[k];
            const bool byte = (test.Op() == 0x0F && test.decoded.opcode2 == 0xB6) || test.Op() == 0x8A ||
                              (test.Op() == 0x80 && test.decoded.modrm_reg == 7 && test.decoded.imm.imm8 == 0);
            if (byte && test.Base() == into && test.Index() == -1 && test.Disp() > 0) {
                flags.insert(static_cast<uint32_t>(test.Disp()));
                break;
            }
            if (test.Call() || Writes(test, into)) break;
        }
    }
}

// A function called from the drawing of a frame, or null for one that does not read as a whole: Fallout 3's calls some with
// instructions that the decoder does not know. The end of a frame and the HUD's flag are looked for in the others.
const Code* Called(Image& image, uint32_t function) {
    try {
        return &image.Function(function);
    } catch (const std::runtime_error&) {
        return nullptr;
    }
}

// The flag of the HUD's that a small function answers with, added to `flags`.
void HudFlag(Image& image, const Code& function, uint32_t hud, std::set<uint32_t>& flags) {
    constexpr std::size_t kSmall = 24;
    const Code* code = &function;
    if (code->size() <= 6)
        for (const Instruction& i : function)
            if (i.Call()) {
                code = Called(image, i.Target());
                break;
            }
    if (code && code->size() <= kSmall) HudBytes(*code, hud, flags);
}

struct FrameEnd {
    uint32_t function = 0, renderer = 0, state = 0;
    auto operator<=>(const FrameEnd&) const = default;
};

// A small function that ends the renderer's frame where its state is 2, for one drawn into a texture, and makes the state 0.
std::optional<FrameEnd> EndsFrame(const Code& code, uint32_t function) {
    constexpr std::size_t kSmall = 24;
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
        } else if (reg != -1 && Writes(i, reg)) {
            return std::nullopt;
        } else if (clears) {
            zero = i.decoded.modrm_reg;
        } else if (zero != -1 && Writes(i, zero)) {
            zero = -1;
        }
    }
    return std::nullopt;
}

}  // namespace

// The game's main object draws a frame through a step that takes the texture to draw into (null for the screen) and two
// flags. It picks one of the ways to draw the world, and each of those calls a function that hands the accumulator its lists.
// Nothing else that is the main object's and takes three arguments chooses between two of them. In Fallout 3 the compiler
// has put the choice into the functions around the step as well, so a frame in play never comes through it: the ways are
// what every frame has in common there.
void DiscoverFrame(Image& image, Bindings& bindings) {
    const auto callers = [&image](uint32_t function) {
        std::set<uint32_t> found;
        for (const uint32_t site : image.CallSites(function))
            for (const uint32_t entry : image.Enclosing(site)) found.insert(entry);
        return found;
    };
    const auto main = static_cast<uint32_t>(bindings.addr.gameMain), hud = static_cast<uint32_t>(bindings.addr.hudMainMenu);
    std::map<uint32_t, std::set<uint32_t>> choosers;
    for (const uint32_t draws : callers(static_cast<uint32_t>(bindings.addr.renderAccumulator)))
        for (const uint32_t way : callers(draws))
            for (const uint32_t chooser : callers(way)) choosers[chooser].insert(way);
    std::vector<uint32_t> steps;
    for (const auto& [chooser, ways] : choosers)
        if (ways.size() >= 2 && ReturnsPopping(image, chooser, 12) && GlobalReceiver(image, chooser, main, 4)) steps.push_back(chooser);
    const uint32_t step = Unique(steps, "the step that draws a frame");

    std::set<uint32_t> scopes;
    std::set<FrameEnd> ends;
    for (const uint32_t way : choosers[step]) {
        // One of the ways draws the world inside a scope alone, and asks the HUD whether one is up.
        HudBytes(image.Function(way), hud, scopes);
        for (const uint32_t called : image.Calls(way)) {
            const Code* const code = Called(image, called);
            if (!code) continue;
            HudFlag(image, *code, hud, scopes);
            if (const auto end = EndsFrame(*code, called)) ends.insert(*end);
            for (const Instruction& i : *code) {
                const Code* const inner = i.Call() ? Called(image, i.Target()) : nullptr;
                if (!inner) continue;
                if (const auto end = EndsFrame(*inner, i.Target())) ends.insert(*end);
            }
        }
    }
    Require(ends.size() == 1, "the function that ends a frame drawn into a texture was not found alone");
    bindings.addr.endFrame = ends.begin()->function;
    bindings.addr.renderer = ends.begin()->renderer;
    bindings.layout.rendererFrame = ends.begin()->state;
    std::vector<uint32_t> shared;
    for (const uint32_t way : choosers[step]) {
        // A caller that cannot be read may be the frame in play.
        for (const uint32_t site : image.CallSites(way))
            Require(!image.Enclosing(site).empty(), "a way to draw the world is called from code that cannot be read");
        if (callers(way) != std::set<uint32_t>{step}) shared.push_back(way);
    }
    if (!shared.empty()) {
        Require(shared.size() == 2, "the ways to draw the world that are called past the step were not found as two");
        for (const uint32_t way : shared) Require(ReturnsPopping(image, way, 8), "a way to draw the world takes other arguments than expected");
        std::copy(shared.begin(), shared.end(), bindings.addr.renderWays.begin());
    }
    bindings.addr.renderFrame = step;
    if (scopes.size() == 1) bindings.layout.hudScope = *scopes.begin();
}

// In the game's loop: forget(world, true, true), occluders(scene, camera), rooms(world, camera), each called from there alone.
// The last two build a culling process of their own and hand it the camera's frustum.
void DiscoverSeenRooms(Image& image, Bindings& bindings) {
    // New Vegas asks for the scene between the first two.
    constexpr std::size_t kCallsBetween = 1, kArgumentsWithin = 4;
    const auto world = static_cast<uint32_t>(bindings.addr.tesWorld);
    const auto enclosing = [&image](uint32_t function) {
        std::set<uint32_t> found;
        for (const uint32_t site : image.CallSites(function))
            for (const uint32_t entry : image.Enclosing(site)) found.insert(entry);
        return found;
    };
    const auto onWorld = [&](const Code& code, std::size_t n) {
        const Instruction* const receiver = EcxSource(code, n);
        return receiver && receiver->Op() == 0x8B && receiver->Absolute() == world;
    };
    const std::set<uint32_t> takeFrustum = enclosing(static_cast<uint32_t>(bindings.addr.calcCullingPlanes));
    const auto culls = [&](uint32_t function) {
        const Code* const code = image.CallSites(function).size() == 1 ? Called(image, function) : nullptr;
        return code && ReturnsPopping(image, function, 4) &&
               std::any_of(code->begin(), code->end(), [&](const Instruction& i) { return i.Call() && takeFrustum.count(i.Target()); });
    };
    std::set<uint32_t> candidates;
    for (const uint32_t takes : takeFrustum) candidates.merge(enclosing(takes));
    std::set<std::array<uint32_t, 3>> found;
    for (const uint32_t rooms : candidates) {
        if (!culls(rooms)) continue;
        const uint32_t site = image.CallSites(rooms).front();
        for (const uint32_t loop : image.Enclosing(site)) {
            const Code& code = image.Function(loop);
            const std::size_t last = IndexOf(code, site);
            if (!onWorld(code, last)) continue;
            std::vector<std::size_t> before;
            for (std::size_t n = last; n-- > 0 && before.size() < 2 + kCallsBetween;)
                if (code[n].Call()) before.push_back(n);
            // No padding comes before this one in New Vegas, so it is known by the call to it.
            if (before.empty() || !culls(code[before[0]].Target())) continue;
            for (std::size_t k = 1; k < before.size(); ++k) {
                const std::size_t first = before[k];
                const uint32_t forget = code[first].Target();
                if (!onWorld(code, first) || image.CallSites(forget).size() != 1 || !Called(image, forget) || !ReturnsPopping(image, forget, 8)) continue;
                int trues = 0;
                for (std::size_t n = first; n-- > 0 && first - n <= kArgumentsWithin && !code[n].Call();)
                    trues += code[n].Op() == 0x6A && code[n].decoded.imm.imm8 == 1;
                if (trues == 2) found.insert({forget, code[before[0]].Target(), rooms});
            }
        }
    }
    Require(found.size() == 1, "the calls that decide which rooms the camera sees: expected one candidate, found " + std::to_string(found.size()));
    const auto& [forget, occluders, rooms] = *found.begin();
    bindings.addr.forgetSeen = forget;
    bindings.addr.seeOccluders = occluders;
    bindings.addr.seeRooms = rooms;
}

}  // namespace uht::gamebryo::discovery
