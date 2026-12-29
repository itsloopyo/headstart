// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <vector>

#include "cry_discovery.h"
#include "cry_profile.h"
#include "cry_value.h"
#include <cameraunlock/memory/memory_view.h>

// What discovery finds past the engine core, in the module the core is in:
// sizeof(CCamera) and the render pass, from the core's own functions;
// CryAction's game framework, the engine value `paused` and the player's look
// IK, from the engine's own names (task and condition names, RTTI); and what
// the profile asks for by name (the HUD elements a crosshair is placed
// through, a value's recipe, the console variables that size the interaction
// magnetism's box, a light worn on the head, a Flash reticle, a call to run
// with the head pose in the view camera; cry_named.h). Each is found or
// refused on its own, with the reason, and none of it is needed for the view.
namespace uht::cry {

// CCryAction, the IGameFramework: the module global its constructor stores
// itself in, its vtable, and the slots read through it (vtable byte offsets).
struct Framework {
    std::uintptr_t global = 0;
    std::uintptr_t vtable = 0;
    std::uint32_t getClientActor = 0;
    // Only the look IK chain reads it; empty, with clientEntityWhy saying why,
    // where the framework reaches the entity system some other way (Crysis
    // CryAction.dll).
    std::optional<std::uint32_t> getClientEntity;
    std::string clientEntityWhy;
};

// The game's own HUD crosshair, moved onto where the clean aim lands. `setter`
// is the one function every HUD cursor is placed through, as
// (this, element, const float pixels[2], int mode); it takes the point in the
// HUD's pixel space, which the renderer in the module global `renderer`
// reports through the getters at vtable byte offsets `widthSlot` and
// `heightSlot`. Only the calls returning to one of `returns` place a
// crosshair; the setter's other callers are left alone. All are RVAs.
struct HudCursor {
    std::uint32_t setter = 0;
    std::vector<std::uint32_t> returns;
    std::uint32_t renderer = 0;
    std::uint32_t widthSlot = 0;
    std::uint32_t heightSlot = 0;
    std::vector<std::uint32_t> dots;  // of `returns`, the ones for an element of [hud_cursor] dots
};

// The renderer's ProjectToScreen as [hud_projection]'s classes call it, all
// RVAs but `slot`. The calls are vtable calls on the object the module global
// `renderer` holds, at byte offset `slot`, with that object as this; `returns`
// are the addresses they return to. `projectors` are the functions in an RTTI
// vtable at that slot whose first vtable call is ISystem::GetViewCamera on the
// object the global `system` holds: projecting through the view camera, they
// see the game's own camera outside ISystem::Render.
struct HudProjection {
    std::uint32_t renderer = 0;
    std::uint32_t slot = 0;
    std::uint32_t system = 0;
    std::vector<std::uint32_t> projectors;
    std::vector<std::uint32_t> returns;
    bool operator==(const HudProjection&) const = default;
};

// A light worn on the head (cry_head_light.h), as RVAs and an offset.
// `capture` is a setter on the light component, (this, float, bool), that hands
// over each live one; `entityOffset` is where the component holds its entity;
// `classVtable` is the component class's vtable, so a recycled object is not
// taken for a light; `setPosRotScale` is IEntity::SetPosRotScale; and
// `transform` is where the entity holds its position, with the rotation 12 and
// the scale 28 bytes on.
struct HeadLight {
    std::uint32_t capture = 0;
    std::uint32_t entityOffset = 0;
    std::uint32_t classVtable = 0;
    std::uint32_t setPosRotScale = 0;
    std::uint32_t transform = 0;
    bool operator==(const HeadLight&) const = default;
};

// A reticle drawn by a Flash movie (cry_flash_reticle.h). `element` returns the
// HUD element, () and null through menus and loads; `call` calls a function of
// two floats on it, (element, const char* name, float x, float y), here the one
// named `function`. x and y are fractions of the stage, across and down. The
// game's own place for it is 0.5 across and, down, the float at `yOffset` into
// the block the module global `yBlock` points to. `element`, `call` and
// `yBlock` are RVAs.
struct FlashReticle {
    std::uint32_t element = 0;
    std::uint32_t call = 0;
    std::string function;
    std::uint32_t yBlock = 0;
    std::uint32_t yOffset = 0;
    bool operator==(const FlashReticle&) const = default;
};

// The player's look IK blender, a CPoseBlenderLook (cry_head.h): the way to
// it, and the class's own Prepare and SetTarget(const Vec3&), as RVAs and as
// the byte offsets in its RTTI vtable they were read off (cry_framework.cpp
// FindLookIk). Live blenders carry the vtable of the class's factory subclass,
// which holds the same functions there; an object that holds others is not
// the blender.
struct LookIk {
    value::Chain chain;
    std::uint32_t prepare = 0;
    std::uint32_t setTarget = 0;
    std::uint32_t prepareSlot = 0;
    std::uint32_t setTargetSlot = 0;
    bool operator==(const LookIk&) const = default;
};

// The render pass a frame is drawn through (cry_pass.h), as RVAs, each 0 when
// the profile's [view] pass_info is off or it was refused, with the reason.
// The head pose goes into a copy of the view camera handed to the pass info
// builder, the rendering camera gets the game's own camera back after each
// Render, and the occlusion prep is handed the copy.
struct Pass {
    std::uint32_t builder = 0;
    std::string builderWhy;
    std::uint32_t renderingCamera = 0;
    std::string renderingCameraWhy;
    std::uint32_t cullPrep = 0;
    std::string cullPrepWhy;
};

struct Game {
    // sizeof(CCamera), for the copies the backend keeps; 0 when refused.
    std::uint32_t cameraSize = 0;
    std::string cameraSizeWhy;
    Pass pass;
    // The interaction magnetism's screen box test, an RVA; 0 when the profile
    // has no [magnetism] or it was refused.
    std::uint32_t magnetismTest = 0;
    std::string magnetismTestWhy;
    std::optional<Framework> framework;
    std::string frameworkWhy;
    // Empty when [head] look is off or a step was refused.
    std::optional<LookIk> lookIk;
    std::string lookIkWhy;
    std::optional<HudCursor> hudCursor;
    std::string hudCursorWhy;
    std::optional<HudProjection> hudProjection;
    std::string hudProjectionWhy;
    std::optional<HeadLight> headLight;
    std::string headLightWhy;
    std::optional<FlashReticle> flashReticle;
    std::string flashReticleWhy;
    // [view] tracked: a function run with the head pose in the view camera
    // (a HUD update that projects world markers before Render), and the one
    // it calls that is handed the game's own camera back (an aim pick inside
    // it), RVAs; both 0 when either was not found.
    std::uint32_t trackedCall = 0;
    std::uint32_t cleanCall = 0;
    std::string trackedCallWhy;
    // [view] occlusion_prep: the coverage buffer prep the 3D engine runs ahead
    // of Render on the view camera (cry_pass.h FindOcclusionPrep), an RVA; 0
    // when the profile leaves it off or it was refused.
    std::uint32_t occlusionPrep = 0;
    std::string occlusionPrepWhy;
    // `paused` and every [values] recipe found, by name, and why each other
    // was not.
    std::map<std::string, value::Chain> values;
    std::map<std::string, std::string> missing;
};

Game DiscoverGame(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, const cameraunlock::memory::CodeMap& map, const Discovery& core,
                  const profile::Profile& profile);

// A build that keeps the engine in its own DLLs keeps CryAction's framework
// in CryAction.dll (Crysis) or in the exe (Crysis Warhead): only the framework, what is read through it and
// the [values] recipes are looked for there. The rest of the Game is left
// empty, its reasons too.
Game DiscoverFramework(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& module, const cameraunlock::memory::CodeMap& map, const profile::Profile& profile);

// The value `weapon_zoomed` found in `game`, a module of its own that holds the
// game's code (Crysis CryGame.dll), with the framework in `framework`
// (cry_actor.h FindZoomed); nothing, with `why` set, when it is not there.
std::optional<value::Chain> FindWeaponZoom(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& game, const cameraunlock::memory::CodeMap& gameMap,
                                           const cameraunlock::memory::ModuleMap& framework, const cameraunlock::memory::CodeMap& frameworkMap, const Framework& f,
                                           std::string& why);

// One line per finding, as RVAs from the module base.
std::vector<std::string> Describe(const Game& g, std::uintptr_t base);

}  // namespace uht::cry
