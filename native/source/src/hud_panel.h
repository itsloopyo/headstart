// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include "image.h"

// Where a HUD panel's Paint puts the crosshair it centres on the screen size,
// and the vgui panel that Paint draws on, whose bounds clip what it draws.
namespace uht::source {

// How far off the centre of a `width` x `height` view a Paint that centres
// its drawing on half the screen size has to draw for its centre to land on
// (x, y): GetScreenSize answers 2 * dx and 2 * dy more while it runs.
struct PaintShift {
    int dx = 0, dy = 0;
};
PaintShift ShiftTo(double x, double y, int width, int height);

// A vgui panel's place in its parent and its size. The HUD's panels sit in
// the HUD viewport, which covers the screen from 0, 0.
struct PanelRect {
    int x = 0, y = 0, wide = 0, tall = 0;
};

// The panel grown so its right and bottom edges reach the screen's, or
// nullopt when they already do. A Paint shifted right or down draws past the
// edges the game gave its panel (Portal's HUDQuickInfo is 640 by 480 in
// hudlayout.res, 4/3 of the screen height wide), and vgui clips it there.
std::optional<PanelRect> GrownToScreen(const PanelRect& panel, int screenWide, int screenTall);

// The fields that methods shaped as plain field getters return from `this`
// (x86 `mov eax, [ecx+d]; ret`, x64 `mov rax, [rcx+d]; ret`), in slot
// order, each once.
std::vector<std::int32_t> FieldGetters(const Image& image, const std::vector<Va>& methods);

// How many pointer-sized fields of a VPanel, after its vtable, are searched
// for its client panel.
constexpr std::size_t kVPanelFieldsSearched = 16;

// vgui::Panel keeps its VPANEL, the address of vgui2.dll's VPanel for it, in
// a field its GetVPanel getter returns, and the VPanel keeps the panel's
// IClientPanel, vgui::Panel's first base, among its first fields (vgui2's
// VPanel::Init stores it at +0x24 in Portal's build). The one VPanel held in
// `fields` of `panel` whose vtable is one of `vpanelVtables` and that holds
// `panel` back, and the field holding it; vpanel 0 with the reason in `why`
// when none or more than one does.
struct HeldVPanel {
    Va vpanel = 0;
    std::int32_t field = 0;
};
HeldVPanel VPanelOf(const void* panel, const std::vector<std::int32_t>& fields, const std::set<Va>& vpanelVtables, std::string& why);

}  // namespace uht::source
