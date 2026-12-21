// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <optional>
#include <string>
#include <vector>

#include "path.h"
#include "profile_shared.h"

// A game's profile for the exported-symbol backend. Nothing about an engine is
// compiled in: the hook, the camera, the gates, the lean's world query and the
// lights the head carries are all named here, in the names the game's modules
// export (path.h). The shared sections (profile_shared.h) mean what they mean
// in every backend.
namespace uht::exported::profile {

using Gate = uht::profile::BasicGate<Path>;

// A function the modules do not export ([[symbol]]), found in the module's
// code each time the game starts, from something a patch is unlikely to move.
// It is found one way:
//   uses_string     the one function whose code loads this string
//   member_call_in  the one function that function calls on a member object
//                   of its own (`lea rcx, [this + n]`, then the call)
//   class + after   the virtual function of this RTTI class in the vtable
//                   slot after the one `after` (Class::function) has in the
//                   vtable of the Class that declares it, which the class
//                   holds at offset 0 (or is)
//   class + overrides
//                   the virtual function of this RTTI class in the vtable
//                   slot `overrides` (Class::function) has in the vtable of
//                   the Class that declares it: this class's override of it
//   class + slot_called_by
//                   the virtual function of this RTTI class in the one
//                   vtable slot that function calls through; the class's
//                   objects must hold one vtable
//   import_thunk    the one `jmp [rip+slot]` in the code of `module` whose
//                   slot is where the module imports this decorated (or C)
//                   name: how a DLL calls a virtual function another DLL
//                   exports, which its vtables point at
//   called_in + call
//                   the function `called_in` calls directly that is the
//                   call-th (from 1) it calls, counting each function once,
//                   in the order its code first calls them
// None found, or several, and what uses it is turned off with the reason in
// the log.
struct Recipe {
    std::string name;
    std::string module;  // uses_string, class and import_thunk: a file name; empty for the executable
    Signature sig;
    std::string usesString, memberCallIn, klass, after, overrides, slotCalledBy, importThunk, calledIn;
    int call = 0;  // with calledIn, from 1
};

// An offset in an object ([[member]]), for +[Name] and -[Name] in a path,
// found from the code or RTTI of `in`, one way:
//   passed_to  the n of the one `lea rcx, [this + n]` function `in` passes
//              to a call of this function: the member object it is called on
//   printed    the one offset function `in` reads through `this` between
//              loading this string and the call it passes it to
//   base       where class `in` holds this base class, from its RTTI
//   copy_of    how far on from the member a getter (Class::Getter) reads
//              function `in` copies its three floats through `this`: +[Name]
//              and then [Class::Getter] reach the copy
//   bit = "saved_and_cleared"
//              a mask for &[Name]: the one bit of the global `in` that the
//              module's functions save (mov r, [in]; shr r, n) and then clear
//              (and [in], ~(1 << n)), as a HUD saves whether it was shown
//              before it hides itself
//   object = "called_virtually"
//              the one member object function `in` calls virtual functions on
//   variable   with getter_of: where class `in`, held as its base getter_of,
//              keeps the float a getter returns for this variable name. The
//              module's code registers the name with a number (mov r32, n
//              right before the call after the name is loaded), and the one
//              function in the vtable of `in` at getter_of that switches on a
//              number through a table reads it, in case n, from this + offset
// None found, or several, and what uses it is turned off with the reason in
// the log.
struct Member {
    std::string name;
    std::string module;  // the module whose RTTI holds `in`, for base; empty for the executable
    std::string in, passedTo, printed, base, copyOf, bit, object, variable, getterOf;
};

// How a hook reaches its function: a detour on the function's first bytes;
// every direct call to it redirected, for a function whose prologue a detour
// cannot move (AVX in the first bytes); or every pointer to it in the
// module's constant data repointed, for a virtual function its callers reach
// only through a vtable.
enum class Patch { Detour, Callers, Pointers };

// One of the game's axes, signed, along a shared one.
struct Axis {
    int component = 0;  // 0 x, 1 y, 2 z
    double sign = 1;
};

// Where the camera's place and turn are, and how the head pose reaches them.
struct View {
    std::string hook;  // a function: an export, or a [[symbol]]
    Patch patch = Patch::Detour;
    // Callers only: keep the call sites in functions that also call each of these.
    std::vector<std::string> callersCalling;
    // The game's components along the shared forward, right and up axes.
    std::array<Axis, 3> axes{};
    double unitsPerMetre = 1;
    // Each an address of three floats. `backward` names a vector the camera
    // looks against, in place of `forward`.
    Path position;
    Path forward;
    bool backward = false;
    Path up;
    std::optional<Path> right;
    // The FOV the view is drawn at, degrees, across the screen's height
    // (`fov_axis` = "vertical") or its width ("horizontal"), as the game keeps it.
    std::optional<Path> fov;
    bool verticalFov = false;
    // Member functions of the hooked camera (arg0) that give and set that FOV in degrees, which
    // draw the player's GameFov: both or neither. Both are detoured: what the game sets is scaled on
    // its way to the camera, and `get_fov` gives the drawn FOV, except to a function that then calls
    // `set_fov` on the same camera, which gets the one the game set itself.
    std::string getFov, setFov;
    // A game that draws the weapon at a FOV of its own by moving it in the world: about the camera's
    // axes, by the camera's projection against that FOV. `weapon_matrix` is the member function that
    // gives the camera's axes and position as the columns of a 3x4 matrix kept row by row, and
    // `weapon_projection` the one that gives its projection. A function that calls both gets the clean
    // camera's axes from the first, so the weapon is moved about the aim and not about where the head
    // looks. `weapon_scale` is the size the game then draws the weapon at, about the eye.
    std::string weaponMatrix, weaponProjection;
    double weaponScale = 1;
    // The hook moves only this camera: arg0 must equal what the path reads.
    std::optional<Path> camera;
    // Where the hooked function copies the drawn basis to, each put back to
    // the clean one after it returns, so what reads them later (the aim, the
    // interaction ray) keeps the mouse's view. While a function in
    // `tracked_during` runs on the thread that drew the view, the copy holds
    // the drawn basis again: for what is drawn around the eye from the copy,
    // such as a sky dome, which the leaned eye would otherwise see move.
    struct Copy {
        Path position, forward, up;
        std::optional<Path> right;
        std::vector<std::string> trackedDuring;  // functions: exports, or [[symbol]]s
    };
    std::vector<Copy> copies;
};

// A carried light: the game sets its direction (and place) through exported
// setters each frame; the backend turns the direction by the head's turn
// times the player's LightMultiplier and moves it with the lean.
struct Follow {
    Patch patch = Patch::Detour;  // for both setters
    std::string hook;           // the direction setter
    int object = 0;             // the argument holding the object
    int direction = 1;          // the argument pointing at its direction
    bool backward = false;      // the direction it is given is the one it faces away from
    std::string positionHook;   // optional: the position setter, moved with the lean
    int position = 1;
    // Where the light is, one of: a getter of its place (this, out), or a
    // path to its three floats read in the direction hook.
    std::string positionOf;
    std::optional<Path> positionAt;
    std::vector<int> also;      // more vectors the hook is handed, turned with the direction
    std::vector<std::string> classes;  // RTTI class names the object must have one of
    double reachM = 1.5;        // only within this of the eye
    double withinDeg = 15;      // only aimed within this of the clean view
    // A beam drawn on the screen, in place of a light in the world: the game
    // places it from two floats, `screen_x` and `screen_y` (paths read in the
    // [view] hook, after its call). `screen_x_per` (`screen_y_per`) is how
    // far the first (second) changes to move the beam by a tangent of 1 of
    // its angle right of (up from) the drawn view's centre, signed. After each tracked view the
    // backend adds the place the head's turn times the multiplier puts the
    // beam at to what the game wrote, and when the player's view is drawn
    // clean it puts the game's values back if they still hold what was
    // written. `component` is
    // then a path read in the [view] hook (the object `classes` checks), and
    // none of the setter keys above is taken.
    std::optional<Path> component;
    std::optional<Path> screenX, screenY;
    double screenXPer = 0, screenYPer = 0;
};

// The world query that keeps a lean out of walls.
struct Collision : uht::profile::CollisionShared {
    std::string call;  // a function: an export, or a [[symbol]]
    // Each argument, one of:
    //   from       points at the cast's start, three floats
    //   direction  points at its unit direction
    //   range      points at a float holding the cast's length, which the
    //              call shortens to the hit
    //   to         points at the cast's end point, which the call moves back
    //              to the hit
    //   scratch    points at 256 zeroed bytes, fresh for each cast: a buffer
    //              the call fills (a hit record), or a class it takes by value
    //              that zeros make empty. x64 hands a class over by pointer
    //              only when it is not 1, 2, 4 or 8 bytes, and the export
    //              names no size: the profile is the check that it goes by
    //              pointer and fits in 256 bytes.
    //   null       0
    //   an integer
    //   a path     a pointer read in the view hook (argN is the hook's
    //              argument), or the address of an object held in place (a
    //              base class at +[Name]): the object a member call is made
    //              on; while it reads 0 no cast is made
    //   game       what the game itself passed in this place in its own
    //              latest aim trace, below
    // A hit is a nonzero return; args pass exactly one of range and to.
    //
    // With a `game` argument, `call` is detoured, and the game's own calls of
    // it that start within a metre of the clean eye and run along the clean
    // aim (to within a cosine of 0.999) are its aim traces: of those made in
    // the last quarter second, the longest is kept. A cast passes that call's
    // value for each `game` argument, and is made only while one is kept, so
    // the objects in it are ones the game called through moments ago. Its
    // own casts go to the function past the detour. args then pass from and
    // to, which the game's call is read by. For a call whose object and
    // filters nothing but the game's own calls gives.
    std::vector<std::string> args;
    // The call is made only while this reads nonzero: for one that reads the
    // world from a global of its own, the global.
    std::optional<Path> onlyWhile;
    // The near clip plane's distance in game units, read in the view hook.
    // The standoff is then the larger of radius_cm and the reach from the eye
    // to the near plane's corners at the camera's FOV and the game window's
    // shape, times 1.1: a wall nearer than the corners is cut away by the
    // near plane whatever radius_cm says. No cast is made while it, the FOV
    // or the window does not read.
    std::optional<Path> nearClip;
};

// The game's crosshair, moved onto where the clean aim lands in the tracked
// view, one of four ways.
//
// Points (`point`): while `hook` draws it, every call it makes to `point`
// places a 2D point at the pixel in the float arguments `x` and `y`, and each
// is moved by how far from the middle of the screen the aim lands. While the
// aim is behind the tracked view the crosshair is not drawn.
//
// Vertices (`lock` and `unlock`): `hook` writes the crosshair's screen
// vertices into a vertex stream itself. Its own calls to `lock` (this, u32
// count, u32 stride, ptr: returns where the vertices go) and `unlock` (this,
// u32 count, u32 stride: uploads them) are redirected, and at the unlock each
// locked vertex's first two floats, its pixel x and y, are moved like a
// point. No other caller of the two is touched. While the aim is behind the
// tracked view the crosshair is not drawn.
//
// An element (`element`): the crosshair is a UI element of the RTTI class
// `element`, and `hooks` are virtual functions (this alone) the UI calls on
// it each frame, reached through the slots of that class's own vtable that
// hold them (in the module each hook is in); only those slots are repointed.
// After each call the element is moved through exported member functions:
// `get_position` and `set_position` its place in its parent (a vec3 returned
// by value, and taken by reference), `get_top_left` where that puts its top
// left corner, `parent` the element it sits in, `to_local` a window pixel
// (x, y from the top left) into that parent's own space (float, float,
// float&, float&), `set_visible` and `is_visible`. Which way a larger place
// moves it is read once, from a nudge. While the aim is behind the tracked
// view the element is hidden, and shown again after. An engine that exports
// no `to_local` or `get_top_left` names `screen_position` and `size` in their
// place: the element's place in the UI's screen units and an element's size
// (vec3s returned by value). The nudge then reads how far a parent unit moves
// it in screen units, and a window pixel is taken into screen units by the
// size of the topmost element it sits in, which is taken to cover the window
// with its units growing right and down as window pixels do. Neither is
// measured: a profile that uses this way says where it was seen to hold.
// `child_count` (int, nothing taken) and `child` (the element at an int
// index), named together or not at all, and only with screen_position: the
// element is left where the game puts it, and each element at the bottom of
// its tree (one with nothing below it) is moved instead, by the change of
// place that a nudge along each axis shows moves it across the UI's screen,
// for an engine that draws an element from a place for its parents that
// moving a parent does not change.
//
// A GUI element by path (`gui`): a path read in the [view] hook gives the
// crosshair element each frame, and after each call of the hook it is placed
// through exported member functions: `layout` the element's layout, which
// `set_x` and `set_y` (this, float) place it with and `get_x` and `get_y`
// read, offsets in its parent's units that grow right and down; `parent` the
// element it sits in; `screen_to_local` a screen pixel in that element's own
// units (this, vec2 const&, vec3&, returning bool). The offsets the game left
// are kept and the aim's added to them. While the aim is behind the tracked
// view the element is moved off the screen, and with no tracked view it goes
// back. The aim lands where [collision]'s call finds the clean aim hits, or
// at infinity when it hits nothing within 100 m; without [collision], as for
// the other three.
//
// The others: the aim lands `distance` (game units, a path read in the hook)
// down the clean view, or distance_m when there is none. `width` and `height`
// are the screen's pixels, read in the hook ([view]'s for an element by path).
struct Reticle {
    std::string hook, point;
    int x = 1, y = 2;
    std::string lock, unlock;
    std::string element;
    std::vector<std::string> hooks;
    std::string getPosition, getTopLeft, setPosition, parent, toLocal, setVisible, isVisible;
    std::string screenPosition, size;
    std::string childCount, child;
    std::optional<Path> gui;
    std::string layout, setX, setY, getX, getY, screenToLocal;
    std::optional<Path> distance;
    Path width, height;
    uht::profile::ReticleShared shared;
};

// The weapon in the player's hands, where the game poses it from a camera of
// its own and draws it through the view's turn at a narrower FOV: [view] fov
// times `fov_scale`. Through that FOV the weapon's angle off the drawn view
// looks wider than the clean aim's does in the world, so it points away from
// the shot. After the view hook's call the weapon camera is turned about the
// drawn eye so the clean aim it points along lands where the world draws it.
// Each of the camera's vectors is an address of three floats, read in the
// view hook, and only while arg0 has one of the RTTI `classes`.
// With `hook`, the weapon is posed by that function from a camera its
// arguments hold: the vectors are read in its hook and turned before it runs,
// by the last view drawn tracked, and `classes` is not used.
struct Weapon {
    std::string hook;  // a function: an export, or a [[symbol]]
    Patch patch = Patch::Detour;
    std::vector<std::string> classes;
    Path position, forward, up;
    std::optional<Path> right;
    Path fovScale;
};

struct Profile : uht::profile::Shared<Path> {
    std::vector<Recipe> symbols;
    std::vector<Member> members;
    View view;
    std::vector<Follow> followHooks;  // one per [[follow]], in order
    Collision collision;
    std::optional<Reticle> reticle;
    std::optional<Weapon> weapon;
};

Profile Parse(const std::string& text, const std::string& source);

// The profile uht::profile::Find picks for `exeName` (both S.T.A.L.K.E.R.
// games run xrEngine.exe and are told apart by [game] files). Throws when
// none is for it: this backend has no engine defaults.
Profile Load(const std::wstring& dir, const std::wstring& exeName,
             const std::function<uht::profile::ExeFacts()>& exe = uht::profile::RunningExe);

}  // namespace uht::exported::profile
