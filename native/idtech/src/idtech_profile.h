// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "id_path.h"
#include "profile_shared.h"

// A game's profile for the id Tech 4/6/7 backend: the sections every backend
// shares (profile_shared.h) plus what only this engine has. Game state is
// read by path in a [[gate]]: a console variable, `cvar.<name>`, in 32-bit
// id Tech 4, or a field of a live object by the names the engine's own type
// tables give it, `<Class>.field.field`, in id Tech 6 (the id Tech 5
// backend's paths, id_path.h). [ads] aiming takes only the second kind. A
// profile naming a path anywhere else ([[follow]], [zoom] base) is refused at
// load rather than ignored.
namespace uht::idtech::profile {

inline constexpr char kEngine[] = "idtech";

struct Path {
    std::string text;
    std::string cvar;  // the console variable's name, for cvar.<name>
    // A <Class>.field path, read through the type tables.
    std::optional<uht::idt::Path> object;
};

// A camera a front end draws a 3D menu from: where it stands and the unit
// vector it looks along, engine units and axes.
struct MenuEye {
    std::array<double, 3> eye;
    std::array<double, 3> forward;
};

struct Profile : uht::profile::Shared<Path> {
    // [gates] player_view: in id Tech 4, draw the head pose only on views the
    // player looks through. Doom 3 gives those a viewID of the player's entity
    // number plus one and every other view (a camera, a mirror, a screen in
    // the world, a cutscene) zero (DOOM-3 neo/game/Player.cpp
    // CalculateRenderView; DOOM-3-BFG neo/d3xp/Player.cpp the same).
    bool playerViewGate = true;
    // [gates] menu_eyes: hold the pose off while the clean eye is within a
    // unit of one of these points, engine units, looking the camera's way:
    // the cameras an id Tech 6 front end draws its 3D menus from, which no
    // viewID marks.
    std::vector<MenuEye> menuEyes;
    // [view] units_per_metre: id Tech 4 measures in inches.
    double unitsPerMetre = 39.3701;
    // [collision]: the lean kept out of walls by the render world's Trace.
    uht::profile::CollisionShared collision;
    // [reticle] sprites: the Flash HUD sprites that are the crosshair, drawn
    // on the clean aim; none leaves the crosshair where the game puts it. In a
    // 64-bit game "file.swf:name" is that sprite of that SWF only.
    uht::profile::ReticleShared reticle;
    std::vector<std::string> reticleSprites;
    // [reticle] guis: Doom 3's GUIs that are the crosshair, by the name the
    // game loads them by (the player's cursor GUI, guis/cursor.gui), each
    // drawn moved onto the clean aim.
    std::vector<std::string> reticleGuis;
    // [reticle] windows: BRINK's sdUI windows that are the crosshair, by the
    // name their windowDef gives them (gui hud: crosshairParent, which every
    // part of the crosshair is laid out in), each laid out moved onto the
    // clean aim with everything in it.
    std::vector<std::string> reticleWindows;
    // [reticle] placed_in_world: the game draws its crosshair on a model it
    // places in the world each frame from the player's own eye and view axis
    // (DOOM (2016): a world GUI model about 15 cm ahead of it). Under a head
    // turn that model stays on the clean aim by itself while the pose goes
    // only on the renderer's copy of the view (id Tech 6 and later); under a
    // lean it is moved against aim_point. Not with sprites, guis or windows.
    bool reticleInWorld = false;
    // [reticle] aim_point: with placed_in_world, the idVec3 where the game's
    // own aim trace ends, a <Class>.field path. The crosshair and HUD models
    // are placed from the clean eye, so under a lean they are moved against
    // this point to stay on the shot. Required with placed_in_world. With
    // sprites (id Tech 6 and later), the sprites are moved to where this point
    // lands in the drawn view, and distance_m out along the clean aim while
    // it does not read.
    std::optional<Path> reticleAimPoint;
    // [reticle] element: a logic UI crosshair (id Tech 7), as the system
    // controller class and its field that points at the crosshair's SWF sprite
    // element, "Class.field" (Indiana Jones and the Great Circle:
    // "idLogicUISystemController_CrosshairRelic.spriteParent"). The element is
    // drawn moved from its resting place to where the clean aim lands.
    // [reticle] element_update: a field of that controller its per-frame
    // update writes, which is how that update is known among its virtuals;
    // the controller is caught there. Given with element and only with it.
    std::string reticleElementClass;
    std::string reticleElementField;
    std::string reticleElementUpdate;
    // [reticle] canvas: an idUi canvas crosshair (DOOM: The Dark Ages), as the
    // idUIWidget class of the HUD screen that holds the crosshairs
    // ("idUIWidget_Hud_Screen_Reticle"). That screen and every shape under it
    // are drawn moved to where the clean aim lands (idtech_canvas.h). Not with
    // sprites, guis, windows, placed_in_world or element.
    std::string reticleCanvas;
    // [markers] element: the logic UI's world-pinned marker element class
    // (idLogicUIInworldMarkerElement), whose projection is handed a copy of
    // its view carried by the head pose, so a marker stays on what it marks
    // under a head turn.
    std::string markerElement;
    // [markers] hud: a class of the Flash HUD that draws markers on points of
    // the world (DOOM Eternal's "idHUD_POI"). The function it projects those
    // points with, which every such HUD element shares, is handed the point
    // as the turned head sees it (idtech_discovery.h, HudProjection). Not
    // with element.
    std::string markerHud;
    // [lacks] light and head: what the game itself lacks, for a feature it
    // cannot have whatever the backend does (no torch, no head drawn). The
    // feature log gives this as the reason in place of the backend's own.
    std::optional<std::string> lacksLight;
    std::optional<std::string> lacksHead;
};

// Throws std::runtime_error on a file that does not parse, or names a key or
// section this backend does not read.
Profile Parse(const std::string& text, const std::string& source);

// `dir`\<exe stem>.toml, else the profile in `dir` whose [game] exe or
// also_exe names `exeName`, else the engine defaults.
Profile Load(const std::wstring& dir, const std::wstring& exeName);

}  // namespace uht::idtech::profile
