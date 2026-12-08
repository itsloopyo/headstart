// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "input.h"

#include <Windows.h>

#include <cstdint>
#include <iterator>
#include <stdexcept>
#include <string>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "character.h"
#include "discover.h"
#include "press.h"
#include "raw_mouse.h"
#include "view.h"

namespace uht::obscure::input {
namespace {

namespace log = ::cameraunlock::logging;

// The sticks as the poll leaves them, -1000..1000 past a 0.24 dead zone; the
// mouse state is a DIMOUSESTATE2, whose lX and lY are the move since the read before.
constexpr double kFull = 1000.0;

using code::U32;
std::int32_t I32(std::uintptr_t at) { return *reinterpret_cast<const std::int32_t*>(at); }

const found::Input& In() { return *found::Get().input.value; }

// The raw mouse is read only once a keyboard player needs it. When the game
// has a mouse of its own, its DirectInput device is the one read: registering
// the raw mouse could take the mouse from DirectInput, which may read it as
// raw input itself.
bool g_rawStarted = false;
raw_mouse::Counts g_raw;
// Why the raw mouse could not be read, once it failed to start: it is not
// tried again, and the look says so.
std::string g_rawFailed;

// The mouse wheel, from the game's mouse or the raw mouse, in notches.
press::Notches g_notches;
long g_wheelRest = 0;
// When the level was last drawn: the buttons press nothing in a menu or a
// load the level is not drawn behind.
ULONGLONG g_lastDraw = 0;
constexpr ULONGLONG kDrawnWithinMs = 250;

void Wheel(long delta) {
    g_wheelRest += delta;
    g_notches.Add(static_cast<int>(g_wheelRest / WHEEL_DELTA));
    g_wheelRest %= WHEEL_DELTA;
}

bool Pad(std::uint32_t type) { return type >= In().firstPad && type <= In().lastPad; }

// The controller player `player` plays with, once that player is in the game.
std::uintptr_t Controller(int player) {
    if (!found::Get().input.value) return 0;
    const std::uintptr_t real = found::RealPlayer(player);
    if (!real) return 0;
    // Seen empty while a door loads the next room.
    const std::uintptr_t axis = U32(real + In().firstAxis);
    if (!axis) return 0;
    return U32(axis + In().axisController);
}

}  // namespace

std::optional<Stick> RightStick(int player) {
    const std::uintptr_t c = Controller(player);
    if (!c) return std::nullopt;
    if (!Pad(U32(c + In().type))) return std::nullopt;
    return Stick{I32(c + In().rightX) / kFull, I32(c + In().rightY) / kFull};
}

// The game's DirectInput mouse, which it makes only with the mouse turned on
// in its input setup.
std::uintptr_t Mouse() {
    if (!found::Get().input.value || !In().nodesWhy.empty()) return 0;
    // Walked by hand: the game's own rewind and next move a cursor the game keeps in the list.
    for (std::uintptr_t node = U32(U32(In().input) + In().controllers + In().firstNode); node; node = U32(node + In().nodeNext)) {
        const std::uintptr_t c = U32(node + In().nodeController);
        if (U32(c + In().type) == In().mouseType) return c;
    }
    return 0;
}

bool OnKeyboard(int player) {
    const std::uintptr_t c = Controller(player);
    return c && U32(c + In().type) == In().keyboard;
}

void TakeMouse(bool drop) {
    g_raw = {};
    g_lastDraw = GetTickCount64();
    if (drop) {
        g_notches.Clear();
        g_wheelRest = 0;
    }
    if (const std::uintptr_t mouse = Mouse(); mouse && !drop && U32(mouse + In().polled) == In().pollRead)
        Wheel(I32(mouse + In().mouse + 8));
    if (!g_rawStarted) {
        bool needed = false;
        for (int player = 0; player < character::kPlayers; ++player) needed = needed || OnKeyboard(player);
        // Without the controller list's nodes it cannot be told whether the
        // game has a mouse of its own, which the raw mouse could take.
        if (!needed || !In().nodesWhy.empty() || Mouse() || !g_rawFailed.empty()) return;
        // Only the mouse look needs it, so a failure costs that and not the game.
        try {
            raw_mouse::Start();
        } catch (const std::runtime_error& e) {
            g_rawFailed = e.what();
            log::Line("input: no mouse look for a player on the keyboard: %s", e.what());
            return;
        }
        g_rawStarted = true;
        return;
    }
    const raw_mouse::Counts counts = raw_mouse::Take();
    if (drop) return;
    g_raw = counts;
    // A game mouse turned on after the raw mouse started has its own wheel.
    if (!Mouse()) Wheel(counts.wheel);
}

std::optional<Counts> MouseMove(int player) {
    if (!OnKeyboard(player) || !In().nodesWhy.empty()) return std::nullopt;
    if (const std::uintptr_t mouse = Mouse()) {
        if (U32(mouse + In().polled) != In().pollRead) return std::nullopt;
        return Counts{static_cast<double>(I32(mouse + In().mouse)), static_cast<double>(I32(mouse + In().mouse + 4))};
    }
    if (!g_rawStarted) return std::nullopt;
    return Counts{static_cast<double>(g_raw.x), static_cast<double>(g_raw.y)};
}

const char* LooksWith(int player) {
    const std::uintptr_t c = Controller(player);
    if (!found::Get().input.value) return "nothing: the game's input was not found";
    if (!c) return "nothing: no controller";
    const std::uint32_t type = U32(c + In().type);
    if (Pad(type)) return "a pad's right stick";
    if (type != In().keyboard) return "nothing: a controller of a type it does not read";
    if (!In().nodesWhy.empty()) return "nothing: on the keyboard, the game's controller list was not read";
    if (Mouse()) return "the game's mouse (DirectInput)";
    if (!g_rawFailed.empty()) return "nothing: on the keyboard, the game has no mouse and the raw mouse did not start";
    return "the mouse (raw input)";
}

namespace {

const found::Actions& Act() { return *found::Get().actions.value; }

using EvaluateFn = std::uintptr_t(__fastcall*)(std::uintptr_t, void*);
EvaluateFn g_evaluate = nullptr;

constexpr std::uint32_t kDikX = 0x2D;  // DirectInput's DIK_X

int g_pressingFor = -1;
bool g_loggedXBound = false, g_loggedMouseBound = false;
// A button holds its action only once it has been seen up in first person, so
// a button held on the way in, or the click that brought the game to the
// front, presses nothing.
bool g_armed[4] = {};

bool Down(int vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; }

// GetAsyncKeyState reads the buttons as they are on the mouse; Windows' swap
// makes the right one primary.
bool Primary() { return Down(GetSystemMetrics(SM_SWAPBUTTON) ? VK_RBUTTON : VK_LBUTTON); }
bool Secondary() { return Down(GetSystemMetrics(SM_SWAPBUTTON) ? VK_LBUTTON : VK_RBUTTON); }

// Player `real`'s axis in `slot` when a key on the keyboard holds it, else 0.
std::uintptr_t KeyAxis(std::uintptr_t real, std::uintptr_t slot) {
    const std::uintptr_t axis = U32(real + slot);
    if (!axis) return 0;
    const std::uintptr_t c = U32(axis + In().axisController);
    return c && U32(c + In().type) == In().keyboard ? axis : 0;
}

// Whether the player binds one of its controls to the game's own mouse,
// whose buttons are then the game's to read.
bool MouseBound(std::uintptr_t real) {
    for (const std::uintptr_t slot : Act().slots) {
        const std::uintptr_t axis = U32(real + slot);
        const std::uintptr_t c = axis ? U32(axis + In().axisController) : 0;
        if (c && U32(c + In().type) == In().mouseType) {
            if (!g_loggedMouseBound) {
                g_loggedMouseBound = true;
                log::Line("input: a control is bound to the game's mouse, so the mouse buttons are left to the game");
            }
            return true;
        }
    }
    return false;
}

// Whether the player binds X to one of the game's controls, which X then
// does alone.
bool XBound(std::uintptr_t input, std::uintptr_t real) {
    const std::uintptr_t table = U32(input + Act().keyTable);
    for (const std::uintptr_t slot : Act().slots) {
        const std::uintptr_t axis = KeyAxis(real, slot);
        if (axis && U32(table + U32(axis + Act().code) * 4) == kDikX) {
            if (!g_loggedXBound) {
                g_loggedXBound = true;
                log::Line("input: X is bound to one of the game's controls, so it does not press the action as well");
            }
            return true;
        }
    }
    return false;
}

// The player on the keyboard whose view is at its eyes, else -1.
int PressingFor() {
    if (GetTickCount64() - g_lastDraw > kDrawnWithinMs) return -1;
    for (int player = 0; player < character::kPlayers; ++player)
        if (OnKeyboard(player) && view::FirstPersonWanted() && view::FirstPersonLook(player)) return player;
    return -1;
}

std::uintptr_t __fastcall Evaluate(std::uintptr_t self, void* edx) {
    // The update runs once a frame and returns early when called again.
    if (U32(self + Act().evaluated)) return g_evaluate(self, edx);
    const int player = PressingFor();
    if (player != g_pressingFor) {
        g_pressingFor = player;
        if (player < 0) log::Line("input: the mouse buttons are the game's again");
        else log::Line("input: in first person the mouse buttons press player %d's controls", player + 1);
    }
    const bool front = raw_mouse::GameHasForeground();
    if (player < 0 || !front) {
        g_notches.Clear();
        for (bool& a : g_armed) a = false;
        return g_evaluate(self, edx);
    }
    const std::uintptr_t real = found::RealPlayer(player);
    const std::uintptr_t keyboard = Controller(player);
    const bool mouse = !MouseBound(real);
    const bool x = (*reinterpret_cast<const std::uint8_t*>(keyboard + Act().keys + kDikX) & 0x80) && !XBound(self, real);
    const bool notch = g_notches.Step();
    struct Hold {
        std::uintptr_t axis;
        bool on;
        std::uint32_t heldBefore;
    } holds[] = {
        {KeyAxis(real, Act().action), (mouse && Primary()) || x, 0},
        {KeyAxis(real, Act().aim), mouse && Secondary(), 0},
        {KeyAxis(real, Act().target), mouse && (Down(VK_MBUTTON) || notch), 0},
        {KeyAxis(real, Act().character), mouse && (Down(VK_XBUTTON1) || Down(VK_XBUTTON2)), 0},
    };
    for (std::size_t i = 0; i < std::size(holds); ++i) {
        Hold& h = holds[i];
        if (!h.on) g_armed[i] = true;
        h.on = h.on && g_armed[i];
        if (h.axis) h.heldBefore = U32(h.axis + Act().held);
    }
    const std::uintptr_t result = g_evaluate(self, edx);
    const std::uint32_t ms = U32(self + Act().frameMs);
    for (const Hold& h : holds) {
        if (!h.axis || !h.on) continue;
        const auto at = [&](std::uintptr_t member) { return reinterpret_cast<std::uint32_t*>(h.axis + member); };
        press::Axis a{*at(Act().value), *at(Act().pressed), *at(Act().released), *at(Act().held)};
        press::HoldToo(a, h.heldBefore, ms);
        *at(Act().value) = a.value;
        *at(Act().pressed) = a.pressed;
        *at(Act().released) = a.released;
        *at(Act().held) = a.held;
    }
    return result;
}

}  // namespace

void InstallButtons() {
    cameraunlock::hooks::InstallHookOrThrow(Act().evaluate, reinterpret_cast<void*>(&Evaluate), &g_evaluate, "CHVInputDX9's update of the bound axes");
    log::Line("input: in first person, left mouse and X press the action (it fires while aiming), right mouse aims, the wheel "
              "and middle mouse change target, the side buttons change character");
}

}  // namespace uht::obscure::input
