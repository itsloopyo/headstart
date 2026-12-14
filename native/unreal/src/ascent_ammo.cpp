// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "ascent_ammo.h"

#include <algorithm>
#include <array>
#include <stdexcept>
#include <string>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/unreal/ue_objects.h>

namespace uht::ascent::ammo {
namespace {

namespace log = ::cameraunlock::logging;

constexpr std::size_t kPlayers = 4;

const ue::Discovery* g_d = nullptr;  // null where Install found something missing
const cu::Reflection* g_refl = nullptr;
std::uintptr_t g_gridSlot = 0;
std::int32_t g_slot = 0, g_parent = 0, g_column = 0, g_slots = 0, g_content = 0, g_visibility = 0;
std::uint8_t g_collapsed = 0;

// The controller class last asked for its panel, and where it keeps it.
std::uintptr_t g_controllerClass = 0;
std::optional<std::int32_t> g_panelField;

std::array<split_hud::MovedWidget, kPlayers> g_panels;

template <class T>
T Read(std::uintptr_t at) {
    return *reinterpret_cast<const T*>(at);
}

std::int32_t Offset(const cu::Reflection& refl, std::uintptr_t cls, const char* path, const char* name, const char* type) {
    if (!cls) throw std::runtime_error(std::string(path) + " is not loaded");
    const auto f = refl.Find(cls, name);
    if (!f || f->type != type) throw std::runtime_error(std::string(path) + "." + name + " is not a reflected " + type);
    return f->offset;
}

std::uintptr_t PanelOf(std::uintptr_t controller) {
    const std::uintptr_t cls = g_d->objects.Class(controller);
    if (cls != g_controllerClass) {
        g_controllerClass = cls;
        const auto f = g_refl->Find(cls, "PlayerHUDReference");
        g_panelField = f && f->type == "ObjectProperty" ? std::optional<std::int32_t>(f->offset) : std::nullopt;
        if (!g_panelField)
            log::Line("ammo: %s keeps no PlayerHUDReference, so the ammo panels stay where the game has them",
                      g_d->objects.Name(cls).c_str());
    }
    return g_panelField ? Read<std::uintptr_t>(controller + static_cast<std::uintptr_t>(*g_panelField)) : 0;
}

std::optional<Layout> LayoutOf(std::uintptr_t panel) {
    const std::uintptr_t slot = Read<std::uintptr_t>(panel + static_cast<std::uintptr_t>(g_slot));
    if (!slot || !g_refl->IsA(g_d->objects.Class(slot), g_gridSlot)) return std::nullopt;
    const std::uintptr_t grid = Read<std::uintptr_t>(slot + static_cast<std::uintptr_t>(g_parent));
    if (!grid) return std::nullopt;
    // The grid is in the widget tree of the widget that covers the window.
    const auto column = [](std::uintptr_t at) { return Read<std::int32_t>(at + static_cast<std::uintptr_t>(g_column)); };
    const std::uintptr_t slots = grid + static_cast<std::uintptr_t>(g_slots);
    int columns = 0;
    for (std::int32_t i = 0; i < Read<std::int32_t>(slots + 8); ++i) {
        const auto each = Read<std::uintptr_t>(Read<std::uintptr_t>(slots) + static_cast<std::uintptr_t>(i) * 8);
        const std::uintptr_t content = each ? Read<std::uintptr_t>(each + static_cast<std::uintptr_t>(g_content)) : 0;
        // The grid lays out no column for a panel that is folded away.
        if (content && Read<std::uint8_t>(content + static_cast<std::uintptr_t>(g_visibility)) != g_collapsed)
            columns = std::max(columns, column(each) + 1);
    }
    const split_hud::Places g = split_hud::PlacesOf(grid, g_d->objects.Outer(g_d->objects.Outer(grid)));
    return Layout{g.outer, g.size, split_hud::PlacesOf(panel, grid).size, column(slot), columns};
}

}  // namespace

void Install(const ue::Discovery& discovery, const cu::Reflection& refl) {
    const char* paths[] = {"/Script/UMG.Widget", "/Script/UMG.PanelSlot", "/Script/UMG.UniformGridSlot", "/Script/UMG.PanelWidget"};
    const auto t = discovery.objects.FindPaths({paths[0], paths[1], paths[2], paths[3]});
    g_slot = Offset(refl, t[0], paths[0], "Slot", "ObjectProperty");
    g_parent = Offset(refl, t[1], paths[1], "Parent", "ObjectProperty");
    g_column = Offset(refl, t[2], paths[2], "Column", "IntProperty");
    g_slots = Offset(refl, t[3], paths[3], "Slots", "ArrayProperty");
    g_content = Offset(refl, t[1], paths[1], "Content", "ObjectProperty");
    const auto visibility = refl.Find(t[0], "Visibility");
    if (!visibility || visibility->size != 1) throw std::runtime_error("Widget.Visibility is not a one-byte property");
    g_visibility = visibility->offset;
    g_collapsed = cu::EnumByte(discovery.objects, "/Script/UMG.ESlateVisibility", "Collapsed");
    g_gridSlot = t[2];
    g_refl = &refl;
    g_d = &discovery;
}

void Update(int player, std::uintptr_t controller, const std::optional<cu::split::Part>& part) {
    if (!g_d) return;
    if (!part || split_hud::Whole(*part)) return Release(player);
    const std::uintptr_t panel = PanelOf(controller);
    split_hud::MovedWidget& moved = g_panels[static_cast<std::size_t>(player)];
    if (moved.Widget() && panel != moved.Widget()) Release(player);
    if (!panel) return;
    // When a player leaves, those after them take a lower number, and the panel
    // may still be held under the old one.
    for (int other = 0; other < static_cast<int>(kPlayers); ++other)
        if (other != player && g_panels[static_cast<std::size_t>(other)].Widget() == panel) Release(other);
    // Nothing to place while the game keeps the panels folded away.
    const std::optional<Layout> layout = LayoutOf(panel);
    const std::optional<split_hud::Change> change = layout ? MoveTo(*layout, *part) : std::nullopt;
    if (!change) return;
    if (!moved.Widget())
        log::Line("ammo: player %d's panel goes to the bottom %s of their part of the split screen (by %.0f, %.0f)", player + 1,
                  split_hud::Outside(*part) == split_hud::Across::Left ? "left" : "right", change->by.x, change->by.y);
    moved.Move(panel, *change);
}

void Release(int player) {
    if (g_panels[static_cast<std::size_t>(player)].PutBack())
        log::Line("ammo: player %d's panel is where the game has it again", player + 1);
}

}  // namespace uht::ascent::ammo
