// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "dti.h"
#include "image.h"

// The action a player is playing now, read from the game's action
// controllers. Monster Hunter: World keeps what the hunter does, and what the
// camera does with him, as actions: one object of each action class
// (nHmAction::..., nPlCamAct::...), made once from a table of their classes
// and kept in sets in a controller (four in Monster Hunter: World), which
// names the one playing by its set and its number. The controller is no
// registered class; the backend finds its layout in the code that reads the
// action playing, and where the player keeps it by looking for a controller
// that holds an action of the class a profile names.
//
// That code (MonsterHunterWorld.exe+26a2d0, read in the running game's memory
// 2026-11-17) reads the set playing from a signed dword in the controller (-1:
// none), its number in the set from the next (-1: none), and the set's actions
// from an array of sets 16 bytes apart (the set doubled, then scaled by 8 in
// the load); FindLayout reads the three offsets and the sets' stride off it.
// How many sets there are it reads off the controller's add, which refuses a
// set at or past that count and then loads the set's actions as the reader
// does, the set doubled and scaled (MonsterHunterWorld.exe+269c43,
// `cmp eax, 4; jge`, then `add rcx, rcx; mov rcx, [rdi+rcx*8+68h]` within
// kAddInsns, read in a line through the jump the add takes within itself at
// +269ca3).
namespace uht::mtf::action {

struct Layout {
    // Where in the controller the set playing, its number and the first
    // set's actions are.
    std::uint32_t set = 0, number = 0, sets = 0;
    // How far apart the sets are.
    std::uint32_t stride = 0;
    // How many sets a controller has.
    int count = 0;
};
inline constexpr int kAddInsns = 64, kMostSets = 16;
// How many actions a set may hold, at most: Monster Hunter: World's camera
// controller holds 0x72 (exe+12a8bec).
inline constexpr int kMaxActions = 0x400;

// The layout read off the code above (64-bit only). Throws when no code of
// that shape is in the image, or two pieces of it disagree.
Layout FindLayout(const image::Image& img);

// The action the controller at `controller` is playing: its object, 0 when it
// plays none (its set or number -1), nothing when the controller does not
// read as one (a set or number out of range, an object of no registered
// class).
std::optional<std::uintptr_t> PlayingIn(const dti::Registry& reg, const Layout& layout, std::uintptr_t controller);

// Whether the controller at `controller` holds, in any of its sets, an action
// of class `dti` or one under it. A set ends at the first thing of no class,
// or after kNullRun empty entries in a row.
inline constexpr int kNullRun = 8;
bool Holds(const dti::Registry& reg, const Layout& layout, std::uintptr_t controller, std::uintptr_t dti);

// Where a player keeps a controller: in the player itself (`hop` < 0), or in
// the object of class `holder` whose pointer the player keeps at `hop`; the
// controller is `at` into that.
struct Place {
    std::int64_t hop = -1;
    std::uintptr_t holder = 0;
    std::uint32_t at = 0;
};

// Every place in `player` (of `playerSize` bytes) and in each object of a
// registered class it points to (one step, each object once) that reads as
// a controller: a set and number in range, playing an action or none
// (PlayingIn), and holding an action of a registered class. The player's own
// places come first.
std::vector<Place> FindControllers(const dti::Registry& reg, const Layout& layout, std::uintptr_t player, std::uint32_t playerSize);

// The controller `place` names in `player`, or 0 when the player does not
// hold it there now.
std::uintptr_t ControllerAt(const dti::Registry& reg, const Place& place, std::uintptr_t player);

// Of `places`, those whose controller in `player` holds an action of `dti`
// or one under it: the player's own when any of those does, else the others.
std::vector<Place> Holding(const dti::Registry& reg, const Layout& layout, const std::vector<Place>& places, std::uintptr_t player,
                           std::uintptr_t dti);

// The controllers each player holds, read once for every path that names an
// action (kept for the last kMostPlayers players) and read again only when a
// path finds none holding its class: first after kRetryMs, then twice as long
// each time up to kMaxRetryMs, the wait starting over once one is found.
class Controllers {
public:
    // Throws when the layout's count of sets is not one FindLayout gives.
    Controllers(const dti::Registry& reg, const Layout& layout);
    const std::vector<Place>& Of(std::uintptr_t player);
    // Asks for the player's controllers to be read again, when the wait is up.
    void Again(std::uintptr_t player);
    void Found() { retryMs_ = 0; }
    const dti::Registry& Registry() const { return *reg_; }
    const Layout& Shape() const { return layout_; }
    static constexpr double kRetryMs = 1000, kMaxRetryMs = 30000;
    static constexpr std::size_t kMostPlayers = 8;

private:
    const dti::Registry* reg_;
    Layout layout_;
    std::map<std::uintptr_t, std::vector<Place>> places_;
    double lookedMs_ = -kMaxRetryMs, retryMs_ = 0;
};

// "player.action(<class>)" in a profile: the action playing in the
// controller of the player the camera belongs to that holds `cls`'s actions,
// kept once one controller is found holding them, until the player changes.
// More than one is logged and not taken for that player.
class Playing {
public:
    Playing(Controllers& controllers, const dti::Class& cls) : controllers_(&controllers), cls_(&cls) {}

    // The action object playing (0: none), or nothing when the player is 0
    // or the controller cannot be read now.
    std::optional<std::uintptr_t> Of(std::uintptr_t player);

    // Whether the object `Of` gave is of the path's class or one under it.
    bool IsOfClass(std::uintptr_t action) const;

    const dti::Class& Class() const { return *cls_; }

private:
    Controllers* controllers_;
    const dti::Class* cls_;
    std::uintptr_t player_ = 0;
    std::optional<Place> place_;
    bool ambiguous_ = false, saidNone_ = false;
};

}  // namespace uht::mtf::action
