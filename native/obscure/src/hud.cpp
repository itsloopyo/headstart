// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "hud.h"

#include <d3d9.h>

#include <cstdint>
#include <optional>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "character.h"
#include "d3d_check.h"
#include "discover.h"
#include "remaster.h"
#include "view.h"

namespace uht::obscure::hud {
namespace {

namespace log = ::cameraunlock::logging;

// A real player's HUD, drawn from CGame::Draw after the level. Its message
// text and progress bar are placed from the display's 2D area: player one's
// text at (width - 50, 30), player two's at (50, 30), the bar at width / 2 - 0x7D.
// The labels it draws for the item models (its two inventory sections' and its
// own, found in that order) are placed from the second world's camera, and that world is drawn
// across the display's own 2D area before the HUD (the whole window, or the
// 4:3 column under widescreen), so they keep that area to stay on their
// models. 2D vertices are moved right, as they are written, by the 2D area's left edge.
constexpr std::size_t kLabelDraws = 3;

using DrawFn = void(__fastcall*)(void* self);
DrawFn g_draw = nullptr;
DrawFn g_labelDraws[kLabelDraws] = {};
bool g_logged[character::kPlayers] = {};

// The display's own 2D area while a HUD draws in a half, else nothing.
struct Area {
    std::int32_t left, width;
};
std::optional<Area> g_whole;

using code::U32;
std::int32_t& I32(std::uintptr_t at) { return *reinterpret_cast<std::int32_t*>(at); }

const found::Core& C() { return found::Get().core; }
const found::Screen& S() { return *found::Get().screen.value; }
std::uintptr_t Left() { return found::Get().hud.value->left; }

int SeatOf(std::uintptr_t hud) {
    for (int i = 0; i < character::kPlayers; ++i)
        if (const std::uintptr_t real = found::RealPlayer(i); real && U32(real + found::Get().hud.value->playerHud) == hud) return i;
    return -1;
}

// While the window is split, each player's HUD is drawn in that player's half:
// the same halves the level is drawn in (view.cpp, the full viewport split at
// Width / 2), as the display's 2D area for the length of the draw.
void __fastcall Draw(void* self) {
    const auto hud = reinterpret_cast<std::uintptr_t>(self);
    const int seat = view::FirstPersonLook(0) && view::FirstPersonLook(1) ? SeatOf(hud) : -1;
    if (seat < 0) return g_draw(self);
    const std::uintptr_t display = U32(C().display);
    auto* const device = reinterpret_cast<IDirect3DDevice9*>(U32(display + S().device));
    D3DVIEWPORT9 full;
    Check(device->GetViewport(&full), "GetViewport");
    const std::int32_t half = static_cast<std::int32_t>(full.Width / 2);
    std::int32_t left = static_cast<std::int32_t>(full.X) + (seat == 0 ? 0 : half);
    std::int32_t width = seat == 0 ? half : static_cast<std::int32_t>(full.Width) - half;
    const Area before{I32(display + Left()), I32(display + S().width)};
    // Under widescreen the 2D area is a 4:3 column of the screen, so each HUD
    // takes the 4:3 column of its half.
    if (remaster::Whole()) {
        const remaster::Area column = remaster::Column43({left, width, static_cast<int>(full.Height)});
        left = column.left;
        width = column.width;
    }
    I32(display + Left()) = left;
    I32(display + S().width) = width;
    g_whole = before;
    g_draw(self);
    g_whole.reset();
    I32(display + Left()) = before.left;
    I32(display + S().width) = before.width;
    if (!g_logged[seat]) {
        g_logged[seat] = true;
        log::Line("hud: player %d's HUD was drawn in its own half, %d px wide from x %d", seat + 1, width, left);
    }
}

template <std::size_t I>
void __fastcall LabelDraw(void* self) {
    if (!g_whole) return g_labelDraws[I](self);
    const std::uintptr_t display = U32(C().display);
    const Area half{I32(display + Left()), I32(display + S().width)};
    I32(display + Left()) = g_whole->left;
    I32(display + S().width) = g_whole->width;
    g_labelDraws[I](self);
    I32(display + Left()) = half.left;
    I32(display + S().width) = half.width;
}

}  // namespace

void Install() {
    const auto& labels = found::Get().hud.value->labelDraws;
    cameraunlock::hooks::InstallHookOrThrow(found::Get().hud.value->draw, reinterpret_cast<void*>(&Draw), &g_draw, "the HUD draw");
    cameraunlock::hooks::InstallHookOrThrow(labels[0], reinterpret_cast<void*>(&LabelDraw<0>), &g_labelDraws[0], "a HUD item label draw");
    cameraunlock::hooks::InstallHookOrThrow(labels[1], reinterpret_cast<void*>(&LabelDraw<1>), &g_labelDraws[1], "a HUD item label draw");
    cameraunlock::hooks::InstallHookOrThrow(labels[2], reinterpret_cast<void*>(&LabelDraw<2>), &g_labelDraws[2], "a HUD item label draw");
    log::Line("hud: each player's HUD (%p) is drawn in that player's half while the window is split; the item labels keep the whole window",
              reinterpret_cast<void*>(found::Get().hud.value->draw));
}

}  // namespace uht::obscure::hud
