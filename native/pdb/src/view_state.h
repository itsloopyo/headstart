// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include <cameraunlock/camera/viewmodel_matrix.h>

#include "bound_values.h"
#include "convention.h"
#include "detour.h"
#include "lean.h"
#include "pose_applier.h"
#include "profile.h"
#include "symbols.h"
#include "view_types.h"

// What the view hook and the features hooked beside it (the crosshair, carried
// lights, the held weapon) hold between calls. It is one State so that Check
// can put all of it back as it found it.
namespace uht::pdb::view {

namespace viewmodel_matrix = ::cameraunlock::camera::viewmodel_matrix;

struct Gate {
    profile::Gate spec;
    Bound path;
    std::vector<Bound> unless, unlessAny;
    // spec.reason marked unreadable, for a gate that blocks when its path does not read.
    std::string unreadableReason;
};

// A global the view hook rebuilds from the view, with the clean view's copy
// of it and room for what it held while a scope sees the clean one.
struct Derived {
    std::string name;
    std::uintptr_t address = 0;
    std::vector<unsigned char> clean, held;
};

// The frame's view as the pose left it, for the HUD drawn after it.
struct Pose {
    Vec3 cleanLocation, location;
    Rot cleanRotation, rotation;
    double fov = 0;
    std::optional<double> frame;
};

// A profile::Condition bound: it holds while `path` reads `value`, or for !=
// while it reads anything else.
struct Condition {
    Bound path;
    double value = 0;
    bool equal = true;
};

struct Reticle {
    Bound x, y;
    std::optional<Bound> aspect, fov, width, height;
    bool relative = false;
    std::optional<Triple> aim;
    double distanceCm = 0;
    std::optional<Condition> when;
    bool loggedMove = false, loggedUnread = false;
};

// profile::ReticleFollow bound. `unlessInside` are indices into State::insides.
struct ReticleFollow {
    std::string hook;
    Bound x, y, width, height;
    std::vector<Condition> when;
    std::vector<std::size_t> unlessInside;
    std::optional<Bound> pincushion;
    std::optional<Condition> pincushionWhen;
    bool loggedMove = false, loggedUnread = false;
};

// A function that holds reticle follows off while it runs, and how deep in
// its calls the game is.
struct Inside {
    std::string function;
    int depth = 0;
};

// A light the head carries; profile::Follow says what each part is. With
// `angles` the light is aimed by them, and the rest are unset.
struct Follow {
    std::string hook;
    std::optional<Triple> angles;
    std::optional<Bound> component, owner;
    std::optional<Triple> from, to;
    bool logged = false;
};

// The held weapon's passes; profile::Weapon says what each part is.
struct Weapon {
    std::size_t matrix = 0;  // its index in State::derived
    std::uintptr_t inverse = 0;
    Bound worldFov, passFov;
    std::optional<Triple> muzzle;
    bool drawing = false;
    viewmodel_matrix::Mat drawn{};
    // How far from the clean eye towards the drawn one the passes draw from,
    // measured at the last read-back, so a frame's passes use the one before's.
    double eyeShare = 0;
    // What the last read-back left in the muzzle tag. The engine reads the tags
    // back on frames the model did not place them, and that is its own
    // read-back again, which says nothing of the muzzle's depth.
    std::optional<viewmodel_matrix::Vec> lastBack;
    bool loggedPass = false, loggedTags = false, loggedUnread = false;
};

struct State {
    profile::View::Mode mode = profile::View::Mode::Around;
    Convention convention = Convention::Quake;
    double cmPerUnit = 0;
    std::optional<Triple> position;
    std::optional<Triple> angles;  // [pitch, yaw, roll]
    std::optional<Bound> yaw, pitch, roll;
    std::optional<Bound> fov, frame, zoomBase;
    std::optional<Bound> activePointer;
    std::uintptr_t activeTarget = 0;
    std::vector<Derived> derived;
    bool haveClean = false;
    std::vector<Gate> gates;
    std::vector<Bound> aiming;
    std::optional<uht::view::PoseApplier> applier;
    std::optional<double> lastFrame;
    bool loggedFirst = false;
    std::optional<Pose> pose;
    std::optional<Reticle> reticle;
    std::vector<ReticleFollow> reticleFollows;
    int reticleFollowSlot = 0;  // the detour slot of reticleFollows[0]; the rest follow on
    std::vector<Inside> insides;
    int insideSlot = 0;  // likewise for insides
    std::unique_ptr<lean::Trace> lean;
    std::vector<Follow> follows;
    int followSlot = 0;  // the detour slot of follows[0]; the rest follow on
    std::optional<Weapon> weapon;
};
extern State g;

// A field of view in degrees that a view can be drawn at.
inline bool IsFov(double degrees) { return degrees > 0 && degrees < 180; }

// A function, or a global function pointer, which is waited on until the game
// has pointed it at code and then the code it points at is hooked. Without
// `wait` a function pointer's target is left at 0.
detour::Target ResolveHook(const Symbols& s, const std::string& name, bool wait);

}  // namespace uht::pdb::view
