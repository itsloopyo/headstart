// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "discovery.h"

#include <algorithm>
#include <cstring>
#include <iterator>
#include <map>
#include <optional>
#include <set>
#include <stdexcept>
#include <tuple>

#include <hde/hde32.h>

namespace uht::source {

RenderBoundary FindRenderBoundary(const Image& client) {
    const std::vector<std::uint32_t> tables = client.Vtables(".?AVCViewRender@@");
    if (tables.size() != 1)
        throw std::runtime_error("client.dll has " + std::to_string(tables.size()) + " CViewRender vtables, not one");
    RenderBoundary b;
    b.vtable = tables[0];
    const std::vector<std::uint32_t> methods = client.Methods(b.vtable, 96);
    const std::uint32_t marker = client.String("CViewRender::Render");
    if (!marker) throw std::runtime_error("client.dll has no \"CViewRender::Render\" telemetry");

    std::set<std::uint32_t> renders;
    for (std::uint32_t m : methods)
        if (const std::optional<Walk> w = TryWalk(client, m, 0x10000); w && w->immediates.count(marker)) renders.insert(m);
    if (renders.size() != 1)
        throw std::runtime_error(std::to_string(renders.size()) + " CViewRender methods open the CViewRender::Render span, not one");
    b.render = *renders.begin();

    // Render calls RenderView through its own vtable, or directly where the
    // compiler saw the final override.
    const Walk render = WalkFunction(client, b.render);
    std::set<std::uint32_t> callees;
    for (std::uint32_t target : render.calls)
        if (std::find(methods.begin(), methods.end(), target) != methods.end()) callees.insert(target);
    for (std::uint32_t offset : render.thisCalls)
        if (offset % 4 == 0 && offset / 4 < methods.size()) callees.insert(methods[offset / 4]);

    std::vector<std::pair<std::uint32_t, int>> views;
    for (std::uint32_t target : callees) {
        const std::optional<Walk> w = TryWalk(client, target, 0x10000);
        if (!w || w->returns.size() != 1) continue;
        const std::uint16_t pops = *w->returns.begin();
        if (pops == 12 || pops == 16) views.emplace_back(target, pops / 4);
    }
    if (views.size() != 1)
        throw std::runtime_error(std::to_string(views.size()) +
                                 " CViewRender methods that Render calls take three or four stack arguments, not one");
    b.renderView = views[0].first;
    b.arguments = views[0].second;
    b.renderViewSlot = static_cast<int>(std::find(methods.begin(), methods.end(), b.renderView) - methods.begin());
    return b;
}

std::vector<std::string> Describe(const RenderBoundary& b, const Image& client) {
    const std::uint32_t base = client.Base();
    return {
        "CViewRender vtable at RVA " + Hex(b.vtable - base),
        "CViewRender::Render at RVA " + Hex(b.render - base),
        "CViewRender::RenderView at RVA " + Hex(b.renderView - base) + ", slot " + std::to_string(b.renderViewSlot) + ", " +
            std::to_string(b.arguments) + " stack arguments",
    };
}

std::uint32_t FindCrosshair(const Image& client, std::string& why) {
    std::set<std::uint32_t> found;
    const std::vector<Image::Vtable> tables = client.AllVtables(".?AVCHudCrosshair@@");
    if (tables.empty()) {
        why = "client.dll has no CHudCrosshair";
        return 0;
    }
    for (const Image::Vtable& v : tables)
        for (std::uint32_t method : client.Methods(v.table, 600)) {
            const std::optional<Walk> m = TryWalk(client, method, 0x10000);
            if (!m) continue;
            for (std::uint32_t target : m->calls) {
                const std::optional<Walk> w = TryWalk(client, target, 0x1000);
                if (w && Pops(*w, 0) && w->immediates.count(kShotMask)) found.insert(target);
            }
        }
    if (found.size() != 1) {
        why = std::to_string(found.size()) + " functions CHudCrosshair calls trace with MASK_SHOT and return to a cdecl caller, not one";
        return 0;
    }
    return *found.begin();
}

namespace {

// `mov eax, [g]; ret` (A1 g C3), or with `inc eax` before the ret (A1 g 40 C3)
// when `inc`: g when it is writable data, else 0.
std::uint32_t LoadedGlobal(const Image& image, std::uint32_t at, bool inc) {
    const std::uint32_t size = inc ? 7 : 6;
    if (!image.InCode(at) || !image.InImage(at, size)) return 0;
    const auto* b = static_cast<const std::uint8_t*>(image.Ptr(at));
    if (b[0] != 0xA1 || (inc && b[5] != 0x40) || b[size - 1] != 0xC3) return 0;
    std::uint32_t g;
    std::memcpy(&g, b + 1, sizeof(g));
    return image.InWritable(g, 4) ? g : 0;
}


struct Slot {
    std::uint32_t offset;
    std::size_t index;
    std::uint32_t method;
    std::uint32_t table;
};

// The width and height getters are a handful of bytes around one call each;
// keyed by getter, the function it calls.
std::map<std::uint32_t, std::uint32_t> SizeGetters(const Image& client, std::uint32_t method) {
    std::map<std::uint32_t, std::uint32_t> out;
    for (std::uint32_t target : WalkFunction(client, method).calls) {
        const std::optional<Walk> g = TryWalk(client, target, 0x40);
        if (g && Pops(*g, 0) && g->end - target <= 0x20 && g->calls.size() == 1)
            out[target] = *g->calls.begin();
    }
    return out;
}

int Calling(const std::map<std::uint32_t, std::uint32_t>& getters, std::uint32_t inner) {
    int n = 0;
    for (const auto& [g, called] : getters) n += called == inner;
    return n;
}

// The one function two of `method`'s small callees both call: GetScreenSize
// behind the width and height getters. 0 when there is none or several.
std::uint32_t SharedSizeCall(const Image& client, std::uint32_t method) {
    const std::map<std::uint32_t, std::uint32_t> getters = SizeGetters(client, method);
    std::set<std::uint32_t> shared;
    for (const auto& [g, inner] : getters)
        if (Calling(getters, inner) == 2) shared.insert(inner);
    return shared.size() == 1 ? *shared.begin() : 0;
}

// The Paint of the HUD class `name` (its RTTI name `rtti`), in the slot
// `paint` holds in CHudCrosshair's table, and that table of the class's in
// `table`: nullopt when the build has no such class, 0 with `why` when it has
// one that does not override that slot.
std::optional<std::uint32_t> OwnPaint(const Image& client, const char* rtti, const char* name, const Slot& paint, std::uint32_t& table,
                                      std::string& why) {
    for (const Image::Vtable& v : client.AllVtables(rtti)) {
        if (v.offset != paint.offset) continue;
        const std::vector<std::uint32_t> methods = client.Methods(v.table, 600);
        if (paint.index >= methods.size() || methods[paint.index] == paint.method) {
            why = std::string(name) + " has no Paint of its own in slot " + std::to_string(paint.index);
            return 0;
        }
        table = v.table;
        return methods[paint.index];
    }
    return std::nullopt;
}

std::optional<std::uint32_t> QuickInfoPaint(const Image& client, const Slot& paint, std::uint32_t& table, std::string& why) {
    return OwnPaint(client, ".?AVCHUDQuickInfo@@", "CHUDQuickInfo", paint, table, why);
}

// The Paints a HUD class has in `paint`'s slot when it has none of its own:
// CHudCrosshair's and vgui::Panel's.
std::set<std::uint32_t> InheritedPaints(const Image& client, const Slot& paint) {
    std::set<std::uint32_t> inherited{paint.method};
    for (const Image::Vtable& v : client.AllVtables(".?AVPanel@vgui@@")) {
        const std::vector<std::uint32_t> methods = client.Methods(v.table, 600);
        if (v.offset == 0 && paint.index < methods.size()) inherited.insert(methods[paint.index]);
    }
    return inherited;
}

// Portal's and Portal 2's CHudPortalCrosshair draws its piece of the reticle
// centred inside its own Paint (portal-headtracking src/crosshair_hook.h:16-17),
// on the screen width and height getters the other Paints call (read off
// Portal's client.dll, where its Paint is at RVA 0x238700 as the mod's
// src/builds/steam_offsets.cpp:71 has it, and Portal 2's), so its Paint is
// armed beside theirs. Adds nothing where client.dll has no such class; where
// its Paint is not shaped so, adds nothing and says why in `out.missed`, the
// other pieces still moved. `getDrawPosition` is the one the crosshair goes
// through, 0 where there is none: a Paint that asks it is moved there already.
void AddPortalCrosshair(const Image& client, const Slot& paint, Va getDrawPosition, PaintedCrosshair& out) {
    std::uint32_t table = 0;
    std::string why;
    const std::optional<std::uint32_t> own = OwnPaint(client, ".?AVCHudPortalCrosshair@@", "CHudPortalCrosshair", paint, table, why);
    if (!own) return;
    const auto missed = [&](const std::string& reason) { out.missed = "CHudPortalCrosshair's piece of the reticle stays centred: " + reason; };
    if (!*own || InheritedPaints(client, paint).count(*own)) return missed("it has no Paint of its own in slot " + std::to_string(paint.index));
    if (getDrawPosition) {
        const std::optional<Walk> w = TryWalk(client, *own, 0x10000);
        if (w && w->calls.count(getDrawPosition)) return missed("its Paint at " + Hex(*own) + " asks GetDrawPosition, which moves it already");
    }
    if (Calling(SizeGetters(client, *own), out.getScreenSize) != 2)
        return missed("its Paint at " + Hex(*own) + " does not call the screen width and height getters the other crosshair Paints call");
    out.paints.push_back({*own, "CHudPortalCrosshair::Paint", table});
}

// CHudWeapon's own method in CHudCrosshair::Paint's slot: its Paint, which has
// the active weapon Redraw and so DrawCrosshair. Method 0 when it has none of
// its own (the slot holds CHudCrosshair's or vgui::Panel's Paint, or there is
// no such class), so the weapon's crosshair is drawn some other way.
PaintedCrosshair::Paint HudWeaponPaint(const Image& client, const Slot& paint) {
    const std::set<std::uint32_t> inherited = InheritedPaints(client, paint);
    for (const Image::Vtable& v : client.AllVtables(".?AVCHudWeapon@@")) {
        if (v.offset != paint.offset) continue;
        const std::vector<std::uint32_t> methods = client.Methods(v.table, 600);
        if (paint.index < methods.size() && !inherited.count(methods[paint.index]))
            return {methods[paint.index], "CHudWeapon::Paint", v.table};
    }
    return {};
}

}  // namespace

PaintedCrosshair FindQuickInfo(const Image& client, std::uint32_t getDrawPosition, std::string& why) {
    std::vector<Slot> paints;
    for (const Image::Vtable& v : client.AllVtables(".?AVCHudCrosshair@@")) {
        const std::vector<std::uint32_t> methods = client.Methods(v.table, 600);
        for (std::size_t i = 0; i < methods.size(); ++i) {
            const std::optional<Walk> w = TryWalk(client, methods[i], 0x10000);
            if (w && w->calls.count(getDrawPosition)) paints.push_back({v.offset, i, methods[i], v.table});
        }
    }
    if (paints.size() != 1) {
        why = std::to_string(paints.size()) + " CHudCrosshair methods call GetDrawPosition, not one Paint";
        return {};
    }
    PaintedCrosshair out;
    out.panel = {paints[0].method, "CHudCrosshair::Paint", paints[0].table};
    std::uint32_t quickTable = 0;
    const std::optional<std::uint32_t> quick = QuickInfoPaint(client, paints[0], quickTable, why);
    if (!quick) why = "client.dll has no CHUDQuickInfo";
    if (!quick || !*quick) return out;
    const std::uint32_t size = SharedSizeCall(client, *quick);
    if (!size) {
        why = "CHUDQuickInfo::Paint at " + Hex(*quick) + " has no one function two of its small callees both call";
        return out;
    }
    out.getScreenSize = size;
    out.paints.push_back({*quick, "CHUDQuickInfo::Paint", quickTable});
    AddPortalCrosshair(client, paints[0], getDrawPosition, out);
    return out;
}

PaintedCrosshair FindPaintedCrosshair(const Image& client, std::string& why) {
    const std::vector<Image::Vtable> crosshair = client.AllVtables(".?AVCHudCrosshair@@");
    if (crosshair.empty()) {
        why = "client.dll has no CHudCrosshair";
        return {};
    }
    std::vector<Slot> paints;
    for (const Image::Vtable& v : crosshair) {
        const std::vector<std::uint32_t> methods = client.Methods(v.table, 600);
        for (std::size_t i = 0; i < methods.size(); ++i) {
            const std::optional<Walk> w = TryWalk(client, methods[i], 0x10000);
            if (w && Pops(*w, 0) && w->immediates.count(kShotMask))
                paints.push_back({v.offset, i, methods[i], v.table});
        }
    }
    if (paints.empty()) {
        // A mark at the centre with no trace (INFRA): the Paint that works the
        // centre out from the screen size.
        std::set<std::uint32_t> seen;
        for (const Image::Vtable& v : crosshair) {
            const std::vector<std::uint32_t> methods = client.Methods(v.table, 600);
            for (std::size_t i = 0; i < methods.size(); ++i) {
                const std::optional<Walk> w = TryWalk(client, methods[i], 0x10000);
                if (w && Pops(*w, 0) && SharedSizeCall(client, methods[i]) && seen.insert(methods[i]).second)
                    paints.push_back({v.offset, i, methods[i], v.table});
            }
        }
        if (paints.size() != 1) {
            why = "no CHudCrosshair method traces with MASK_SHOT itself, and " + std::to_string(paints.size()) +
                  " work a centre out from the screen size, not one";
            return {};
        }
    }
    if (paints.size() != 1) {
        why = std::to_string(paints.size()) + " CHudCrosshair methods trace with MASK_SHOT themselves, not one";
        return {};
    }
    const Slot paint = paints[0];

    PaintedCrosshair out;
    out.panel = {paint.method, "CHudCrosshair::Paint", paint.table};
    out.getScreenSize = SharedSizeCall(client, paint.method);
    if (!out.getScreenSize) {
        why = "CHudCrosshair::Paint at " + Hex(paint.method) + " has no one function two of its small callees both call";
        return out;
    }
    out.paints.push_back(out.panel);

    std::uint32_t quickTable = 0;
    const std::optional<std::uint32_t> quick = QuickInfoPaint(client, paint, quickTable, why);
    if (quick) {
        if (!*quick) return {.panel = out.panel};
        if (Calling(SizeGetters(client, *quick), out.getScreenSize) != 2) {
            why = "CHUDQuickInfo's slot " + std::to_string(paint.index) + " at " + Hex(*quick) +
                  " does not call the screen width and height getters CHudCrosshair::Paint calls";
            return {.panel = out.panel};
        }
        out.paints.push_back({*quick, "CHUDQuickInfo::Paint", quickTable});
    }
    AddPortalCrosshair(client, paint, 0, out);
    if (const PaintedCrosshair::Paint weapon = HudWeaponPaint(client, paint); weapon.method) out.paints.push_back(weapon);
    return out;
}

TargetedCrosshair FindTargetedCrosshair(const Image& client, std::string& why) {
    const std::vector<Image::Vtable> targeted = client.AllVtables(".?AVCTargeted@@");
    if (targeted.empty()) {
        why = "client.dll has no CTargeted";
        return {};
    }
    std::set<std::uint32_t> seen;
    std::vector<TargetedCrosshair> found;
    for (const Image::Vtable& v : targeted)
        for (const std::uint32_t m : client.Methods(v.table, 600)) {
            if (!seen.insert(m).second) continue;
            const std::optional<Walk> w = TryWalk(client, m, 0x10000);
            if (!w || !Pops(*w, 0)) continue;
            std::vector<std::pair<std::uint32_t, std::uint32_t>> getters;  // (global, getter)
            for (const std::uint32_t target : w->calls)
                if (const std::uint32_t g = LoadedGlobal(client, target, false)) getters.emplace_back(g, target);
            if (getters.size() != 2) continue;
            std::sort(getters.begin(), getters.end());
            if (getters[1].first - getters[0].first != 4) continue;
            found.push_back({m, {getters[0].second, getters[1].second}});
        }
    if (found.size() != 1) {
        why = std::to_string(found.size()) + " CTargeted methods pop nothing and call two getters of adjacent globals, not one";
        return {};
    }
    return found[0];
}

std::uint32_t FindWeaponCrosshairPaint(const Image& client, std::string& why) {
    const std::vector<Image::Vtable> crosshair = client.AllVtables(".?AVCHudCrosshair@@");
    if (crosshair.empty()) {
        why = "client.dll has no CHudCrosshair";
        return 0;
    }
    const std::vector<std::uint32_t> weapons = client.Vtables(".?AVC_BaseCombatWeapon@@");
    if (weapons.size() != 1) {
        why = "client.dll has " + std::to_string(weapons.size()) + " C_BaseCombatWeapon vtables, not one";
        return 0;
    }
    const std::vector<std::uint32_t> weapon = client.Methods(weapons[0], 1024);
    // Whether C_BaseCombatWeapon's method at byte `offset` is a few bytes
    // that either return or go on, by a jump through a vtable, to another
    // slot of the weapon's: `if (draw) jmp [vtable + other]; ret`.
    const auto forwards = [&](std::uint32_t offset) {
        if (offset % 4 != 0 || offset < 0x100 || offset / 4 >= weapon.size()) return false;
        const std::uint32_t m = weapon[offset / 4];
        bool returns = false;
        std::uint32_t onward = 0;
        for (std::uint32_t at = m; at < m + 0x30 && client.InCode(at);) {
            hde32s h{};
            const unsigned len = hde32_disasm(client.Ptr(at), &h);
            if (h.flags & F_ERROR) return false;
            if (h.opcode == 0xC3) returns = true;
            if (h.opcode == 0xFF && h.modrm_reg == 4 && h.modrm_mod == 2 && h.modrm_rm != 4) onward = h.disp.disp32;
            if (h.opcode == 0xCC || (returns && onward)) break;
            at += len;
        }
        return returns && onward % 4 == 0 && onward >= 0x100 && onward / 4 < weapon.size() && onward != offset;
    };
    std::set<std::uint32_t> found;
    for (const Image::Vtable& v : crosshair)
        for (std::uint32_t method : client.Methods(v.table, 600)) {
            const std::optional<Walk> w = TryWalk(client, method, 0x10000);
            if (!w || !Pops(*w, 0)) continue;
            for (std::uint32_t d : w->immediates)
                if (forwards(d)) {
                    found.insert(method);
                    break;
                }
        }
    if (found.size() != 1) {
        why = std::to_string(found.size()) +
              " CHudCrosshair methods call the weapon at a C_BaseCombatWeapon method that forwards to another of its slots, not one";
        return 0;
    }
    return *found.begin();
}

namespace {

// The surface's methods walked, and the slot k of DrawSetColor(Color) whose
// next is DrawSetColor(int r, int g, int b, int a); nothing with `why`.
std::optional<std::size_t> FindSetColorPair(const Image& surface, const std::vector<std::uint32_t>& methods,
                                            std::vector<std::optional<Walk>>& walks, std::string& why) {
    walks.reserve(methods.size());
    for (std::uint32_t m : methods) walks.push_back(TryWalk(surface, m, 0x2000));
    const auto pops = [&](std::size_t i, std::uint16_t n) {
        return i < walks.size() && walks[i] && Pops(*walks[i], n);
    };
    // DrawSetColor(int r, int g, int b, int a) stores the colour and calls
    // nothing; DrawSetColor(Color) splits its one argument and calls it.
    std::vector<std::size_t> pairs;
    for (std::size_t i = 0; i + 1 < methods.size(); ++i)
        if (pops(i, 4) && walks[i]->thisCalls.count(static_cast<std::uint32_t>(4 * (i + 1))) && pops(i + 1, 16) &&
            walks[i + 1]->calls.empty() && walks[i + 1]->thisCalls.empty() && walks[i + 1]->end - methods[i + 1] <= 0x30)
            pairs.push_back(i);
    if (pairs.size() != 1) {
        why = std::to_string(pairs.size()) +
              " adjacent pairs of surface methods are shaped like DrawSetColor(Color) calling DrawSetColor(int r, int g, int b, int a), "
              "not one";
        return std::nullopt;
    }
    return pairs[0];
}

}  // namespace

SurfaceFill FindSurfaceFill(const Image& surface, const std::vector<std::uint32_t>& methods, std::string& why) {
    std::vector<std::optional<Walk>> walks;
    const std::optional<std::size_t> k = FindSetColorPair(surface, methods, walks, why);
    if (!k) return {};
    const std::size_t rect = *k + 2;
    if (!(rect < walks.size() && walks[rect] && Pops(*walks[rect], 16))) {
        why = "DrawFilledRect (slot " + std::to_string(rect) + ", after DrawSetColor in slots " + std::to_string(*k) + " and " +
              std::to_string(*k + 1) + ") does not pop 16";
        return {};
    }
    return {static_cast<int>(*k + 1), static_cast<int>(rect)};
}

int FindTextFlush(const Image& surface, const std::vector<std::uint32_t>& methods, std::string& why) {
    std::vector<std::optional<Walk>> walks;
    const std::optional<std::size_t> k = FindSetColorPair(surface, methods, walks, why);
    if (!k || !*k) return -1;
    std::vector<std::size_t> found;
    for (std::size_t i = *k + 4; i < walks.size(); ++i)
        if (walks[*k - 1] && walks[*k - 1]->thisCalls.count(static_cast<std::uint32_t>(4 * i)) && walks[i - 2] && Pops(*walks[i - 2], 12) &&
            walks[i - 1] && Pops(*walks[i - 1], 8) && walks[i] && Pops(*walks[i], 0))
            found.push_back(i);
    if (found.size() == 1) return static_cast<int>(found[0]);
    why = "PopMakeCurrent (slot " + std::to_string(*k - 1) + ") calls " + std::to_string(found.size()) + " methods in DrawFlushText's place, not one";
    return -1;
}

SurfaceDraws FindSurfaceDraws(const Image& surface, const std::vector<std::uint32_t>& methods, std::string& why) {
    std::vector<std::optional<Walk>> walks;
    const std::optional<std::size_t> found = FindSetColorPair(surface, methods, walks, why);
    if (!found) return {};
    const std::size_t k = *found;
    const auto pops = [&](std::size_t i, std::uint16_t n) {
        return i < walks.size() && walks[i] && Pops(*walks[i], n);
    };
    SurfaceDraws d;
    const struct {
        int* slot;
        std::size_t at;
        std::uint16_t pops;
        const char* name;
    } layout[] = {
        {&d.filledRect, k + 2, 16, "DrawFilledRect"},
        {&d.outlinedRect, k + 4, 16, "DrawOutlinedRect"},
        {&d.line, k + 5, 16, "DrawLine"},
        {&d.polyLine, k + 6, 12, "DrawPolyLine"},
    };
    for (const auto& l : layout) {
        if (!pops(l.at, l.pops)) {
            why = std::string(l.name) + " (slot " + std::to_string(l.at) + ", after DrawSetColor in slots " + std::to_string(k) + " and " +
                  std::to_string(k + 1) + ") does not pop " + std::to_string(l.pops);
            return {};
        }
        *l.slot = static_cast<int>(l.at);
    }
    std::vector<std::size_t> circles;
    for (std::size_t i = 0; i < methods.size(); ++i)
        if (pops(i, 16) && walks[i]->sinCos) circles.push_back(i);
    if (circles.size() != 1) {
        why = std::to_string(circles.size()) + " surface methods pop 16 and use fsin, fcos or fsincos like DrawOutlinedCircle, not one";
        return {};
    }
    d.outlinedCircle = static_cast<int>(circles[0]);
    return d;
}

std::uint32_t ConVarNamed(const Image& client, const char* name, std::string& why) {
    std::uint32_t text = 0;
    try {
        text = client.String(name);
    } catch (const std::runtime_error& e) {
        why = e.what();
        return 0;
    }
    if (!text) {
        why = std::string("client.dll has no \"") + name + "\" string";
        return 0;
    }
    std::uint8_t push[5] = {0x68};
    std::memcpy(push + 1, &text, sizeof(text));
    std::set<std::uint32_t> objects;
    for (std::uint32_t at : client.FindAll(push, sizeof(push))) {
        if (!client.InCode(at)) continue;
        for (std::uint32_t p = at + sizeof(push); p < at + sizeof(push) + 0x10 && client.InCode(p);) {
            hde32s h{};
            const unsigned len = hde32_disasm(client.Ptr(p), &h);
            if (h.flags & F_ERROR) break;
            if (h.opcode == 0xB9) {
                if (client.InWritable(h.imm.imm32, 4)) objects.insert(h.imm.imm32);
                break;
            }
            if (h.opcode == 0xE8 || h.opcode == 0xC3 || h.opcode == 0xC2 || h.opcode == 0xE9 || h.opcode == 0xEB) break;
            p += len;
        }
    }
    if (objects.size() != 1) {
        why = std::to_string(objects.size()) + " objects are constructed as the " + name + " ConVar, not one";
        return 0;
    }
    return *objects.begin();
}

namespace {

// The one function reading the ConVar `name` that pops `pops` bytes. 0 with
// what was missing in `why`.
std::uint32_t FunctionReadingConVar(const Image& client, const char* name, std::uint16_t pops, std::string& why) {
    const std::uint32_t cvar = ConVarNamed(client, name, why);
    if (!cvar) return 0;
    std::vector<std::uint32_t> found;
    for (std::uint32_t f : FunctionsHolding(client, cvar, 0x2000)) {
        const std::optional<Walk> w = TryWalk(client, f, 0x4000);
        if (w && Pops(*w, pops)) found.push_back(f);
    }
    if (found.size() != 1) {
        why = std::to_string(found.size()) + " functions reading " + name + " at " + Hex(cvar) + " pop " + std::to_string(pops) + ", not one";
        return 0;
    }
    return found[0];
}

}  // namespace

std::uint32_t FindDeferredFlashlight(const Image& client, std::string& why) {
    return FunctionReadingConVar(client, "gb_flashlight_PosX", 20, why);
}

std::uint32_t FindHeldFlashlight(const Image& client, std::string& why) {
    return FunctionReadingConVar(client, "infra_flashlight_fov", 28, why);
}

std::vector<std::uint32_t> FunctionsNaming(const Image& client, const char* text, std::uint32_t reach) {
    const std::uint32_t marker = client.String(text);
    if (!marker) return {};
    return FunctionsHolding(client, marker, reach);
}

std::vector<std::uint32_t> FunctionsHolding(const Image& client, std::uint32_t marker, std::uint32_t reach) {
    // An E8 byte inside an instruction gives a target mid-function, whose walk
    // can pass the reference too. MSVC starts a function on a 16-byte boundary
    // after the padding or the return that ends the one before it, and the
    // lowest such start whose walk holds the reference is the function's own.
    const auto starts = [&](std::uint32_t at) {
        if (at % 16 != 0 || !client.InCode(at - 3)) return false;
        const auto* b = static_cast<const std::uint8_t*>(client.Ptr(at - 3));
        return b[2] == 0xCC || b[2] == 0xC3 || b[0] == 0xC2;
    };
    std::set<std::uint32_t> found;
    for (std::uint32_t ref : client.FindAll(&marker, sizeof(marker))) {
        if (!client.InCode(ref)) continue;
        for (std::uint32_t entry : client.CallTargets(ref > reach ? ref - reach : 0, ref)) {
            if (!starts(entry)) continue;
            const std::optional<Walk> w = TryWalk(client, entry, reach + 0x100);
            if (w && w->immediates.count(marker)) {
                found.insert(entry);
                break;
            }
        }
    }
    return {found.begin(), found.end()};
}

Flashlight FindFlashlight(const Image& client, std::string& why) {
    // INFRA's CFlashlightEffect has no virtual method, so no vtable; its
    // UpdateLight is the ten-argument kind.
    const std::vector<std::uint32_t> tables = client.Vtables(".?AVCFlashlightEffect@@");
    if (tables.size() > 1) {
        why = "client.dll has " + std::to_string(tables.size()) + " CFlashlightEffect vtables, not one";
        return {};
    }
    std::vector<std::uint32_t> found;
    if (!tables.empty()) {
        for (std::uint32_t method : client.Methods(tables[0], 16))
            if (Pops(WalkFunction(client, method), 20)) found.push_back(method);
        if (found.size() == 1) return {found, false};
        if (found.size() > 1) {
            why = std::to_string(found.size()) + " CFlashlightEffect methods pop five stack arguments, not one";
            return {};
        }
    }
    Flashlight out;
    out.byEntity = true;
    for (std::uint32_t f : FunctionsNaming(client, "CFlashlightEffect::UpdateLight", 0x200)) {
        const std::optional<Walk> w = TryWalk(client, f, 0x1000);
        if (w && Pops(*w, 40)) out.updateLights.push_back(f);
    }
    if (!out.updateLights.empty()) return out;
    if (tables.empty()) {
        why = "client.dll's CFlashlightEffect has no vtable, and no function opening the CFlashlightEffect::UpdateLight span pops ten";
        return {};
    }

    // Garry's Mod: the six-argument method, every player's, told apart by the
    // owner the effect was made for.
    for (std::uint32_t method : client.Methods(tables[0], 16))
        if (Pops(WalkFunction(client, method), 24)) found.push_back(method);
    if (found.size() != 1) {
        why = "no CFlashlightEffect method pops five stack arguments, no function opening the CFlashlightEffect::UpdateLight span pops "
              "ten, and " +
              std::to_string(found.size()) + " methods pop six, not one";
        return {};
    }
    std::set<std::uint32_t> fields;
    for (std::uint32_t f : FunctionsHolding(client, tables[0], 0x40)) {
        const std::optional<Walk> w = TryWalk(client, f, 0x200);
        if (!w || !Pops(*w, 4)) continue;
        if (const std::uint32_t field = StoredArgumentField(client, f)) fields.insert(field);
    }
    if (fields.size() != 1) {
        why = "CFlashlightEffect::UpdateLight at " + Hex(found[0]) + " pops six, and " + std::to_string(fields.size()) +
              " fields hold the entity index a CFlashlightEffect constructor taking one argument stores, not one";
        return {};
    }
    out.byEntity = false;
    out.updateLights = found;
    out.ownerField = *fields.begin();
    return out;
}

std::uint32_t StoredArgumentField(const Image& image, std::uint32_t ctor) {
    const Walk w = WalkFunction(image, ctor, 0x200);
    // The store is the instruction right after the load, as MSVC emits a
    // member initialised from an argument, and goes through a register that
    // holds `this` (ecx, or the one ecx was copied to), all four bytes.
    int loaded = -1;  // the register the instruction before loaded the first stack argument into
    std::set<int> self{1};  // ecx
    std::set<std::uint32_t> fields;
    for (std::uint32_t at = ctor; at < w.end && image.InCode(at);) {
        hde32s h{};
        const unsigned len = hde32_disasm(image.Ptr(at), &h);
        if (h.flags & F_ERROR) break;
        const bool wide = !(h.flags & F_PREFIX_66);
        const bool disp8 = h.modrm_mod == 1 && h.modrm_rm != 4;
        if (h.opcode == 0x89 && wide && disp8 && self.count(h.modrm_rm) && static_cast<int>(h.modrm_reg) == loaded &&
            h.disp.disp8 > 0 && h.disp.disp8 < 0x80)
            fields.insert(h.disp.disp8);
        if (h.opcode == 0x8B && wide && h.modrm_mod == 3 && self.count(h.modrm_rm)) self.insert(h.modrm_reg);  // mov reg, this
        loaded = h.opcode == 0x8B && wide && disp8 && h.modrm_rm == 5 && h.disp.disp8 == 8 ? static_cast<int>(h.modrm_reg) : -1;
        at += len;
    }
    return fields.size() == 1 ? *fields.begin() : 0;
}

std::uint32_t FindPlayerControlledZombies(const Image& client, std::string& why) {
    const std::vector<std::uint32_t> naming = FunctionsNaming(client, "playercontrolledzombies", 0x80);
    std::vector<std::uint32_t> found;
    for (std::uint32_t f : naming) {
        const std::optional<Walk> w = TryWalk(client, f, 0x80);
        if (w && Pops(*w, 0) && w->end - f <= 0x80 && w->calls.size() == 1) found.push_back(f);
    }
    if (found.size() != 1) {
        why = std::to_string(found.size()) + " of the " + std::to_string(naming.size()) +
              " functions naming \"playercontrolledzombies\" are a short cdecl function with one call, not one";
        return 0;
    }
    return found[0];
}

int FindSignonTest(const Image& image, const std::vector<std::uint32_t>& methods, std::uint8_t value) {
    int found = -1;
    for (std::size_t i = 0; i < methods.size(); ++i) {
        bool compared = false, set = false;
        for (std::uint32_t at = methods[i]; at < methods[i] + 0x20 && image.InCode(at);) {
            hde32s h{};
            const unsigned len = hde32_disasm(image.Ptr(at), &h);
            if (h.flags & F_ERROR) break;
            if (h.opcode == 0x83 && h.modrm_reg == 7 && h.imm.imm8 == value) compared = true;
            if (compared && h.opcode == 0x0F && h.opcode2 == 0x94) set = true;
            if (h.opcode == 0xC3 || h.opcode == 0xC2) break;
            at += len;
        }
        if (!set) continue;
        if (found >= 0) return -1;
        found = static_cast<int>(i);
    }
    return found;
}

int FindCursorVisible(const Image& image, const std::vector<std::uint32_t>& methods) {
    std::vector<int> stock, loaded;
    for (std::size_t i = 0; i < methods.size(); ++i) {
        // The first return comes after the compares, so a short method
        // whose padding a real one follows is not taken for it.
        bool byteZero = false, dwordOne = false, popsNothing = false, other = false;
        int fieldReg = -1;  // the register a dword field of `this` was loaded into
        bool loadedOne = false, setNotEqual = false;
        for (std::uint32_t at = methods[i]; at < methods[i] + 0x20 && image.InCode(at);) {
            hde32s h{};
            const unsigned len = hde32_disasm(image.Ptr(at), &h);
            if (h.flags & F_ERROR) {
                other = true;
                break;
            }
            // cmp byte ptr [ecx+d], 0 and cmp dword ptr [ecx+d], 1: fields of `this`.
            const bool onThis = h.modrm_mod != 3 && h.modrm_rm == 1 && h.modrm_reg == 7;
            if (h.opcode == 0x80 && onThis && h.imm.imm8 == 0) byteZero = true;
            else if (h.opcode == 0x83 && onThis && h.imm.imm8 == 1) dwordOne = true;
            else if (h.opcode == 0xE8 || h.opcode == 0xFF || h.opcode == 0xC2) other = true;  // calls nothing, takes nothing
            // mov reg, dword ptr [ecx+d]; cmp reg, 1; setne
            if (h.opcode == 0x8B && h.modrm_mod != 3 && h.modrm_rm == 1) fieldReg = h.modrm_reg;
            if (h.opcode == 0x83 && h.modrm_mod == 3 && h.modrm_reg == 7 && h.modrm_rm == fieldReg && h.imm.imm8 == 1) loadedOne = true;
            if (loadedOne && h.opcode == 0x0F && h.opcode2 == 0x95) setNotEqual = true;
            if (h.opcode == 0xC3) popsNothing = true;
            // A return or a jump ends what is read: the bytes after it are another function's.
            if (h.opcode == 0xC3 || h.opcode == 0xC2 || h.opcode == 0xE9 || h.opcode == 0xEB) break;
            at += len;
        }
        if (!popsNothing || other) continue;
        if (byteZero && dwordOne) stock.push_back(static_cast<int>(i));
        else if (setNotEqual) loaded.push_back(static_cast<int>(i));
    }
    if (!stock.empty()) return stock.size() == 1 ? stock[0] : -1;
    return loaded.size() == 1 ? loaded[0] : -1;
}

namespace {

// The methods of the 2004 branch's IsInGame, as FindEngineClientMethods says.
std::vector<int> Find2004IsInGame(const Image& engine, const std::vector<std::uint32_t>& methods) {
    std::vector<int> inGame;
    for (std::size_t i = 0; i < methods.size(); ++i) {
        const std::uint32_t at = methods[i];
        if (!engine.InCode(at)) continue;
        hde32s h{};
        if (hde32_disasm(engine.Ptr(at), &h), h.flags & F_ERROR) continue;
        // cmp dword ptr [disp32], 4 as the first instruction
        if (h.opcode == 0x83 && h.modrm_mod == 0 && h.modrm_rm == 5 && h.modrm_reg == 7 && h.imm.imm8 == 4 &&
            engine.InWritable(h.disp.disp32, 4)) {
            const std::optional<Walk> w = TryWalk(engine, at, 0x40);
            if (w && Pops(*w, 0) && w->calls.empty()) inGame.push_back(static_cast<int>(i));
        }
    }
    return inGame;
}

struct Insn32 {
    hde32s h;
    std::uint32_t at;
    std::uint32_t next;
    std::uint32_t CallTarget() const { return next + h.imm.imm32; }
};

// The instructions from `at` up to and including the first return, jump or
// int3, within `limit` bytes; nothing where one does not decode.
std::optional<std::vector<Insn32>> Straight(const Image& image, std::uint32_t at, std::uint32_t limit) {
    std::vector<Insn32> out;
    for (std::uint32_t p = at; p < at + limit && image.InCode(p);) {
        hde32s h{};
        const unsigned len = hde32_disasm(image.Ptr(p), &h);
        if (h.flags & F_ERROR) return std::nullopt;
        out.push_back({h, p, p + len});
        if (h.opcode == 0xC3 || h.opcode == 0xC2 || h.opcode == 0xE9 || h.opcode == 0xEB || h.opcode == 0xCC ||
            (h.opcode == 0xFF && (h.modrm_reg == 4 || h.modrm_reg == 5)))
            break;
        p += len;
    }
    return out;
}

// mov eax, [eax+d]
bool LoadsFieldOfEax(const hde32s& h) {
    return h.opcode == 0x8B && h.modrm_reg == 0 && h.modrm_rm == 0 && (h.modrm_mod == 1 || h.modrm_mod == 2);
}
std::int32_t Disp(const hde32s& h) {
    return h.modrm_mod == 1 ? static_cast<std::int8_t>(h.disp.disp8) : static_cast<std::int32_t>(h.disp.disp32);
}

// A getter read straight through: a load of a global into eax, or a call
// (with an optional pushed byte, popped again after) followed by a load of a
// field of what it returns; then an optional increment of eax, then the return.
std::optional<EngineGetter> ReadGetter(const Image& image, std::uint32_t at) {
    const std::optional<std::vector<Insn32>> code = Straight(image, at, 0x20);
    if (!code) return std::nullopt;
    const std::vector<Insn32>& c = *code;
    std::size_t i = 0;
    const auto is = [&](std::uint8_t op) { return i < c.size() && c[i].h.opcode == op; };
    EngineGetter g;
    if (is(0xA1)) {
        std::uint32_t global;
        std::memcpy(&global, static_cast<const std::uint8_t*>(image.Ptr(c[i++].at)) + 1, sizeof(global));
        if (!image.InWritable(global, 4)) return std::nullopt;
        g.global = global;
    } else {
        const bool pushed = is(0x6A);
        if (pushed) ++i;
        if (!is(0xE8)) return std::nullopt;
        g.call = c[i++].CallTarget();
        if (i == c.size() || !LoadsFieldOfEax(c[i].h)) return std::nullopt;
        g.field = Disp(c[i++].h);
        if (pushed) {
            if (!is(0x83) || c[i].h.modrm_mod != 3 || c[i].h.modrm_reg != 0 || c[i].h.modrm_rm != 4 || c[i].h.imm.imm8 != 4)
                return std::nullopt;
            ++i;
        }
    }
    if (is(0x40)) {
        g.plusOne = true;
        ++i;
    }
    return is(0xC3) && i + 1 == c.size() ? std::optional<EngineGetter>(g) : std::nullopt;
}

// The sources `method` compares a register with in its first 0x40 bytes:
// `cmp reg, [g]`, or `call T; cmp reg, [eax+d]`.
void ComparedSources(const Image& image, std::uint32_t method, std::set<EngineGetter::Source>& out) {
    const std::optional<std::vector<Insn32>> code = Straight(image, method, 0x40);
    if (!code) return;
    const std::vector<Insn32>& c = *code;
    for (std::size_t i = 0; i < c.size(); ++i) {
        const hde32s& h = c[i].h;
        if (h.opcode != 0x3B) continue;
        if (h.modrm_mod == 0 && h.modrm_rm == 5) out.insert(EngineGetter::Source{h.disp.disp32, 0, 0});
        else if (i > 0 && c[i - 1].h.opcode == 0xE8 && h.modrm_rm == 0 && (h.modrm_mod == 1 || h.modrm_mod == 2))
            out.insert(EngineGetter::Source{0, c[i - 1].CallTarget(), Disp(h)});
    }
}

}  // namespace

EngineClientGetters FindEngineClientGetters(const Image& engine, const std::vector<std::uint32_t>& methods, std::string& why) {
    std::vector<int> localPlayer;
    std::map<EngineGetter::Source, std::vector<int>> plain;
    std::set<EngineGetter::Source> compared;
    for (std::size_t i = 0; i < methods.size(); ++i) {
        if (const std::optional<EngineGetter> g = ReadGetter(engine, methods[i])) {
            if (g->plusOne) localPlayer.push_back(static_cast<int>(i));
            else plain[g->Key()].push_back(static_cast<int>(i));
        }
        ComparedSources(engine, methods[i], compared);
    }
    return PickEngineClientGetters(methods, localPlayer, plain, compared, why);
}

EngineClientMethods FindEngineClientMethods(const Image& engine, const std::vector<std::uint32_t>& methods, const std::string& interfaceName) {
    EngineClientMethods out;
    if (interfaceName == kEngineClient2004) {
        const std::vector<int> inGame = Find2004IsInGame(engine, methods);
        if (inGame.size() != 1)
            throw std::runtime_error(interfaceName + ": " + std::to_string(inGame.size()) +
                                     " methods are shaped like the 2004 branch's IsInGame, not one");
        out.inGameSlot = inGame[0];
    } else {
        out.inGameSlot = FindSignonTest(engine, First(methods, kSignonSlots), 6);
        if (out.inGameSlot < 0) throw std::runtime_error(interfaceName + " has no single method testing the signon state against 6");
        const Walk w = WalkFunction(engine, methods[static_cast<std::size_t>(out.inGameSlot)], 0x40);
        if (!Pops(w, 0) || w.end - methods[static_cast<std::size_t>(out.inGameSlot)] > 0x20)
            throw std::runtime_error(interfaceName + " slot " + std::to_string(out.inGameSlot) + " is not shaped like IsInGame()");
    }
    out.isInGame = methods[static_cast<std::size_t>(out.inGameSlot)];
    std::string why;
    const EngineClientGetters g = FindEngineClientGetters(engine, methods, why);
    if (!g.getLocalPlayer) throw std::runtime_error(interfaceName + ": " + why);
    out.getMaxClients = g.getMaxClients;
    out.getLocalPlayer = g.getLocalPlayer;
    return out;
}

int FindGetAllClasses(const Image& client, const std::vector<std::uint32_t>& methods) {
    int found = -1;
    for (std::size_t i = 0; i < methods.size() && i < 16; ++i) {
        const std::uint32_t at = methods[i];
        if (!client.InCode(at) || !client.InCode(at + 5)) continue;
        const auto* b = static_cast<const std::uint8_t*>(client.Ptr(at));
        if (b[0] != 0xA1 || b[5] != 0xC3) continue;
        std::uint32_t head = 0;
        std::memcpy(&head, b + 1, sizeof(head));
        if (!client.InWritable(head, sizeof(head))) continue;
        if (found >= 0) return -1;
        found = static_cast<int>(i);
    }
    return found;
}

GetClientClassMethod FindGetClientClass(const Image& client) {
    std::set<std::pair<int, std::uint32_t>> found;  // (slot, ClientClass), the same method seen through several tables once
    for (const Image::Vtable& v : client.AllVtables(".?AVC_BaseEntity@@")) {
        const std::vector<std::uint32_t> methods = client.Methods(v.table, 4);
        for (std::size_t i = 0; i < methods.size(); ++i) {
            const std::uint32_t at = methods[i];
            if (!client.InCode(at) || !client.InCode(at + 5)) continue;
            const auto* b = static_cast<const std::uint8_t*>(client.Ptr(at));
            if (b[0] != 0xB8 || b[5] != 0xC3) continue;
            std::uint32_t loaded = 0;
            std::memcpy(&loaded, b + 1, sizeof(loaded));
            if (!client.InWritable(loaded, sizeof(loaded))) continue;
            found.insert({static_cast<int>(i), loaded});
        }
    }
    if (found.size() != 1) return {};
    return {found.begin()->first, found.begin()->second};
}

namespace {

// Whether the code from `at` to `end`, read straight through, loads a byte at
// [reg+d] into a register and tests that register with itself next
// (mov cl, byte ptr [eax+d]; test cl, cl).
bool TestsLoadedByte(const Image& image, std::uint32_t at, std::uint32_t end, std::uint8_t d) {
    int loaded = -1;
    while (at < end && image.InCode(at)) {
        hde32s h{};
        const unsigned len = hde32_disasm(image.Ptr(at), &h);
        if (h.flags & F_ERROR) return false;
        if (loaded >= 0 && h.opcode == 0x84 && h.modrm_mod == 3 && h.modrm_reg == loaded && h.modrm_rm == loaded) return true;
        loaded = h.opcode == 0x8A && h.modrm_mod == 1 && h.modrm_rm != 4 && h.disp.disp8 == d ? h.modrm_reg : -1;
        at += len;
    }
    return false;
}

// What a register or a stack slot holds as ReadArguments follows it: an
// address on the stack, as bytes from the stack pointer at the entry (the
// return address); the pointer the caller passed as an argument; a
// callee-saved register's value from the entry; the method's own `this`, its
// vtable, or one of its methods loaded from that vtable (by byte offset).
struct Held {
    enum Kind : std::uint8_t { Unknown, Stack, Argument, Saved, This, ThisVtable, OwnMethod } kind = Unknown;
    std::int32_t value = 0;
};

struct ArgState {
    Held reg[8];
    std::map<std::int32_t, Held> stack;  // by entry-relative address
    // Bytes pushed for the next call: pushes and stack reservations since
    // the last call, less what was popped, leaving out the callee-saved
    // registers pushed in the prologue.
    std::int32_t pending = 0;
    bool called = false;
};

struct MemOperand {
    bool memory = false;
    int base = -1;  // -1: absolute, or no base
    bool indexed = false;
    std::int32_t disp = 0;
};

MemOperand MemOf(const hde32s& h) {
    MemOperand o;
    if (!(h.flags & F_MODRM) || h.modrm_mod == 3) return o;
    o.memory = true;
    if (h.modrm_rm == 4) {
        o.indexed = h.sib_index != 4;
        if (!(h.sib_base == 5 && h.modrm_mod == 0)) o.base = h.sib_base;
    } else if (!(h.modrm_rm == 5 && h.modrm_mod == 0)) {
        o.base = h.modrm_rm;
    }
    if (h.flags & F_DISP8) o.disp = static_cast<std::int8_t>(h.disp.disp8);
    else if (h.flags & F_DISP32) o.disp = static_cast<std::int32_t>(h.disp.disp32);
    return o;
}

// The entry-relative stack address an operand names, when its base holds one.
std::optional<std::int32_t> StackAddress(const ArgState& s, const MemOperand& o) {
    if (!o.memory || o.base < 0 || o.indexed || s.reg[o.base].kind != Held::Stack) return std::nullopt;
    return s.reg[o.base].value + o.disp;
}

Held LoadHeld(const ArgState& s, const MemOperand& o) {
    if (o.memory && o.base >= 0 && !o.indexed) {
        if (s.reg[o.base].kind == Held::This && o.disp == 0) return {Held::ThisVtable, 0};
        if (s.reg[o.base].kind == Held::ThisVtable) return {Held::OwnMethod, o.disp};
    }
    const std::optional<std::int32_t> at = StackAddress(s, o);
    if (!at) return {};
    const auto it = s.stack.find(*at);
    return it == s.stack.end() ? Held{} : it->second;
}

void StoreHeld(ArgState& s, const MemOperand& o, Held v) {
    if (const std::optional<std::int32_t> at = StackAddress(s, o)) s.stack[*at] = v;
}

// An access of a byte in memory: a load, compare or test, a store (mov, setcc),
// or byte arithmetic on it.
bool TouchesByte(const hde32s& h) {
    const std::uint8_t op = h.opcode;
    if (op == 0x0F) return h.opcode2 == 0xB6 || h.opcode2 == 0xBE || (h.opcode2 >= 0x90 && h.opcode2 <= 0x9F);
    if (op < 0x40 && (op & 7) <= 3 && (op & 1) == 0) return true;  // add, or, adc, sbb, and, sub, xor, cmp on r/m8
    return op == 0x84 || op == 0x86 || op == 0x88 || op == 0x8A || op == 0x80 || op == 0xC6 || op == 0xF6 || op == 0xFE;
}

bool TouchesFloat(const hde32s& h) {
    if (h.opcode == 0xD8) return true;
    if (h.opcode == 0xD9) return h.modrm_reg == 0 || h.modrm_reg == 2 || h.modrm_reg == 3;
    if (h.opcode == 0xC7) return h.modrm_reg == 0 && h.imm.imm32 == 0x3F800000;
    if (h.opcode != 0x0F) return false;
    if (h.opcode2 == 0x2E || h.opcode2 == 0x2F) return h.p_66 == 0;  // ucomiss, comiss
    const bool scalar = h.p_rep == 0xF3;
    return scalar && (h.opcode2 == 0x10 || h.opcode2 == 0x11 || h.opcode2 == 0x58 || h.opcode2 == 0x59 || h.opcode2 == 0x5C ||
                      h.opcode2 == 0x5D || h.opcode2 == 0x5E || h.opcode2 == 0x5F);
}

// Bytes a callee pops off the stack, when it returns one way.
std::optional<std::int32_t> CalleePops(const Image& image, Va target) {
    const std::optional<Walk> w = TryWalk(image, target, 0x10000);
    if (!w || w->returns.size() != 1) return std::nullopt;
    return *w->returns.begin();
}

// The walk of one method: `start` as it holds at the entry. Methods of
// `this`'s own vtable (`ownMethods`) that the method calls on `this` are read
// too, `depth` calls deep, with the arguments handed to them.
void ReadArgumentsFrom(const Image& image, Va entry, const ArgState& start, const std::vector<Va>& ownMethods, int depth,
                       ArgumentReads& out) {
    std::vector<std::pair<Va, ArgState>> todo{{entry, start}};
    std::set<Va> seen;
    const Va lo = entry, hi = entry + 0x10000;
    while (!todo.empty()) {
        auto [at, s] = std::move(todo.back());
        todo.pop_back();
        while (at >= lo && at < hi && image.InCode(at) && seen.insert(at).second) {
            hde32s h{};
            const unsigned len = hde32_disasm(image.Ptr(at), &h);
            if (h.flags & F_ERROR) throw std::runtime_error("code at " + Hex(at) + " does not decode");
            const Va next = at + len;
            const std::uint8_t op = h.opcode;
            const MemOperand m = MemOf(h);
            if (m.memory && m.base >= 0 && !m.indexed && s.reg[m.base].kind == Held::Argument) {
                const int k = s.reg[m.base].value;
                if (TouchesByte(h)) out.bytes[k].insert(m.disp);
                if (TouchesFloat(h)) out.floats[k].insert(m.disp);
            }
            Held& esp = s.reg[4];
            const auto moveEsp = [&](std::int32_t by) {
                if (esp.kind == Held::Stack) esp.value += by;
            };
            const auto push = [&](Held v) {
                if (v.kind != Held::Saved) s.pending += 4;
                moveEsp(-4);
                if (esp.kind == Held::Stack) s.stack[esp.value] = v;
            };
            if (op == 0xC3 || op == 0xC2 || op == 0xCC) break;
            if (op == 0xE9 || op == 0xEB) {
                const Va target = op == 0xE9 ? next + h.imm.imm32 : next + static_cast<std::int8_t>(h.imm.imm8);
                todo.emplace_back(target, s);
                break;
            }
            if ((op >= 0x70 && op <= 0x7F) || op == 0xE3) todo.emplace_back(next + static_cast<std::int8_t>(h.imm.imm8), s);
            else if (op == 0x0F && h.opcode2 >= 0x80 && h.opcode2 <= 0x8F) todo.emplace_back(next + h.imm.imm32, s);
            else if (op == 0xFF && (h.modrm_reg == 4 || h.modrm_reg == 5)) break;
            else if (op == 0xE8 || (op == 0xFF && h.modrm_reg == 2)) {
                std::optional<Va> target;
                std::optional<std::int32_t> ownSlot;
                if (op == 0xE8) {
                    target = image.Through(next + h.imm.imm32);
                } else {
                    const Held via = h.modrm_mod == 3 ? s.reg[h.modrm_rm] : LoadHeld(s, m);
                    if (via.kind == Held::OwnMethod && via.value >= 0 && via.value % 4 == 0 &&
                        static_cast<std::size_t>(via.value / 4) < ownMethods.size()) {
                        ownSlot = via.value / 4;
                        target = image.Through(ownMethods[static_cast<std::size_t>(*ownSlot)]);
                    }
                }
                if (ownSlot && depth > 0 && s.reg[1].kind == Held::This && esp.kind == Held::Stack) {
                    ArgState callee;
                    callee.reg[4] = {Held::Stack, 0};
                    callee.reg[1] = {Held::This, 0};
                    for (const int r : {3, 5, 6, 7}) callee.reg[r] = {Held::Saved, 0};
                    for (std::int32_t j = 0; j < 8; ++j) {
                        const auto it = s.stack.find(esp.value + 4 * j);
                        if (it != s.stack.end() && it->second.kind == Held::Argument) callee.stack[4 + 4 * j] = it->second;
                    }
                    ReadArgumentsFrom(image, *target, callee, ownMethods, depth - 1, out);
                }
                // A callee that pops its own arguments moves the stack pointer
                // by what its return pops. One whose code is not known pops
                // what was pushed for it, unless the caller takes them back
                // straight after (cdecl).
                std::optional<std::int32_t> pops;
                if (target) pops = CalleePops(image, *target);
                if (!pops) {
                    hde32s after{};
                    const bool cleans = image.InCode(next) && !(hde32_disasm(image.Ptr(next), &after), after.flags & F_ERROR) &&
                                        after.opcode == 0x83 && after.modrm_mod == 3 && after.modrm_rm == 4 && after.modrm_reg == 0;
                    pops = cleans ? 0 : s.pending;
                }
                moveEsp(*pops);
                s.pending = 0;
                s.called = true;
                s.reg[0] = s.reg[1] = s.reg[2] = {};
            } else if (op >= 0x50 && op <= 0x57) {
                push(s.reg[op & 7]);
            } else if (op == 0x68 || op == 0x6A || (op == 0xFF && h.modrm_reg == 6)) {
                push(op == 0xFF ? LoadHeld(s, m) : Held{});
            } else if (op >= 0x58 && op <= 0x5F) {
                Held v;
                if (esp.kind == Held::Stack) {
                    const auto it = s.stack.find(esp.value);
                    if (it != s.stack.end()) v = it->second;
                }
                moveEsp(4);
                s.pending = (std::max)(0, s.pending - 4);
                s.reg[op & 7] = v;
            } else if (op == 0xC9) {  // leave: mov esp, ebp; pop ebp
                esp = s.reg[5];
                Held v;
                if (esp.kind == Held::Stack) {
                    const auto it = s.stack.find(esp.value);
                    if (it != s.stack.end()) v = it->second;
                }
                moveEsp(4);
                s.reg[5] = v;
            } else if ((op == 0x83 || op == 0x81) && h.modrm_mod == 3 && h.modrm_rm == 4) {
                const std::int32_t imm = op == 0x83 ? static_cast<std::int8_t>(h.imm.imm8) : static_cast<std::int32_t>(h.imm.imm32);
                if (h.modrm_reg == 0) {
                    moveEsp(imm);
                    s.pending = (std::max)(0, s.pending - imm);
                } else if (h.modrm_reg == 5) {
                    moveEsp(-imm);
                    if (s.called) s.pending += imm;
                } else {
                    esp = {};
                }
            } else if (op == 0x8B) {
                s.reg[h.modrm_reg] = h.modrm_mod == 3 ? s.reg[h.modrm_rm] : LoadHeld(s, m);
            } else if (op == 0x89) {
                if (h.modrm_mod == 3) s.reg[h.modrm_rm] = s.reg[h.modrm_reg];
                else StoreHeld(s, m, s.reg[h.modrm_reg]);
            } else if (op == 0x8D) {
                const std::optional<std::int32_t> address = StackAddress(s, m);
                s.reg[h.modrm_reg] = address ? Held{Held::Stack, *address} : Held{};
            } else {
                // Anything else that names a register as its destination leaves it unknown.
                const bool modrm = (h.flags & F_MODRM) != 0;
                const bool compares = (op >= 0x38 && op <= 0x3B) || op == 0x84 || op == 0x85 ||
                                      (op == 0x80 && h.modrm_reg == 7) || (op == 0x83 && h.modrm_reg == 7) ||
                                      (op == 0x81 && h.modrm_reg == 7) || ((op == 0xF6 || op == 0xF7) && h.modrm_reg <= 1) ||
                                      (op == 0x0F && (h.opcode2 == 0x2E || h.opcode2 == 0x2F));
                if (op >= 0xD8 && op <= 0xDF) {
                    // x87: a register form works on the FPU stack, but fnstsw ax; a memory form writes only as a store.
                    if (op == 0xDF && h.modrm == 0xE0) s.reg[0] = {};
                    else if (h.modrm_mod != 3 && X87Stores(op, h.modrm_reg)) StoreHeld(s, m, {});
                } else if (op == 0x0F && modrm && !compares) {
                    const std::uint8_t o2 = h.opcode2;
                    // General register results: movzx, movsx, imul, bsf, bsr, cmovcc, cvt to an integer.
                    if (o2 == 0xB6 || o2 == 0xB7 || o2 == 0xBE || o2 == 0xBF || o2 == 0xAF || o2 == 0xBC || o2 == 0xBD ||
                        (o2 >= 0x40 && o2 <= 0x4F) || o2 == 0x2C || o2 == 0x2D)
                        s.reg[h.modrm_reg] = {};
                    // setcc and movd write their r/m operand; so do the vector stores to memory.
                    const bool writesRm = (o2 >= 0x90 && o2 <= 0x9F) || o2 == 0x7E || o2 == 0x11 || o2 == 0x13 || o2 == 0x17 ||
                                          o2 == 0x29 || o2 == 0x2B || o2 == 0x7F || o2 == 0xD6 || o2 == 0xE7;
                    if (h.modrm_mod != 3) {
                        if (writesRm) StoreHeld(s, m, {});
                    } else if ((o2 >= 0x90 && o2 <= 0x9F) || o2 == 0x7E) {
                        s.reg[h.modrm_rm] = {};
                    }
                } else if (modrm && !compares) {
                    // The ALU forms with the direction bit, mov r8, imul and xchg write the reg operand; the rest write r/m.
                    const bool toReg = (op < 0x40 && (op & 2)) || op == 0x8A || op == 0x69 || op == 0x6B;
                    if (toReg || op == 0x86 || op == 0x87) s.reg[h.modrm_reg] = {};
                    if (!toReg) {
                        if (h.modrm_mod == 3) s.reg[h.modrm_rm] = {};
                        else StoreHeld(s, m, {});
                    }
                } else if (!modrm) {
                    if ((op >= 0x40 && op <= 0x4F) || (op >= 0xB8 && op <= 0xBF)) s.reg[op & 7] = {};
                    else if (op >= 0xB0 && op <= 0xB7) s.reg[op & 3] = {};
                    else if (op >= 0x91 && op <= 0x97) s.reg[0] = s.reg[op & 7] = {};
                    else if (op >= 0xA4 && op <= 0xA7) s.reg[1] = s.reg[6] = s.reg[7] = {};  // movs, cmps
                    else if (op == 0xAA || op == 0xAB || op == 0xAE || op == 0xAF) s.reg[1] = s.reg[7] = {};  // stos, scas
                    else if (op == 0xAC || op == 0xAD) s.reg[0] = s.reg[1] = s.reg[6] = {};  // lods
                    else if (op == 0x98 || op == 0xA0 || op == 0xA1) s.reg[0] = {};
                    else if (op == 0x99) s.reg[2] = {};
                    else if (op < 0x3C && ((op & 7) == 4 || (op & 7) == 5)) s.reg[0] = {};
                }
            }
            at = next;
        }
    }
}

}  // namespace

ArgumentReads ReadArguments(const Image& image, Va entry, int arguments, const std::vector<Va>& ownMethods) {
    ArgState start;
    start.reg[4] = {Held::Stack, 0};
    start.reg[1] = {Held::This, 0};
    for (const int r : {3, 5, 6, 7}) start.reg[r] = {Held::Saved, 0};
    for (int k = 0; k < arguments; ++k) start.stack[4 + 4 * k] = {Held::Argument, k};
    ArgumentReads out;
    ReadArgumentsFrom(image, image.Through(entry), start, ownMethods, 2, out);
    return out;
}

TraceRayMethod FindTraceRay(const Image& engine, const std::vector<std::uint32_t>& methods, const std::string& interfaceName) {
    // Vampire: The Masquerade - Bloodlines names the span "CEngineTrace::TraceRay".
    std::uint32_t marker = engine.String("TraceRay");
    if (!marker) marker = engine.String("CEngineTrace::TraceRay");
    if (!marker) throw std::runtime_error("engine.dll has no \"TraceRay\" or \"CEngineTrace::TraceRay\" telemetry");
    std::vector<std::uint32_t> found;
    for (std::uint32_t m : First(methods, kTraceRaySlots)) {
        const std::optional<Walk> w = TryWalk(engine, m, 0x10000);
        if (w && w->immediates.count(marker) && Pops(*w, 16)) found.push_back(m);
    }
    if (found.size() != 1)
        throw std::runtime_error(std::to_string(found.size()) + " methods of " + interfaceName +
                                 " open the TraceRay span and take four stack arguments, not one");
    TraceRayMethod out;
    out.traceRay = found[0];
    const Walk w = WalkFunction(engine, out.traceRay);
    const bool at40 = w.zeroByteTests.count(0x40) != 0, at44 = w.zeroByteTests.count(0x44) != 0;
    if (at40 != at44) {
        out.rayFlags = at40 ? 0x40 : 0x44;
    } else if (!at40 && TestsLoadedByte(engine, out.traceRay, w.end, 0x30)) {
        out.rayFlags = 0x30;
        out.vectorStride = 12;
    } else if (at40) {
        throw std::runtime_error("TraceRay at " + Hex(out.traceRay) + " tests both Ray_t+0x40 and +0x44, so where m_IsRay is cannot be told");
    } else {
        throw std::runtime_error("TraceRay at " + Hex(out.traceRay) +
                                 " tests neither Ray_t+0x40 nor +0x44, and loads no byte at +0x30 to test, so where m_IsRay is cannot be told");
    }
    return out;
}

std::optional<StaticPropTest> ReadStaticPropTest(const Image& image, Va at) {
    // An adjustor thunk (sub ecx, n; jmp) leads to the method.
    if (image.InCode(at) && image.InImage(at, 8)) {
        const auto* b = static_cast<const std::uint8_t*>(image.Ptr(at));
        if (b[0] == 0x83 && b[1] == 0xE9 && b[3] == 0xE9) {
            std::int32_t rel;
            std::memcpy(&rel, b + 4, sizeof(rel));
            at = at + 8 + static_cast<Va>(rel);
        }
    }
    const std::optional<Walk> w = TryWalk(image, at, 0x80);
    if (!w || !Pops(*w, 4) || !w->calls.empty()) return std::nullopt;
    std::optional<int> slot;
    std::int32_t loadedSlot[8];
    std::fill(std::begin(loadedSlot), std::end(loadedSlot), -1);
    std::optional<std::uint32_t> mask;
    for (Va p = at; p < at + 0x40 && image.InCode(p);) {
        hde32s h{};
        const unsigned len = hde32_disasm(image.Ptr(p), &h);
        if (h.flags & F_ERROR) return std::nullopt;
        p += len;
        const std::uint8_t op = h.opcode;
        if (op == 0xCC || op == 0xC2 || op == 0xC3) break;
        const bool field = (h.modrm_mod == 1 || h.modrm_mod == 2) && h.modrm_rm != 4;
        // mov reg, [vtable+d], to be called through reg
        if (op == 0x8B && field) loadedSlot[h.modrm_reg] = Disp(h);
        if (op == 0xFF && h.modrm_reg == 2) {
            if (slot) return std::nullopt;  // one call
            std::int32_t d = -1;
            if (field) d = Disp(h);
            else if (h.modrm_mod == 0 && h.modrm_rm != 4 && h.modrm_rm != 5) d = 0;
            else if (h.modrm_mod == 3) d = loadedSlot[h.modrm_rm];
            if (d < 0 || d % 4 != 0) return std::nullopt;
            slot = d / 4;
            continue;
        }
        if (!slot) continue;
        // and reg, mask then cmp reg, value: the masked handle is the static prop's.
        if (op == 0x25 || (op == 0x81 && h.modrm_reg == 4 && h.modrm_mod == 3)) mask = h.imm.imm32;
        else if ((op == 0x3D || (op == 0x81 && h.modrm_reg == 7 && h.modrm_mod == 3)) && mask)
            return StaticPropTest{*slot, *mask, h.imm.imm32};
        // test [eax], bit or test reg, bit: the bit marks a static prop.
        else if (op == 0xA9 || (op == 0xF7 && h.modrm_reg == 0))
            return StaticPropTest{*slot, h.imm.imm32, h.imm.imm32};
    }
    return std::nullopt;
}

StaticPropTest FindStaticPropTest(const Image& engine, std::string& why) {
    const std::vector<Image::Vtable> tables = engine.AllVtables(".?AVCStaticPropMgr@@");
    if (tables.empty()) {
        why = "engine.dll has no CStaticPropMgr";
        return {};
    }
    std::set<std::tuple<int, std::uint32_t, std::uint32_t>> found;
    for (const Image::Vtable& v : tables)
        for (const Va m : engine.Methods(v.table, 64))
            if (const std::optional<StaticPropTest> t = ReadStaticPropTest(engine, m)) found.insert({t->refHandleSlot, t->mask, t->value});
    if (found.size() != 1) {
        why = std::to_string(found.size()) +
              " different CStaticPropMgr methods taking one argument call a method of it and test the handle that returns, not one";
        return {};
    }
    const auto& [slot, mask, value] = *found.begin();
    if (value == 0 || (value & ~mask) != 0) {
        why = "CStaticPropMgr's IsStaticProp tests the handle for " + Hex(value) + " under the mask " + Hex(mask) + ", which cannot match";
        return {};
    }
    return {slot, mask, value};
}

namespace {

ListMethodShape ReadListMethod(const Image& client, Va at) {
    ListMethodShape s;
    const std::optional<Walk> w = TryWalk(client, at, 0x200);
    if (!w || !Pops(*w, 4)) return s;
    s.oneArgument = true;
    s.directCalls = !w->calls.empty();
    struct Path {
        Va at;
        ListTag reg[8];
    };
    Path start{at, {}};
    start.reg[1] = {ListTag::This, 0};
    std::vector<Path> todo{start};
    std::set<Va> seen;
    while (!todo.empty()) {
        Path p = todo.back();
        todo.pop_back();
        while (p.at >= at && p.at < at + 0x200 && client.InCode(p.at) && seen.insert(p.at).second) {
            hde32s h{};
            const unsigned len = hde32_disasm(client.Ptr(p.at), &h);
            if (h.flags & F_ERROR) return {};
            const Va next = p.at + len;
            const std::uint8_t op = h.opcode;
            const MemOperand m = MemOf(h);
            const bool frame = m.memory && (m.base == 4 || m.base == 5 || m.base < 0);
            ListTag* const r = p.reg;
            if (op == 0xC3 || op == 0xC2 || op == 0xCC) break;
            if (op == 0xFF && (h.modrm_reg == 2 || h.modrm_reg == 4)) {
                ListTag via;
                if (m.memory && !frame && !m.indexed)
                    via = r[m.base].kind == ListTag::ThisVtable ? ListTag{ListTag::OwnEntry, m.disp} : ListTag{ListTag::OtherEntry, m.disp};
                else if (!m.memory)
                    via = r[h.modrm_rm];
                if (via.kind == ListTag::OwnEntry) s.ownCalls.insert(via.offset);
                else if (via.kind == ListTag::OtherEntry) s.otherCalls.insert(via.offset);
                else return {};
                if (h.modrm_reg == 4) break;
                r[0] = r[1] = r[2] = {};
            } else if (op == 0xE8) {
                r[0] = r[1] = r[2] = {};
            } else if (op == 0xE9 || op == 0xEB) {
                p.at = op == 0xE9 ? next + h.imm.imm32 : next + static_cast<std::int8_t>(h.imm.imm8);
                continue;
            } else if ((op >= 0x70 && op <= 0x7F) || op == 0xE3) {
                todo.push_back(p);
                todo.back().at = next + static_cast<std::int8_t>(h.imm.imm8);
            } else if (op == 0x0F && h.opcode2 >= 0x80 && h.opcode2 <= 0x8F) {
                todo.push_back(p);
                todo.back().at = next + h.imm.imm32;
            } else if (op == 0x8B) {
                ListTag to;
                if (!m.memory) {
                    to = r[h.modrm_rm];
                } else if (m.indexed) {
                    const bool offThis = (m.base >= 0 && r[m.base].kind == ListTag::This) || r[h.sib_index].kind == ListTag::This;
                    if (h.modrm_reg == 0 && offThis) s.loadsIndexed = true;
                } else if (!frame) {
                    if (r[m.base].kind == ListTag::This && m.disp == 0) to = {ListTag::ThisVtable, 0};
                    else if (r[m.base].kind == ListTag::ThisVtable) to = {ListTag::OwnEntry, m.disp};
                    else to = {ListTag::OtherEntry, m.disp};
                }
                r[h.modrm_reg] = to;
            } else if (op == 0x89 && !m.memory) {
                r[h.modrm_rm] = r[h.modrm_reg];
            } else if (op >= 0x58 && op <= 0x5F) {
                r[op & 7] = {};
            } else if ((op >= 0xB0 && op <= 0xBF) || (op >= 0x40 && op <= 0x4F)) {
                r[op & 7] = {};
            } else if ((op >= 0x91 && op <= 0x97) || op == 0x98 || op == 0x99 || (op < 0x40 && ((op & 7) == 4 || (op & 7) == 5))) {
                r[0] = r[2] = {};
                if (op >= 0x91 && op <= 0x97) r[op & 7] = {};
            } else if ((h.flags & F_MODRM) && !(op >= 0xD8 && op <= 0xDF)) {
                const bool compares = (op >= 0x38 && op <= 0x3B) || op == 0x84 || op == 0x85 ||
                                      ((op == 0x80 || op == 0x81 || op == 0x83) && h.modrm_reg == 7) ||
                                      ((op == 0xF6 || op == 0xF7) && h.modrm_reg <= 1);
                if (!compares) {
                    // The ALU forms with the direction bit, mov r8, lea, imul, xchg and the two-byte forms write the reg operand.
                    const bool toReg = (op < 0x40 && (op & 2)) || op == 0x8A || op == 0x8D || op == 0x69 || op == 0x6B || op == 0x0F;
                    if (toReg || op == 0x86 || op == 0x87) r[h.modrm_reg] = {};
                    if ((!toReg || op == 0x0F) && !m.memory) r[h.modrm_rm] = {};
                    if ((op == 0xF6 || op == 0xF7) && h.modrm_reg >= 4) r[0] = r[2] = {};
                }
            }
            p.at = next;
        }
    }
    return s;
}

}  // namespace

EntityListMethods FindEntityListMethods(const Image& client, const std::vector<Va>& methods, std::string& why) {
    std::vector<ListMethodShape> shapes;
    for (const Va m : methods) shapes.push_back(ReadListMethod(client, m));
    return PickEntityListMethods(shapes, why);
}

SplitScreenMethods FindSplitScreen(const Image& engine, const std::vector<std::uint32_t>& engineClientMethods, std::string& why) {
    const std::vector<std::uint32_t> tables = engine.Vtables(".?AVCSplitScreen@@");
    if (tables.empty()) {
        why = "the engine has no CSplitScreen";
        return {};
    }
    SplitScreenMethods out;
    out.engineHasOne = true;
    if (tables.size() != 1) {
        why = "engine.dll has " + std::to_string(tables.size()) + " CSplitScreen vtables, not one";
        return out;
    }
    const std::vector<std::uint32_t> methods = engine.Methods(tables[0], 32);
    // What slots 5 to 11 pop: GetActive, SetActive(slot), IsValid(slot), FirstValid, NextValid(previous), GetNum, GetPlayerEntity(slot).
    constexpr std::uint16_t kPops[] = {0, 4, 4, 0, 4, 0, 4};
    if (methods.size() < 12) {
        why = "CSplitScreen's vtable at " + Hex(tables[0]) + " has " + std::to_string(methods.size()) + " methods, fewer than 12";
        return out;
    }
    for (std::size_t i = 0; i < std::size(kPops); ++i) {
        const std::uint32_t at = methods[5 + i];
        const std::optional<Walk> w = TryWalk(engine, at, 0x400);
        if (!w || !Pops(*w, kPops[i])) {
            why = "CSplitScreen's slot " + std::to_string(5 + i) + " at " + Hex(at) + " does not pop " + std::to_string(kPops[i]) +
                  " bytes, as ISplitScreen's would";
            return out;
        }
    }
    std::set<std::uint32_t> holders;
    for (const std::uint32_t at : engineClientMethods) {
        if (!engine.InCode(at) || !engine.InCode(at + 13)) continue;
        const auto* b = static_cast<const std::uint8_t*>(engine.Ptr(at));
        constexpr std::uint8_t kTail[] = {0x8B, 0x01, 0x8B, 0x50, 0x14, 0xFF, 0xE2};  // mov eax, [ecx]; mov edx, [eax+0x14]; jmp edx
        if (b[0] != 0x8B || b[1] != 0x0D || std::memcmp(b + 6, kTail, sizeof(kTail)) != 0) continue;
        std::uint32_t holder = 0;
        std::memcpy(&holder, b + 2, sizeof(holder));
        if (engine.InWritable(holder, sizeof(holder))) holders.insert(holder);
    }
    if (holders.size() != 1) {
        why = std::to_string(holders.size()) + " engine client methods forward to slot 5 of an object a global holds, not one";
        return out;
    }
    out.vtable = tables[0];
    out.holder = *holders.begin();
    out.getActive = methods[5];
    out.isValid = methods[7];
    out.playerEntity = methods[11];
    return out;
}

RendererPush FindPush3DView(const Image& engine, const std::vector<std::uint32_t>& renderViewMethods, std::string& why) {
    std::set<std::pair<std::uint32_t, std::uint32_t>> found;
    int arguments = 0;
    for (std::uint32_t m : renderViewMethods) {
        std::uint32_t holder = 0;
        int vtable = -1;         // the register holding the renderer's vtable
        int ebpArg[8], slot[8];  // per register: the [ebp+n] it holds, the vtable offset it holds
        std::fill(std::begin(ebpArg), std::end(ebpArg), -1);
        std::fill(std::begin(slot), std::end(slot), -1);
        std::vector<int> pushed;  // [ebp+n] of each push, -1 for anything else
        int called = -1, pops = -1;
        bool direct = false;
        for (std::uint32_t p = m; p < m + 0x60 && engine.InCode(p);) {
            hde32s h{};
            const unsigned len = hde32_disasm(engine.Ptr(p), &h);
            if (h.flags & F_ERROR) break;
            p += len;
            const bool ebp8 = h.modrm_mod == 1 && h.modrm_rm == 5;
            const int disp = h.modrm_mod == 1 ? static_cast<std::int8_t>(h.disp.disp8) : h.modrm_mod == 2 ? static_cast<int>(h.disp.disp32) : 0;
            if (h.opcode == 0x8B && h.modrm_mod == 0 && h.modrm_rm == 5 && h.modrm_reg == 1) {
                holder = h.disp.disp32;  // mov ecx, [renderer]
            } else if (h.opcode == 0x8B && h.modrm_mod == 0 && h.modrm_rm == 1 && holder) {
                vtable = h.modrm_reg;  // mov reg, [ecx]
            } else if (h.opcode == 0x8B && ebp8) {
                ebpArg[h.modrm_reg] = disp;  // mov reg, [ebp+n]
                slot[h.modrm_reg] = -1;
            } else if (h.opcode == 0x8B && (h.modrm_mod == 1 || h.modrm_mod == 2) && h.modrm_rm != 4 &&
                       static_cast<int>(h.modrm_rm) == vtable) {
                slot[h.modrm_reg] = disp;  // mov reg, [vtable+n]
                ebpArg[h.modrm_reg] = -1;
            } else if (h.opcode == 0xFF && h.modrm_reg == 6 && ebp8) {
                pushed.push_back(disp);  // push [ebp+n]
            } else if (h.opcode >= 0x50 && h.opcode <= 0x57) {
                pushed.push_back(ebpArg[h.opcode - 0x50]);
            } else if (h.opcode == 0x6A || h.opcode == 0x68) {
                pushed.push_back(-1);
            } else if (h.opcode == 0xFF && h.modrm_reg == 2 && (h.modrm_mod == 1 || h.modrm_mod == 2) && h.modrm_rm != 4 &&
                       static_cast<int>(h.modrm_rm) == vtable) {
                called = disp;  // call [vtable+n]
            } else if (h.opcode == 0xFF && h.modrm_reg == 2 && h.modrm_mod == 3) {
                called = slot[h.modrm_rm];  // call reg
            } else if (h.opcode == 0xE8) {
                direct = true;
            } else if (h.opcode == 0xC2) {
                pops = h.imm.imm16;
                break;
            } else if (h.opcode == 0xC3 || h.opcode == 0xE9 || h.opcode == 0xEB || (h.opcode == 0xFF && h.modrm_reg == 4)) {
                break;
            }
        }
        if (!holder || called < 0 || direct || pops < 16 || !engine.InWritable(holder, 4)) continue;
        // Every stack argument forwarded in order: the last ones pushed are [ebp+8], [ebp+0xC], ...
        const int count = pops / 4;
        std::vector<int> args;
        for (int v : pushed)
            if (v >= 0) args.push_back(v);
        if (static_cast<int>(args.size()) != count) continue;
        bool inOrder = true;
        for (int i = 0; i < count; ++i) inOrder = inOrder && args[args.size() - 1 - i] == 8 + 4 * i;
        if (!inOrder) continue;
        found.insert({holder, static_cast<std::uint32_t>(called)});
        arguments = count;
    }
    if (found.size() != 1) {
        why = std::to_string(found.size()) + " IVRenderView methods hand four or more of their own arguments to one renderer vtable slot, not one";
        return {};
    }
    return {found.begin()->first, found.begin()->second, arguments};
}

FlashlightShadow FindFlashlightShadow(const Image& client, const std::vector<std::uint32_t>& updateLights, std::string& why) {
    std::set<std::uint32_t> functions;
    for (std::uint32_t u : updateLights) {
        functions.insert(u);
        if (const std::optional<Walk> w = TryWalk(client, u, 0x2000))
            for (std::uint32_t c : w->calls)
                if (client.InCode(c)) functions.insert(c);
    }
    // (holder, slot) -> what was pushed for it: 1 the state alone, 2 the state then one more.
    std::map<std::pair<std::uint32_t, std::uint32_t>, std::set<int>> found;
    for (std::uint32_t f : functions) {
        const std::optional<Walk> w = TryWalk(client, f, 0x2000);
        if (!w) continue;
        std::uint32_t holder[8] = {};  // per register: the global its object came from (ecx), or whose vtable it holds
        bool vtable[8] = {};
        std::uint32_t slot[8] = {};    // per register: the vtable offset it was loaded from (+1, so 0 is none)
        bool local[8] = {};            // per register: the address of one of the frame's locals
        std::vector<bool> pushes;      // since the last call: whether each push was a local's address
        for (std::uint32_t p = f; p < w->end && client.InCode(p);) {
            hde32s h{};
            const unsigned len = hde32_disasm(client.Ptr(p), &h);
            if (h.flags & F_ERROR) break;
            p += len;
            const int disp = h.modrm_mod == 1 ? static_cast<std::int8_t>(h.disp.disp8) : h.modrm_mod == 2 ? static_cast<int>(h.disp.disp32) : 0;
            const bool modrm = (h.flags & F_MODRM) != 0;
            const auto forget = [&](int r) { holder[r] = 0, vtable[r] = false, slot[r] = 0, local[r] = false; };
            if (h.opcode == 0x8B && h.modrm_mod == 0 && h.modrm_rm == 5) {  // mov reg, [global]
                forget(h.modrm_reg);
                holder[h.modrm_reg] = h.disp.disp32;
            } else if (h.opcode == 0x8B && h.modrm_mod == 0 && h.modrm_rm != 4 && h.modrm_rm != 5 && holder[h.modrm_rm] &&
                       !vtable[h.modrm_rm]) {  // mov reg, [object]: its vtable
                const std::uint32_t g = holder[h.modrm_rm];
                forget(h.modrm_reg);
                holder[h.modrm_reg] = g, vtable[h.modrm_reg] = true;
            } else if (h.opcode == 0x8B && (h.modrm_mod == 1 || h.modrm_mod == 2) && h.modrm_rm != 4 && vtable[h.modrm_rm] && disp >= 0) {
                const std::uint32_t g = holder[h.modrm_rm];  // mov reg, [vtable+n]
                forget(h.modrm_reg);
                holder[h.modrm_reg] = g, slot[h.modrm_reg] = static_cast<std::uint32_t>(disp) + 1;
            } else if (h.opcode == 0x8D && (h.modrm_mod == 1 || h.modrm_mod == 2) && h.modrm_rm == 5 && disp < 0) {
                forget(h.modrm_reg);
                local[h.modrm_reg] = true;  // lea reg, [ebp-n]
            } else if (h.opcode >= 0x50 && h.opcode <= 0x57) {
                pushes.push_back(local[h.opcode - 0x50]);
            } else if (h.opcode == 0x6A || h.opcode == 0x68 || (h.opcode == 0xFF && h.modrm_reg == 6)) {
                pushes.push_back(false);
            } else if (h.opcode == 0xE8 || (h.opcode == 0xFF && h.modrm_reg == 2)) {
                std::uint32_t g = 0, at = 0;
                if (h.opcode == 0xFF && h.modrm_mod == 3 && slot[h.modrm_rm]) g = holder[h.modrm_rm], at = slot[h.modrm_rm] - 1;
                else if (h.opcode == 0xFF && (h.modrm_mod == 1 || h.modrm_mod == 2) && h.modrm_rm != 4 && vtable[h.modrm_rm] && disp >= 0)
                    g = holder[h.modrm_rm], at = static_cast<std::uint32_t>(disp);
                if (g && client.InWritable(g, 4)) {
                    if (pushes.size() == 1 && pushes[0]) found[{g, at}].insert(1);
                    if (pushes.size() == 2 && pushes[0] && !pushes[1]) found[{g, at}].insert(2);
                }
                pushes.clear();
                for (int r : {0, 1, 2}) forget(r);
            } else if (h.opcode == 0xC2 || h.opcode == 0xC3 || h.opcode == 0xE9 || h.opcode == 0xEB || (h.opcode >= 0x70 && h.opcode <= 0x7F) ||
                       (h.opcode == 0x0F && h.opcode2 >= 0x80 && h.opcode2 <= 0x8F) || ((h.opcode == 0x83 || h.opcode == 0x81) && (h.modrm == 0xC4 || h.modrm == 0xEC))) {
                // The walk is linear: what a block pushed does not reach the next block's call,
                // and what the prologue pushed before making room for its locals is no argument.
                pushes.clear();
            } else if (h.opcode >= 0x40 && h.opcode <= 0x5F) {
                forget(h.opcode & 7);  // inc, dec, pop
            } else if (h.opcode >= 0xB8 && h.opcode <= 0xBF) {
                forget(h.opcode - 0xB8);
            } else if (modrm && !(h.opcode == 0x89 && h.modrm_mod != 3) && h.opcode != 0x3B && h.opcode != 0x39 && h.opcode != 0x85) {
                forget(h.modrm_reg & 7);  // anything else may write either of its registers
                if (h.modrm_mod == 3) forget(h.modrm_rm);
            } else if (!modrm && h.opcode != 0x90 && h.opcode != 0x3C && h.opcode != 0x3D && h.opcode != 0xA8 && h.opcode != 0xA9) {
                for (int r = 0; r < 8; ++r) forget(r);  // mov eax, [global], op eax, imm, string ops ...
            }
        }
    }
    std::set<std::uint32_t> holders;
    std::set<std::uint32_t> creates, updates;
    for (const auto& [key, kinds] : found) {
        if (kinds.count(1)) creates.insert(key.second), holders.insert(key.first);
        if (kinds.count(2)) updates.insert(key.second), holders.insert(key.first);
    }
    if (holders.size() != 1 || creates.size() != 1 || updates.size() != 1 || *creates.begin() == *updates.begin()) {
        why = "UpdateLight and its callees hand a local to " + std::to_string(creates.size()) + " one-argument and " +
              std::to_string(updates.size()) + " two-argument slots of objects " + std::to_string(holders.size()) +
              " globals hold, not one of each on one";
        return {};
    }
    return {*holders.begin(), *creates.begin(), *updates.begin()};
}

int FindPushedView(const Image& engine, std::uint32_t at) {
    int ebpArg[8];  // per register: the [ebp+n] it holds, -1 for anything else
    std::fill(std::begin(ebpArg), std::end(ebpArg), -1);
    int pushed = -1;  // [ebp+n] of the first argument pushed
    for (std::uint32_t p = at; p < at + 0x80 && engine.InCode(p);) {
        hde32s h{};
        const unsigned len = hde32_disasm(engine.Ptr(p), &h);
        if (h.flags & F_ERROR) break;
        p += len;
        const bool reg = h.modrm_mod == 3;
        const bool ebpBased = (h.modrm_mod == 1 || h.modrm_mod == 2) && h.modrm_rm == 5;
        const int disp = h.modrm_mod == 1 ? static_cast<std::int8_t>(h.disp.disp8) : h.modrm_mod == 2 ? static_cast<int>(h.disp.disp32) : 0;
        // [ebp+8] is the first stack argument; below that are the return address, the saved ebp and the locals.
        const bool stackArgument = ebpBased && disp >= 8 && disp % 4 == 0;
        int argument = -1;
        if (h.opcode == 0x8B && ebpBased) {
            ebpArg[h.modrm_reg] = stackArgument ? disp : -1;  // mov reg, [ebp+n]
            continue;
        }
        const bool pushReg = h.opcode >= 0x50 && h.opcode <= 0x57;
        if (h.opcode == 0xFF && h.modrm_reg == 6 && stackArgument) argument = disp;  // push [ebp+n]
        else if (pushReg && ebpArg[h.opcode - 0x50] >= 0) argument = ebpArg[h.opcode - 0x50];
        else if (pushReg || h.opcode == 0x6A || h.opcode == 0x68 || (h.opcode == 0xFF && h.modrm_reg == 6)) {
            if (pushed >= 0) throw std::runtime_error("the renderer's Push3DView pushes more after one of its arguments before its first call");
            continue;
        } else if (h.opcode == 0xE8 || (h.opcode == 0xFF && (h.modrm_reg == 2 || h.modrm_reg == 3))) {
            if (pushed >= 0) {
                if (h.opcode != 0xE8) throw std::runtime_error("the renderer's Push3DView hands its first argument to an indirect call");
                return (pushed - 8) / 4;
            }
            ebpArg[0] = ebpArg[1] = ebpArg[2] = -1;  // a call leaves eax, ecx and edx as it likes
            continue;
        } else if (h.opcode == 0xC2 || h.opcode == 0xC3 || h.opcode == 0xE9 || h.opcode == 0xEB || (h.opcode == 0xFF && h.modrm_reg == 4)) {
            break;
        }
        if (argument >= 0) {
            if (pushed >= 0) throw std::runtime_error("the renderer's Push3DView pushes two of its arguments before its first call");
            pushed = argument;
            continue;
        }
        // Whatever else writes a register no longer holds an argument there.
        if (h.opcode >= 0x40 && h.opcode <= 0x4F) ebpArg[h.opcode & 7] = -1;  // inc, dec
        else if (h.opcode >= 0x58 && h.opcode <= 0x5F) ebpArg[h.opcode - 0x58] = -1;
        else if (h.opcode >= 0xB8 && h.opcode <= 0xBF) ebpArg[h.opcode - 0xB8] = -1;
        else if (h.opcode >= 0x91 && h.opcode <= 0x97) ebpArg[0] = ebpArg[h.opcode & 7] = -1;  // xchg eax, reg
        else if (h.opcode == 0x99) ebpArg[2] = -1;                                             // cdq
        else if (h.flags & F_MODRM) {
            // Anything with a ModRM byte is taken to write both of its registers (a byte
            // register's full one too), except compares, tests and stores to memory. Too
            // much forgotten only makes the search fail; too little could name the wrong argument.
            const bool readsOnly = h.opcode == 0x38 || h.opcode == 0x39 || h.opcode == 0x3A || h.opcode == 0x3B || h.opcode == 0x84 ||
                                   h.opcode == 0x85 || ((h.opcode == 0x88 || h.opcode == 0x89) && !reg);
            if (!readsOnly) {
                ebpArg[h.modrm_reg] = ebpArg[h.modrm_reg & 3] = -1;
                if (reg) ebpArg[h.modrm_rm] = ebpArg[h.modrm_rm & 3] = -1;
                if ((h.opcode == 0xF6 || h.opcode == 0xF7) && h.modrm_reg >= 4) ebpArg[0] = ebpArg[2] = -1;  // mul, imul, div, idiv
            }
        } else {
            // Without a ModRM byte, only these leave every register as it was;
            // anything else (mov eax, [global], op eax, imm, string ops ...) forgets them all.
            const bool keeps = h.opcode == 0x90 || h.opcode == 0x3C || h.opcode == 0x3D || h.opcode == 0xA8 || h.opcode == 0xA9 ||
                               (h.opcode >= 0x70 && h.opcode <= 0x7F) || (h.opcode == 0x0F && h.opcode2 >= 0x80 && h.opcode2 <= 0x8F);
            if (!keeps) std::fill(std::begin(ebpArg), std::end(ebpArg), -1);
        }
    }
    throw std::runtime_error("the renderer's Push3DView pushes none of its own arguments to a call in its first 0x80 bytes");
}

LocalSetter ReadLocalSetter(const Image& client, Va at) {
    std::set<std::uint32_t> fields;
    std::vector<std::pair<int, Va>> flagged;
    int calls = 0;
    std::int64_t pushed = -1;  // the immediate pushed last, while nothing else has been
    bool returned = false;
    for (Va p = at; p < at + 0x100;) {
        if (!client.InCode(p)) return {};
        hde32s h{};
        const unsigned len = hde32_disasm(client.Ptr(p), &h);
        if (h.flags & F_ERROR) return {};
        if (h.opcode == 0xCC) {
            if (returned) break;
            return {};
        }
        p += len;
        if (h.opcode == 0xC3 || (h.opcode == 0xC2 && h.imm.imm16 != 4)) return {};
        if (h.opcode == 0xC2) {
            returned = true;
            continue;
        }
        if (h.opcode == 0xFF && h.modrm_reg >= 2 && h.modrm_reg <= 5) return {};  // indirect calls and jumps
        if (h.opcode == 0xE8) {
            ++calls;
            if (pushed == 1 || pushed == 2) flagged.emplace_back(static_cast<int>(pushed), p + h.imm.imm32);
            pushed = -1;
            continue;
        }
        if (h.opcode == 0x6A) pushed = h.imm.imm8;
        else if (h.opcode == 0x68) pushed = h.imm.imm32;
        else if ((h.opcode >= 0x50 && h.opcode <= 0x57) || (h.opcode == 0xFF && h.modrm_reg == 6)) pushed = -1;
        // [reg + disp32], neither the stack nor the frame.
        if ((h.flags & F_MODRM) && h.modrm_mod == 2 && h.modrm_rm != 4 && h.modrm_rm != 5 && h.disp.disp32 >= 0x100)
            fields.insert(h.disp.disp32);
    }
    if (!returned || calls != 1 || flagged.size() != 1 || fields.empty()) return {};
    const std::uint32_t field = *fields.begin();
    if (*fields.rbegin() != field + 8) return {};
    for (std::uint32_t f : fields)
        if (f != field && f != field + 4 && f != field + 8) return {};
    if (!client.InCode(flagged[0].second)) return {};
    return {flagged[0].first, flagged[0].second, field};
}

ViewModelCarry FindCalcViewModelView(const Image& client, const std::vector<Va>& methods, std::string& why) {
    std::map<Va, ViewModelCarry> found;
    for (std::size_t slot = 0; slot < methods.size(); ++slot) {
        const Va m = methods[slot];
        if (found.count(m)) continue;
        const std::optional<Walk> w = TryWalk(client, m, 0x1000);
        if (!w || !Pops(*w, 12)) continue;
        std::vector<std::pair<Va, LocalSetter>> origins, angles;
        for (Va c : w->calls) {
            const LocalSetter s = ReadLocalSetter(client, c);
            if (s.flag == 1) origins.emplace_back(c, s);
            if (s.flag == 2) angles.emplace_back(c, s);
        }
        if (origins.size() != 1 || angles.size() != 1 || origins[0].second.invalidate != angles[0].second.invalidate) continue;
        ViewModelCarry c;
        c.calcViewModelView = m;
        c.calcSlot = static_cast<int>(slot);
        c.setLocalOrigin = origins[0].first;
        c.setLocalAngles = angles[0].first;
        c.originField = origins[0].second.field;
        c.anglesField = angles[0].second.field;
        found[m] = c;
    }
    if (found.size() != 1) {
        why = std::to_string(found.size()) +
              " C_BaseViewModel methods popping 12 hand the view model's pose to an origin and an angles setter, not one";
        return {};
    }
    return found.begin()->second;
}

ViewModelCarry FindViewModelCarry(const Image& client, std::string& why) {
    const std::vector<Va> tables = client.Vtables(".?AVC_BaseViewModel@@");
    if (tables.size() != 1) {
        why = "client.dll has " + std::to_string(tables.size()) + " C_BaseViewModel vtables, not one";
        return {};
    }
    return FindCalcViewModelView(client, client.Methods(tables[0], 1024), why);
}

}  // namespace uht::source
