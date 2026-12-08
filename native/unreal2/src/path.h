// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <string>
#include <vector>

// A profile path, walked through live Unreal Engine 1 and 2 objects by
// reflected name: "level.Pauser", "pawn.Weapon.bZoomed", "controller.IsDead()".
// A segment names a property of whatever the walk holds, or with "()" a
// function run through ProcessEvent with its parameters zeroed, read for its
// ReturnValue or, as "Name(Param)", for its out parameter Param.
// "{bZoomed|bAiming}" takes the first name the object has. Names resolve
// against the live object's own class, so a game's subclass properties are found.
namespace uht::ue2 {

// controller: the actor the viewport draws for (a PlayerController in UE2,
// the PlayerPawn itself in UE1). pawn: its Pawn, or the controller in UE1.
// level: its LevelInfo. game: level.Game. hud: its myHUD. view_target: the
// actor PlayerCalcView answered as the one viewed from.
inline constexpr const char* kRoots[] = {"controller", "pawn", "level", "game", "hud", "view_target"};

struct Path {
    struct Segment {
        bool call = false;
        std::vector<std::string> names;  // a property: one, or the alternatives of {a|b}; a call: its name
        std::string out;                 // a call read for this out parameter; empty for ReturnValue
    };
    std::string text;
    std::string root;
    std::vector<Segment> segments;
};

// Throws std::invalid_argument naming what is wrong with `text`. `alone` lets
// a root stand without a segment (a class gate's "pawn").
Path ParsePath(const std::string& text, bool alone = false);

struct Value {
    enum class Kind { Bool, Int, Real, Object, Name } kind = Kind::Int;
    std::int64_t i = 0;
    double real = 0;
    std::uintptr_t object = 0;
    std::string name;

    bool Truthy() const;
    double Number() const;
    std::string ToString() const;
};

}  // namespace uht::ue2
