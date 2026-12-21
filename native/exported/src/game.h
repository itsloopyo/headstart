// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

#include "code.h"
#include "exports.h"
#include "hooks.h"
#include "path.h"
#include <cameraunlock/memory/process_memory.h>
#include "profile.h"

// A profile bound to the modules of the game it runs in: every name resolved,
// every [[symbol]] and [[member]] found in the code, every path type-checked,
// every call site found. The backend hooks what this binds; exported_scan
// prints it for a game's files on disk.
namespace uht::exported {

// The executable and the DLLs mapped in this process, by their exports and code.
class Game {
public:
    // `name` is the module's file name; the executable comes first.
    void Add(const std::string& name, std::uintptr_t base);
    const Exports& Names() const { return exports_; }
    // The module code at `at` is in; throws when none is.
    const code::ModuleCode& CodeOf(std::uintptr_t at) const;
    const std::vector<std::unique_ptr<code::ModuleCode>>& Code() const { return code_; }
    // A module by file name, the executable for an empty one; throws when it
    // is not loaded.
    const code::ModuleCode& Module(const std::string& name) const;

private:
    Exports exports_;
    std::vector<std::unique_ptr<code::ModuleCode>> code_;  // as exports_.Modules()
};

// The parameters a call passes, `this` first for a member function.
std::vector<Type> CallParams(const Symbol& s);

struct BoundView {
    Symbol hook;
    std::vector<Type> params;
    hooks::Route route;
    BoundPath position, forward, up;
    std::optional<BoundPath> right, fov, camera;
    std::optional<Symbol> getFov, setFov;  // both or neither
    std::optional<Symbol> weaponMatrix;
    std::vector<std::uintptr_t> weaponReads;  // where weaponMatrix returns to in what fits the weapon to its own FOV, in order
    std::vector<std::uintptr_t> fovEases;  // where getFov returns to in what then calls setFov on the camera, in order
    struct Copy {
        BoundPath position, forward, up;
        std::optional<BoundPath> right;
        std::vector<Symbol> trackedDuring;
    };
    std::vector<Copy> copies;
};

struct BoundGate {
    profile::Gate spec;
    BoundPath path;
    std::vector<BoundPath> unless, unlessAny;
};

struct BoundArg {
    enum class Kind { From, Direction, Range, To, Scratch, Null, Integer, Path, Game };
    Kind kind = Kind::Null;
    std::int64_t value = 0;
    std::optional<BoundPath> path;  // Path
};

struct BoundCollision {
    Symbol call;
    std::vector<Type> params;
    std::vector<BoundArg> args;
    double radiusCm = 0;
    std::optional<BoundPath> onlyWhile;
    std::optional<BoundPath> nearClip;
    // With a `game` argument (profile.h Collision): the call is detoured, and
    // these are where its start and end point go.
    bool watched = false;
    std::size_t fromArg = 0, toArg = 0;
};

struct BoundFollow {
    profile::Follow spec;
    Symbol hook;
    std::vector<Type> params;
    hooks::Route route, positionRoute;
    std::optional<Symbol> positionHook;
    std::vector<Type> positionParams;
    std::optional<Symbol> positionOf;
    std::optional<BoundPath> positionAt;  // in the direction hook
    // A beam drawn on the screen (profile.h Follow screen_x): read in the
    // [view] hook. No hook is bound for it.
    std::optional<BoundPath> component, screenX, screenY;
};

struct BoundReticle {
    profile::Reticle spec;
    // Points: the draw and the call placing each point.
    Symbol hook, point;
    std::vector<Type> hookParams, pointParams;
    // Vertices: the stream's lock and unlock, and the calls `hook` makes to
    // each, which alone are redirected.
    Symbol lock, unlock;
    std::vector<code::CallSite> lockSites, unlockSites;
    // An element: each hook with the slots of the element class's own vtable
    // that hold it, and the calls that move the element.
    struct ElementHook {
        Symbol fn;
        std::vector<std::uintptr_t> slots;
    };
    std::vector<ElementHook> elementHooks;
    Symbol getPosition, getTopLeft, setPosition, parent, toLocal, setVisible, isVisible;
    Symbol screenPosition, size;  // in place of getTopLeft and toLocal, when they are named
    Symbol childCount, child;     // when they are named
    // A GUI element by path: the element, read in the [view] hook, and the
    // calls that place it.
    std::optional<BoundPath> gui;
    Symbol layout, setX, setY, getX, getY, screenToLocal;
    std::optional<BoundPath> distance;  // in the hook
    BoundPath width, height;            // in the hook
};

struct BoundWeapon {
    std::vector<std::string> classes;
    // [weapon] hook: the function that poses the weapon; the paths are in it.
    std::optional<Symbol> hook;
    std::vector<Type> params;
    hooks::Route route;
    BoundPath position, forward, up;
    std::optional<BoundPath> right;
    BoundPath fovScale;
};

struct Bound {
    BoundView view;
    std::vector<BoundGate> gates;
    std::vector<BoundPath> aiming;
    std::optional<BoundPath> zoomBase;
    std::optional<BoundCollision> collision;
    std::vector<BoundFollow> follows;
    std::optional<BoundReticle> reticle;
    std::optional<BoundWeapon> weapon;
    // What each name bound to, and what is off and why, for the log.
    std::vector<std::string> notes;
};

// Binds everything the profile names. Throws, naming the name or path, when
// any of it does not bind. What is read from the code or RTTI and this build
// does not give exactly one answer for (Undiscovered, path.h) turns off the
// collision, a [[follow]], the reticle, [weapon] or a [[copy]] that needs it, with a
// note; in the view, a gate, [ads] or [zoom] it throws like any other.
Bound Bind(const profile::Profile& p, const Game& game, const cameraunlock::memory::Memory& mem);

}  // namespace uht::exported
