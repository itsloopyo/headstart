// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "convention.h"
#include "path.h"
#include "profile_shared.h"

// A game's profile for the PDB backend. The PDB names everything; the profile
// says which names hold the view, which function to put the head pose in, and
// the game's own state that holds the pose off. Paths are parsed here and bound
// against the PDB once it is loaded (path.h).
//
// The shared sections (profile_shared.h) mean what they mean in every engine;
// [view] and [[scope]] are this backend's own.
namespace uht::pdb::profile {

// How the head pose reaches the view.
//
// Around: before each call of `hook`, the view fields hold the tracked view;
// after it they hold the game's again. For a function that renders from a view
// it is handed (Quake II's R_RenderFrame(refdef_t*)).
//
// Rebuild: `hook` builds the derived view state (`derived`: the view matrix,
// its axes) from the view fields. It runs once untracked, the derived globals
// are kept as the clean view, then it runs again on the tracked view fields,
// which then go back to the game's. Everything rendered after reads the tracked
// derived state; a [[scope]] with view = "clean" hands its function the clean
// one (Red Eclipse's setcammatrix, and recomputecamera aiming from cammatrix).
struct View {
    enum class Mode { Around, Rebuild };
    Mode mode = Mode::Around;
    std::string hook;
    Convention convention = Convention::Quake;
    double unitsPerMetre = 0;
    Path position;  // three floats: an array or a struct of x, y, z
    // Three floats [pitch, yaw, roll], or three paths of one float each.
    std::optional<Path> angles, yaw, pitch, roll;
    std::optional<Path> fov;  // the horizontal FOV the view is drawn at, in degrees
    // A number that changes once a frame (a frame counter). Calls of the hook
    // in the same frame then replay its pose; without it every call is a frame.
    std::optional<Path> frame;
    // The pose goes on only while this pointer path holds this global's address
    // ("camera1 == &camera"): passes that render from a camera of their own
    // are left alone.
    std::optional<Path> activePointer;
    std::string activeTarget;
    std::vector<std::string> derived;
};

struct Scope {
    std::string function;
};

// "<path> == <value>" or "<path> != <value>", the value an enumerator in the
// PDB or a whole number.
struct Condition {
    Path path;
    std::string value;
    bool equal = true;
};

// The game's crosshair, moved onto where the clean aim lands in the tracked
// view. `hook` draws it at the normalised screen point `x`, `y` (0 at the left
// and top, 1 at the right and bottom): its own float arguments, or globals it
// reads, which hold the moved point for the length of the call. The aim lands
// at `aim`, a world point in the game's units, or `distance_m` down the clean
// view. Projected with `fov` (the horizontal field of view the view is drawn
// with) or else [view] fov, and `aspect` (width / height); when the aim is
// behind the tracked view the crosshair is not drawn.
//
// With `relative`, `x` and `y` are where the game puts the crosshair, counted
// across a screen `width` by `height` (in the units x and y count in),
// integers or floats: for the call they are moved by as far as the aim moved
// on screen from the clean view to the tracked one, and the aspect is
// width / height.
//
// With `when = "<path> == <value>"`, only the calls where the condition holds
// draw the crosshair; the rest are left alone.
struct Reticle {
    std::string hook;
    Path x, y;
    std::optional<Path> aspect, fov, width, height;
    bool relative = false;
    std::optional<Path> aim;
    std::optional<Condition> when;
    uht::profile::ReticleShared shared;
};

// Something the game draws around its crosshair in a function of its own,
// such as a radar ring: for each call of `hook`, `x` and `y` (where it is
// drawn, as [reticle] relative counts them, across a screen `width` by
// `height`) are moved by as far as the clean aim moved on screen, the shift
// the [reticle] moves the crosshair by. The aim and field of view are the
// [reticle]'s, so they are read outside its hook's arguments.
//
// Only the calls where every `when` condition holds are moved, and none made
// from inside a function of `unless_inside`.
//
// `pincushion` names the curve of a warp the game draws this layer through,
// a pincushion that draws the middle 1 / (1 + curve) the size and leaves the
// corners where they are, while `pincushion_when` holds: the shift is then
// the one in the layer that the warp puts on the aim's point on screen. That
// centres it on the crosshair where the clean aim is at the middle of the
// screen, as in first person; elsewhere the warp's bend puts it a little off.
// While the aim is behind the tracked view it is not drawn, as the crosshair
// is not.
struct ReticleFollow {
    std::string hook;
    Path x, y, width, height;
    std::vector<Condition> when;
    std::vector<std::string> unlessInside;
    std::optional<Path> pincushion;
    std::optional<Condition> pincushionWhen;
};

// The lean is kept out of walls with the game's own line cast, a function the
// profile names and the arguments it is called with:
//
//   trace = "raycube(from, direction, distance, 19, 0, 0)"
//
// `from` and `direction` are passed as pointers to three floats (the game's
// vec, by pointer or reference) holding the start and the unit direction in
// the game's units and axes, `distance` as a float, and the rest as the
// integers written. It returns how far the line went before it hit something,
// in the game's units; anything short of `distance` is a hit. `normal` is
// where the game leaves the hit surface's normal, three floats.
//
// A cast that fills in a result it is handed is written
//
//   trace = "CL_Trace(result, from, zero, zero, to, 3)"
//
// `to` is the end point, `zero` three zeros (an empty box), and `result` a
// zeroed copy of what that argument points at. `fraction` then names how far
// along the line it went, 0 to 1, as a path in the trace's arguments
// ("arg0.fraction"), and `normal` may be one too ("arg0.plane.normal").
struct Trace {
    enum class Arg { From, Direction, Distance, To, Zero, Result, Literal };
    std::string function;
    std::vector<Arg> args;
    std::vector<std::uint64_t> literals;  // one per argument; used where args[i] is Literal
    // One per argument: enumerators in the PDB, or'd together at bind into the
    // literal ("RAY_CLIPMAT | RAY_POLY"); empty for a number.
    std::vector<std::vector<std::string>> literalNames;
    std::optional<Path> fraction;         // set when, and only when, the cast fills a result
    std::optional<Path> normal;

    bool FillsResult() const;
};

// A light the head carries, turned with the head by `multiplier` times the
// head's turn. `hook` is the function that places the light, each call for
// the thing `owner` (a path in its arguments) reads: the call is the carried
// light's when that matches what `component` reads. The light shines from
// `from` towards `to` (three floats each, in the hook's arguments); `to` is
// turned about `from` for the length of the call.
//
// Without owner, from and to, `component` is the angles the light is aimed
// by ([pitch, yaw, roll] in the view's convention, outside any call), and
// `hook` a function that only places the carried light: for the length of
// the call the angles are turned.
struct Follow {
    std::string hook;
    std::optional<Path> owner, from, to;
};

// The held weapon, drawn by `draw` in passes of its own, each started by a call
// of `pass` whose `pass_fov` is that pass's vertical FOV in degrees; the world
// is drawn at the vertical `world_fov`. `matrix` (a [view] derived global, 16
// floats as core camera/viewmodel_matrix.h lays them out) holds the weapon's own view for each
// pass, and the drawn view again after `draw`. `tags`, called inside `draw`,
// reads the point rounds leave from back off the weapon through `matrix` and
// `inverse` (the global inverse view-projection, 16 floats): for its call the
// two hold the clean view, so the rounds leave where the clean aim holds the
// gun. `muzzle` (three floats, in tags' arguments) is that point as the model
// placed it before `tags` and as read back after; how far along the read-back
// reach it sits says which eye the passes draw from, so in a pass at the FOV
// `tags` reads back through, the drawn muzzle is on the read-back point
// through any lean.
struct Weapon {
    std::string matrix, inverse;
    Path worldFov;
    std::string draw, pass, tags;
    Path passFov, muzzle;
};

using Gate = uht::profile::BasicGate<Path>;

struct Profile : uht::profile::Shared<Path> {
    // Directories besides the executable's that may hold its PDB, relative to it.
    std::vector<std::string> pdbDirs;
    View view;
    std::vector<Scope> scopes;  // functions that see the clean view
    std::optional<Reticle> reticle;
    std::vector<ReticleFollow> reticleFollows;
    uht::profile::CollisionShared collision;
    std::optional<Trace> trace;  // set while collision is on
    std::vector<Follow> followHooks;  // one per entry of follows, in order
    std::optional<Weapon> weapon;
};

// "raycube(from, direction, distance, 19, 0, 0)" as a Trace. Throws with what
// is wrong.
Trace ParseTrace(const std::string& text);

// Throws on a file that does not parse, or names a section, key or kind it does
// not know or this backend does not do.
Profile Parse(const std::string& text, const std::string& source);

// `dir`\<exe stem>.toml, else the profile in `dir` whose [game] exe or also_exe
// names `exeName`. Throws when there is none: this backend needs to be told
// where the view is.
Profile Load(const std::wstring& dir, const std::wstring& exeName);

}  // namespace uht::pdb::profile
