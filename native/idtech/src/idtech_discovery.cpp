// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "idtech_discovery.h"

#include <algorithm>
#include <cstdio>
#include <map>
#include <set>

#include "idtech_discovery_parts.h"
#include "image_scan.h"

namespace uht::idtech {

using namespace discovery_parts;

std::string discovery_parts::Hex(std::uintptr_t v) {
    char buf[24];
    std::snprintf(buf, sizeof(buf), "0x%llx", static_cast<unsigned long long>(v));
    return buf;
}

namespace {

constexpr char kTail[] = "bad FOVs: %f, %f";
// "idRenderView: Projection Matrix Invert failed!" in Indiana Jones and the
// Great Circle, named by idRenderWorldLocal::Render (its mod's notes).
constexpr char kInvert[] = "Projection Matrix Invert failed";

// The text of the message before "bad FOVs": the function's name, a colon
// and a space.
bool NameChar(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_' || c == ':' || c == ' ';
}

// Every string in constant data that ends in "bad FOVs: %f, %f", by where it
// starts. Not every build puts a NUL before it: Brink's follows "@@" with
// none between.
std::vector<std::pair<std::uintptr_t, std::string>> AnchorStrings(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map) {
    std::vector<std::pair<std::uintptr_t, std::string>> out;
    for (std::uintptr_t end : cameraunlock::memory::FindBytes(mem, map.readonly, std::string(kTail) + '\0')) {
        std::uintptr_t start = end;
        for (int i = 0; i < 256; ++i) {
            char c = 0;
            if (!mem.Get(start - 1, c) || !NameChar(c)) break;
            --start;
        }
        const std::string text = mem.Ascii(start, 512);
        if (!text.empty()) out.emplace_back(start, text);
    }
    return out;
}

// Every string in constant data that holds `text`, by where it starts.
std::vector<std::uintptr_t> StringsHolding(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const std::string& text) {
    std::vector<std::uintptr_t> out;
    for (std::uintptr_t at : cameraunlock::memory::FindBytes(mem, map.readonly, text)) {
        std::uintptr_t start = at;
        for (std::size_t i = 0; i < 256; ++i) {
            char c = 0;
            if (!mem.Get(start - 1, c) || c == '\0') break;
            --start;
        }
        out.push_back(start);
    }
    return out;
}

Generation GenerationOf(const std::string& anchor) {
    return anchor.find("RenderScene") != std::string::npos ? Generation::Tech4 : Generation::Later;
}

}  // namespace

DiscoveryResult Discover(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, [[maybe_unused]] const cameraunlock::memory::CodeMap& code) {
    DiscoveryResult result;
    const auto anchors = AnchorStrings(mem, map);
    if (anchors.empty()) {
        result.why = std::string("no string ends in \"") + kTail + "\": not an id Tech renderer";
        return result;
    }

#if !defined(_WIN64)
    const std::vector<std::uintptr_t> entries = FunctionEntries(mem, map);
#endif
    // The function each place naming the string at `text` belongs to.
    const auto rootsNaming = [&](std::uintptr_t text) {
        std::set<std::uintptr_t> out;
#if defined(_WIN64)
        for (const idt::LeaRef& ref : idt::RipLeaRefs(mem, map.code, {text}))
            // A cold fragment chains back to its function's start.
            if (const std::uintptr_t root = code.RootOf(ref.at)) out.insert(root);
#else
        for (std::uintptr_t ref : AbsoluteRefs(mem, map.code, text))
            if (const std::uintptr_t root = EntryBefore(entries, ref, kMaxFunction)) out.insert(root);
#endif
        return out;
    };
    std::map<std::uintptr_t, const std::string*> roots;
    for (const auto& anchor : anchors)
        for (std::uintptr_t root : rootsNaming(anchor.first)) roots.emplace(root, &anchor.second);
    if (roots.empty()) {
        result.why = "no function names \"" + anchors.front().second + "\"";
        return result;
    }
    std::string narrowed;
    if (roots.size() > 1) {
        // Indiana Jones and the Great Circle inlines the check into eleven
        // functions besides idRenderWorldLocal::Render, each its own function
        // in the unwind table. Render is the one that also inverts the
        // view's projection matrix and names its failure.
        std::set<std::uintptr_t> inverting;
        for (std::uintptr_t text : StringsHolding(mem, map, kInvert))
            for (std::uintptr_t root : rootsNaming(text)) inverting.insert(root);
        std::map<std::uintptr_t, const std::string*> both;
        for (const auto& [root, anchor] : roots)
            if (inverting.count(root)) both.emplace(root, anchor);
        if (both.size() != 1) {
            result.why = std::to_string(roots.size()) + " functions name the bad FOVs check, and " + std::to_string(both.size()) +
                         " of them name \"" + kInvert + "\" as well, not one";
            return result;
        }
        narrowed = std::to_string(roots.size()) + " functions name the bad FOVs check; the one that also names \"" + kInvert +
                   "\" is taken";
        roots = std::move(both);
    }

    Discovery d;
    d.anchor = *roots.begin()->second;
    d.narrowed = std::move(narrowed);
    d.generation = GenerationOf(d.anchor);
    d.render = roots.begin()->first;
#if !defined(_WIN64)
    {
        const auto next = std::upper_bound(entries.begin(), entries.end(), d.render);
        const std::uintptr_t end = next == entries.end() ? d.render + kMaxFunction : *next;
        const std::optional<std::uint32_t> popped = PoppedBytes(mem, map, d.render, end);
        if (!popped) {
            result.why = "the returns of the function at " + Hex(d.render - map.base) + " do not agree on what they pop";
            return result;
        }
        d.stackBytes = *popped;
    }
    if (d.generation == Generation::Tech4) {
        FindTech4Functions(mem, map, entries, d);
    }
#else
    if (d.generation == Generation::Tech4) {
        d.updateLightDefWhy = d.traceWhy = d.renderSpriteWhy = d.guiWhy = d.viewIdWhy = "only looked for in a 32-bit game";
    } else {
        std::set<std::uintptr_t> sprite;
        for (std::uintptr_t text : cameraunlock::memory::FindCString(mem, map.readonly, kSprite))
            for (std::uintptr_t root : rootsNaming(text)) sprite.insert(root);
        if (sprite.size() == 1) d.renderSprite = *sprite.begin();
        else d.renderSpriteWhy = std::to_string(sprite.size()) + " functions name \"" + kSprite + "\", not one";
    }
#endif
    result.found = std::move(d);
    return result;
}

std::vector<std::string> Describe(const Discovery& d, const cameraunlock::memory::ModuleMap& map) {
    std::vector<std::string> out;
    if (!d.narrowed.empty()) out.push_back("render: " + d.narrowed);
    out.push_back("render: \"" + d.anchor + "\" names the function at RVA " + Hex(d.render - map.base) + " (" +
                  (d.generation == Generation::Tech4 ? "id Tech 4, RenderScene(view)" : "id Tech 5 or later") + ")");
    if (d.stackBytes) out.push_back("render: it pops " + std::to_string(d.stackBytes) + " bytes of stack arguments");
    if (d.generation != Generation::Tech4) {
        out.push_back(d.renderSprite ? "hud: idSWF::RenderSprite at RVA " + Hex(d.renderSprite - map.base)
                                     : "hud: no RenderSprite: " + d.renderSpriteWhy);
        return out;
    }
    const auto at = [](std::int32_t v) { return Hex(static_cast<std::uint32_t>(v)); };
    out.push_back(d.updateLightDef ? "light: UpdateLightDef at RVA " + Hex(d.updateLightDef - map.base) + "; renderLight_t axis +" + at(d.light.axis) +
                                         ", origin +" + at(d.light.origin) + ", allowLightInViewID +" + at(d.light.allowInView) +
                                         ", point light flag +" + at(d.light.pointLight)
                                   : "light: no UpdateLightDef: " + d.updateLightDefWhy);
    out.push_back(d.viewIdAt >= 0 ? "view: renderView_t's viewID at +" + at(d.viewIdAt) : "view: no viewID: " + d.viewIdWhy);
    out.push_back(d.trace ? "trace: Trace at RVA " + Hex(d.trace - map.base) + ", pops " + std::to_string(d.traceStackBytes) +
                                "; modelTrace_t fraction +0, point +4, normal +" + at(d.traceNormal) + ", written to +" + at(d.traceBytes) +
                                (d.worldVtable ? ", traced only through a world with idRenderWorldLocal's vtable at RVA " + Hex(d.worldVtable - map.base) : "")
                          : "trace: no Trace: " + d.traceWhy);
    out.push_back(d.renderSprite ? "hud: idSWF::RenderSprite at RVA " + Hex(d.renderSprite - map.base) + ", swfRenderState_t tx +" + at(d.spriteTx)
                                 : "hud: no RenderSprite: " + d.renderSpriteWhy);
    out.push_back(d.guiRedraw ? "hud: idUserInterfaceLocal::Redraw at RVA " + Hex(d.guiRedraw - map.base) + " (name +" +
                                    Hex(static_cast<std::uintptr_t>(d.guiNameAt)) + ", desktop +" +
                                    Hex(static_cast<std::uintptr_t>(d.guiDesktopAt)) + "), idWindow::Redraw at RVA " +
                                    Hex(d.windowRedraw - map.base)
                              : "hud: no GUI Redraw: " + d.guiWhy);
    return out;
}

}  // namespace uht::idtech
