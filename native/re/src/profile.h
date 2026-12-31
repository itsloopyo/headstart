// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <cstdint>
#include <functional>
#include <optional>
#include <string>
#include <vector>

#include "profile_shared.h"

// A game's profile for the RE Engine backend: the names of the game's own types,
// fields, joints and GUIs that the shared code looks for. Everything that is not a
// name the game chose (how a rig carries a lean, how a head turns, how a light
// leads the view) is the same in every game and lives in code.
namespace uht::re::profile {

// A check that holds the pose off: a getter or an integer field on one of the
// game's managed singletons, and the answer that means the frame is not gameplay.
// A field holds while it is not zero. A getter may be followed by more getters,
// each called on the object the one before answered (the player's state hangs
// off a manager); a null on the way means the check does not hold, so a "null"
// check after `then` holds only for a null from the last getter. The engine's
// own checks (time stopped, no primary camera) need no profile.
struct GateCheck {
    enum class HoldsWhen { True, Null, NotNull, ZeroOrMore, NotZero, OtherThan };
    // The type read: a singleton with a static get_Instance; a component with
    // none, taken from the scene (Village's app.GUIManager); or a static class
    // whose `method` is static (Village's app.PauseProxy), read on no object.
    std::string singleton;
    // One of the two is set.
    std::string method;
    std::string field;
    // Getters taking nothing, called in turn on what `method` answered; the
    // last one's answer is what holds_when reads. Only after a method. A step
    // "app.Sub.get_X" calls get_X on an answer that is an app.Sub (a type
    // deriving from what the step before answers), and gives no answer on a
    // frame it is not one.
    std::vector<std::string> then;
    HoldsWhen holdsWhen = HoldsWhen::True;
    // For OtherThan: the constants of the enum the getter answers that mean
    // gameplay (Monster Hunter Rise's camera type PlayerCamera, its game
    // status Village or Quest); the check holds while the answer is none of
    // them. Their values are read from the type database by name.
    std::vector<std::string> values;
    // For a last getter that takes one enum instead of nothing (Monster Hunter
    // Rise's snow.player.PlayerBase.isActionStatusTag(snow.player.ActStatus)):
    // `argEnum` is the enum's full name and `args` its constants, by name. The
    // getter answers a bool and is asked once for each constant; the check
    // holds while it answers true for any. Both or neither, with holds_when
    // "true".
    std::string argEnum;
    std::vector<std::string> args;
    // Why the pose is held, for the log.
    std::string reason;
    // Held because another player could be fought; taken out at load when
    // [game] anticheat = [] (uht::profile::LiftPvpGates).
    bool pvp = false;
    // A [[gate]] that holds the pose for cutscenes alone, so it stands aside while
    // CutsceneTracking is on (uht::profile::CutsceneLifted).
    bool cutscene = false;
    // A cutscene gate that holds for conversations, which never hold first person.
    bool conversation = false;
};

// The player: a component on the player root, found in the scene by type. Its
// GameObject's transform is the root that carries the camera, the arms, the weapon
// and the shot's start point.
struct Player {
    std::string component;
    // The player's GameObject by a getter chain (singleton, method, then), for a
    // game whose scene holds the component on more than the player (Resident Evil
    // 4 keeps chainsaw.PlayerCameraPositionSetting on villagers as well). The
    // component taken is the one on that GameObject. Without it, the first found.
    std::optional<GateCheck> object;
};

// Aiming down sights, read off the player component.
struct Ads {
    // A bool field on the player component, true while the sights are up;
    // empty when `check` says it instead.
    std::string aiming;
    // A getter chain on a managed singleton answering true while the sights are
    // up (singleton, method, then), as a [[gate]] names one: Resident Evil 4's
    // is on the player context, not on a component. Set when `aiming` is empty.
    std::optional<GateCheck> check;
    // How far forward of the game's eye a lean in may take it while the sights are
    // up, in metres. Measured in the game. 0 leaves it to PositionLimitZ.
    float forwardStopMetres = 0.f;
};

// The lean is clamped with the collision filter of this component on the player root.
struct Collision {
    std::string filterComponent;
};

// The equipped gun's fire line. The equipped weapon is answered by `from`,
// getters taking nothing called in turn from the [player] component, or by
// `weapon`, a getter chain from a singleton as a [[gate]] names one; one of
// the two. While the weapon is a `gun`, the line is read with one of two
// methods of it: `matrix`, a getter answering the via.mat4 the shot is made
// with, its row 3 the start in metres and its row 2 the way the shot goes; or
// `transform`, a method taking an enum and writing the via.vec3 start and the
// via.Quaternion turn the shot is made with through its other two parameters
// (Resident Evil 4's chainsaw.Gun.getShellGenerateTransform, which the shell
// generator asks for where to put the shell), asked with the enum constant
// `transformArg`, the way the shot goes being the turned +Z. Either way
// times `forward` (+1 or -1). `cameraShot`, with `matrix`, is the constant of
// the enum the gun's other `matrix` method takes for a shot along the game's
// camera, which is moved onto the view's own line in first person.
struct Fire {
    std::vector<std::string> from;
    std::optional<GateCheck> weapon;
    std::string gun;
    std::string matrix;
    std::string transform;
    std::string transformArg;
    std::string cameraShot;
    float forward = 1.f;
};

// The reticle: the GUI whose node named `node` sits at the canvas centre. With
// no node, the GUI's view, which rests at the canvas origin, is moved by how far
// the aim lands from the centre.
struct Reticle {
    // The GUI's GameObject name; empty when `component` names it instead.
    std::string gui;
    // A component found in the scene by short type name, and its field holding
    // the via.gui.GUI it draws with (Resident Evil 4's chainsaw.ReticleGuiBehavior
    // keeps it in _GUI): for a game whose GUI GameObject names are not known.
    std::string component;
    std::string guiField;
    std::string node;
    // Reticle panels named as "Type.field": a component found in the scene by
    // type name and its field holding a via.gui panel the game draws a reticle
    // in, moved by how far the clean aim lands from the centre. For a game whose
    // GUI behaviours keep their reticles in panel fields of their own.
    std::vector<std::string> panels;
    // GUIs drawn beside the reticle, by GameObject name (Resident Evil 3's ammo
    // count, GUI_RemainingBullet), each view moved by how far the clean aim
    // lands from the centre, so they stay where they sit against the reticle.
    std::vector<std::string> beside;
    // Collision layers a shot stops on, by name, for the aim trace that places it
    // at depth.
    std::vector<std::string> blockLayers;
    // The filters the aim is cast with, each as a collider on `layer` with the
    // query MaskBits `mask`, the nearest blocking contact of any of them taken.
    // None: one cast with the query's own filter. A game whose own filter meets
    // nothing names the filters that meet its colliders, found by a sweep
    // (Resident Evil 2, re2.toml). A contact on a block layer stops the aim here
    // whatever its own MaskBits, since the filter already chose what it meets.
    struct CastFilter {
        std::string layer;
        std::uint32_t mask = 0;
    };
    std::vector<CastFilter> castFilters;
    // The game draws its picture through RE Engine's lens distortion
    // (via.render.LDRLensDistortion) and its GUI not, so the reticle goes where
    // the lens shows the aim (Resident Evil 4's Lens Distortion option).
    bool lensDistortion = false;
    // [reticle.fire]: where the equipped gun fires from and along (fire_line.h).
    // Nothing when the section is absent: the aim is cast from the game's camera.
    std::optional<Fire> fire;
};

// World markers: the GUI whose node named `node` parents every marker, or with
// no node, the GUI's view; `through`, the methods the game's HUD projects each
// marker's world point with, as Type.method, handed the point as the drawn view
// sees it; or `drawn_view_for`, the types (and the types inside them) whose
// methods read the camera's view matrix to place markers themselves, handed the
// drawn view's (pinned.h). At least one of the three. `drawnViewGetter`, with
// `drawn_view_for` and `camera`, is a Type.method of the camera's type that
// answers the view-projection matrix those types project by, hooked in place
// of via.Camera's view matrix. `camera`, with `through` or `drawnViewGetter`,
// is the getter chain answering the object whose via.mat4 field
// `cameraMatrix` is the world matrix of the camera the HUD projects from,
// where that is not the camera the view is drawn from.
struct Markers {
    std::string gui;
    std::string node;
    std::vector<std::string> through;
    std::vector<std::string> drawnViewFor;
    std::string drawnViewGetter;
    std::optional<GateCheck> camera;
    std::string cameraMatrix;
};

// The arm holding a carried light, turned with the beam while the sights are
// down: its joints from the shoulder to the hand, each the child of the one
// before, sharing the beam's world turn evenly, after the application entry
// `after`.
struct Arm {
    std::vector<std::string> joints;
    std::string after;
    // [light.arm.held]: a check read as a [[gate]] check is (singleton, then a
    // method with then and holds_when, or a field), holding while the light is
    // in the hand. The arm turns only while it holds, so a hand the game has
    // emptied keeps the animation's pose though the beam's object is still
    // there. A null part way along `then` reads as not in the hand, whatever
    // holds_when says. Without it the arm turns while the beam does and the
    // sights are down.
    std::optional<GateCheck> held;
};

// A carried light: a component found in the scene by short type name, and its field
// holding the GameObject that emits the beam, or the light component itself. When
// the beam sits further away, `then` names the fields read in turn from the object
// `field` holds, the last holding the beam; a step "@Type" takes the component of
// that type from the GameObject the step before holds. The beam takes the head's turn times
// the player's LightMultiplier, so it leads the eyes; `multiplier` is this game's
// default for it. `also` names what turns with the beam, each the fields read in
// turn from the component (Resident Evil 2's light shaft, a sibling of the beam
// under the flashlight). `arm` is the arm holding the light.
struct Light {
    std::string component;
    std::string field;
    std::vector<std::string> then;
    std::vector<std::vector<std::string>> also;
    std::optional<double> multiplier;
    std::optional<Arm> arm;
};

// The character's own head, turned with the player's head.
struct Head {
    std::string neck;
    std::string head;
    // The application entry after which the skeleton is turned: after the animation,
    // and after the camera is placed from the head, so the view is not turned twice.
    std::string after;
    // A GameObject under the player root drawn in first person in place of the
    // player's own body, with a skeleton of its own; turned after `shadowAfter`
    // while it draws. A child's name, or a path of names through children
    // separated by '/' ("ShadowBody/ShadowHead").
    std::string shadowChild;
    std::string shadowAfter;
    // Meshes with skeletons of their own that copy the player's joints and
    // draw the body and head, turned with the player's neck and head:
    // `copiesUnderRoot`, every skeleton under the player root with both joints
    // (Resident Evil 3's Body, Face and Hair under pl2000), and the ones
    // `copiesFields` reach from `copiesComponent`, a component on the player's
    // GameObject by full or short type name, as [first_person] hide_fields
    // reads them (Resident Evil 2's costume changer keeps Leon's face and hair
    // away from the player root).
    bool copiesUnderRoot = false;
    std::string copiesComponent;
    std::vector<std::vector<std::string>> copiesFields;
};

// First person played as a first-person shooter: the mouse turns the view with
// no easing, the game's camera is put at the eye looking where the view looks,
// so it aims, moves and shoots from there, and the body is turned to face the
// view while it stands; [first_person] turn_body draws it facing the view
// while it moves. All of it through the game's own player camera controller,
// named here.
struct FirstPersonControls {
    // The getter chain (singleton, method, then) answering the camera
    // controller the game is drawing from this frame.
    GateCheck controller;
    // The player camera controller's types: the controls act only while the
    // chain answers one of these, so the game keeps its cut scene, gimmick and
    // action cameras.
    std::vector<std::string> controllers;
    // The controller's own System.Single fields holding the angles its camera
    // is turned to, and its via.vec3 and via.Quaternion fields holding the
    // camera it placed this frame, each put at the eye looking along the view.
    // The first rotation is the one its angles are learnt against.
    std::string yaw;
    std::string pitch;
    std::vector<std::string> positions;
    std::vector<std::string> rotations;
    // A System.Boolean field of the controller, false while the game has taken
    // its camera from the player (a door, a pickup): the view is the game's
    // then. Empty where the controller has none.
    std::string controllable;
    // The main camera controller, which the game draws from and blends and
    // shakes the busy controller's camera in: a field of the singleton the
    // controller chain starts at, or else of the controller. Its via.vec3 and
    // via.Quaternion fields are put at the eye too. Empty for none.
    std::string main;
    std::vector<std::string> mainPositions;
    std::vector<std::string> mainRotations;
    // A bool getter of the main camera controller, true while it blends from
    // one camera to another: the view is the game's then. Empty for none.
    std::string switching;
    // A component on the player's GameObject and its bool getter, true while
    // something else holds the body (grabbed by an enemy): the body is not
    // turned then, here or by [first_person] turn_body. Both or neither.
    std::string heldComponent;
    std::string heldMethod;
};

// A first-person view for a game drawn from behind the character, on the
// shared [first_person] keys (body is the [player] root here, so it is not
// read). The eye is the joint `bone` of the player's skeleton, moved by
// eyeOffsetM [right, up, ahead] along the camera's level heading.
struct FirstPerson {
    std::string bone;
    std::array<double, 3> eyeOffsetM{0, 0.1, 0.1};
    // The view's FOV from the eye, on the axis via.Camera get_FOV reads; 0
    // keeps the game's.
    double fov = 0;
    double nearClipM = 0.05;
    bool startOn = true;
    // GameObjects under the player root whose meshes are not drawn from the
    // eye (the head, the hair); their shadows still are. A name ending in *
    // matches every name it starts (Monster Hunter Rise names a helm by the
    // armour worn: m_helm603).
    std::vector<std::string> hide;
    // Head meshes the player's own component keeps in fields, for a game that
    // does not keep them under the player root (Resident Evil 2's costume
    // changer holds Leon's face and hair). `hideComponent` is a component on
    // the player's GameObject, by full or short type name; each of
    // `hideFields` is the fields read in turn from it (a step "@Type" as in
    // [light] then), the last holding a via.render.Mesh or a GameObject with
    // one. Both or neither.
    std::string hideComponent;
    std::vector<std::vector<std::string>> hideFields;
    // The skeleton's top joint, turned about the vertical after `turnBodyAfter`
    // so the body is drawn facing where the view looks, for a game whose
    // character does not keep facing the view as it walks; put back after the
    // frame is drawn. Only the drawing turns, the whole skeleton with it: the
    // transform's facing, the way the character moves and the animation it
    // plays stay the game's. A stage between the two that reads the joints
    // sees them turned. Both or neither. With [first_person.controls] the
    // body is turned only while they find the player's own camera in use.
    std::string turnBody;
    std::string turnBodyAfter;
    // [[first_person.turn_body_unless]]: checks as a [[gate]] reads them, each
    // true while the game owns the body (a grab, a ladder, a vault, a mount)
    // or something reads the skeleton where the game put it (the sights, for
    // a shot's line read off the gun). While one holds or cannot be read the
    // body is left as the game has it, from that frame: turn_body stops and
    // the controls do not turn it either. Once none holds, turn_body comes
    // back on over a fifth of a second. `reason` says which for the log. A
    // name the game does not have turns both off, and the log says so.
    std::vector<GateCheck> turnBodyUnless;
    // [first_person.controls]: first person played as a first-person shooter
    // (fps_controls.h). Nothing when the section is absent: the view then
    // looks where the game's own camera looks.
    std::optional<FirstPersonControls> controls;
};

// [stereo]: what the game itself has to do otherwise while both eyes are drawn.
struct Stereo {
    // "Type.member", which says whether the game's ray tracing is on, and the type's method that goes by it (ray_tracing.h).
    std::string rayTracing;
    std::string rayTracingUpdate;
};

struct Profile {
    // Where the profile came from: a file path, or "engine defaults".
    std::string source;
    std::string name;
    // [game] exe then also_exe; product and files tell games with one exe name
    // apart, as uht::profile::Find reads them.
    std::vector<std::string> exes;
    std::string product;
    std::vector<std::string> files;
    // [game] anticheat and [game.no_anticheat]: nothing when the key is absent.
    uht::profile::AntiCheat anticheat;
    std::vector<GateCheck> gate;
    std::optional<Player> player;
    std::optional<Ads> ads;
    std::optional<Collision> collision;
    std::optional<Reticle> reticle;
    std::optional<Markers> markers;
    std::optional<Light> light;
    std::optional<Head> head;
    std::optional<FirstPerson> firstPerson;
    std::optional<Stereo> stereo;
};

// Parses profile text. Throws std::runtime_error naming `source` and the bad key on
// anything it does not understand: a key it does not know is a typo, not an option.
Profile Parse(const std::string& text, const std::string& source);

// The profile uht::profile::Find picks in `dir` for `exeName`, or the engine
// defaults (no game data) when none names it. Throws on a file that does not
// parse, and when two name it.
Profile Load(const std::wstring& dir, const std::wstring& exeName,
             const std::function<uht::profile::ExeFacts()>& exe = uht::profile::RunningExe);

}  // namespace uht::re::profile
