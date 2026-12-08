// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "reticle.h"

#include <algorithm>

#include <Windows.h>

#include <cameraunlock/logging/file_log.h>

#include "aim_hold.h"
#include "classes.h"
#include "game.h"

namespace uht::asobo::reticle {
namespace {

namespace log = ::cameraunlock::logging;
using classes::Plausible;

using SetFloat = void(__fastcall*)(void* window, float value);

// How often the global is looked for while it is not found, for how much of the
// time the view is posed in play before the pose is held for it (the HUD dialog is
// made by then), and how often it is looked for while held.
constexpr std::uint64_t kLookAgainMs = 1000, kHoldAfterMs = 120000, kLookWhileHeldMs = 10000;
// The most windows walked under the HUD, and how deep.
constexpr int kMostWindows = 4096, kMostDepth = 64;
// A position the game set is told from the one this left by more than this.
constexpr float kMoved = 1e-5f;

}  // namespace

Reticle::Reticle(const cameraunlock::memory::pe::Image& image, const found::Gui& gui) : image_(image), gui_(gui) {}

std::uintptr_t Reticle::FindHud() {
    const std::uintptr_t base = game::At(0);
    const std::uintptr_t hudVtable = base + gui_.hud;
    if (global_) {
        const std::uintptr_t hud = game::Read<std::uintptr_t>(base + global_).value_or(0);
        if (Plausible(hud) && game::Read<std::uintptr_t>(hud).value_or(0) == hudVtable) return hud;
        missing_ = "the HUD dialog's global holds no HUD dialog this frame";
        return 0;
    }
    const std::uint64_t now = GetTickCount64();
    if (now - lastLookMs_ < (holding_ ? kLookWhileHeldMs : kLookAgainMs)) return 0;
    lookedMs_ += lastLookMs_ ? std::min(now - lastLookMs_, kLookAgainMs * 2) : 0;
    lastLookMs_ = now;
    const cameraunlock::memory::pe::Section& d = image_.Data();
    for (std::uint32_t at = d.rva; at + 8 <= d.rva + d.size; at += 8) {
        const std::uintptr_t p = image_.U64(at);
        if (Plausible(p) && game::Read<std::uintptr_t>(p).value_or(0) == hudVtable) {
            global_ = at;
            log::Line("reticle: the HUD dialog is the global at +0x%X", at);
            if (holding_) uht::hold::Ready("crosshair");
            holding_ = false;
            return p;
        }
    }
    missing_ = "no global in the game's data holds its HUD dialog yet";
    if (!holding_ && lookedMs_ >= kHoldAfterMs) {
        holding_ = true;
        missing_ = "no global in the game's data held its HUD dialog (CDialog_PLG_HUD_G) in two minutes of posed play";
        uht::hold::Missing("crosshair", missing_ + "; looked for every 10 s until it is found");
    }
    return 0;
}

void Reticle::LookWhileHeld() {
    if (holding_) FindHud();
}

std::uintptr_t Reticle::FindReticle(std::uintptr_t hud) const {
    const std::uintptr_t reticleVtable = game::At(gui_.reticle);
    struct At {
        std::uintptr_t window;
        int depth;
    };
    At stack[kMostDepth + 1];
    int top = 0, walked = 0;
    stack[top++] = {game::Read<std::uintptr_t>(hud + gui_.firstChild).value_or(0), 1};
    while (top > 0 && walked < kMostWindows) {
        const At at = stack[--top];
        if (!Plausible(at.window)) continue;
        ++walked;
        if (game::Read<std::uintptr_t>(at.window).value_or(0) == reticleVtable) return at.window;
        // The sibling first, so it is walked after the children.
        stack[top++] = {game::Read<std::uintptr_t>(at.window + gui_.nextSibling).value_or(0), at.depth};
        if (at.depth < kMostDepth && top <= kMostDepth)
            stack[top++] = {game::Read<std::uintptr_t>(at.window + gui_.firstChild).value_or(0), at.depth + 1};
    }
    return 0;
}

bool Reticle::Place(double dx, double dy) {
    const std::uintptr_t hud = FindHud();
    const std::uintptr_t window = hud ? FindReticle(hud) : 0;
    if (hud && !window) missing_ = "the HUD dialog holds no CPLGReticle_G window";
    // A reticle that went (a load, the main menu) is made again where the game
    // puts it; where the last one was kept is still compared, so one that comes
    // back where this left it is not taken for the game's.
    if (!window) {
        away_ = false;
        return false;
    }
    const std::optional<float> x = game::Read<float>(window + gui_.posX), y = game::Read<float>(window + gui_.posY);
    if (!x || !y) {
        missing_ = "the reticle's position does not read";
        return false;
    }
    // Where the game has it: what is there, unless it is where this left it.
    if (window != moved_ || std::fabs(*x - leftX_) > kMoved || std::fabs(*y - leftY_) > kMoved) {
        if (!seen_) {
            seen_ = true;
            log::Line("reticle: found under the HUD dialog, where the game has it at (%.4f, %.4f)", *x, *y);
        }
        moved_ = window;
        gameX_ = *x;
        gameY_ = *y;
        away_ = false;
    }
    const bool centred = dx == 0 && dy == 0;
    if (centred && !away_) return true;
    const auto setX = reinterpret_cast<SetFloat>(game::At(gui_.setPosX));
    const auto setY = reinterpret_cast<SetFloat>(game::At(gui_.setPosY));
    setX(reinterpret_cast<void*>(window), static_cast<float>(gameX_ + dx));
    setY(reinterpret_cast<void*>(window), static_cast<float>(gameY_ + dy));
    // Read back: the setters leave a change too small to matter unstored.
    const std::optional<float> leftX = game::Read<float>(window + gui_.posX), leftY = game::Read<float>(window + gui_.posY);
    if (!leftX || !leftY) {
        missing_ = "the reticle went while it was moved";
        return false;
    }
    leftX_ = *leftX;
    leftY_ = *leftY;
    away_ = !centred;
    return true;
}

}  // namespace uht::asobo::reticle
