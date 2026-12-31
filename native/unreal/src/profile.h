// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <cmath>
#include <cstdint>
#include <map>
#include <numbers>
#include <optional>
#include <string>
#include <vector>

#include <cameraunlock/camera/head_bones.h>

#include "profile_shared.h"
#include "ue_path.h"
#include "vr/glass_profile.h"

// A game's profile for the Unreal backend: the shared sections (native/common
// profile.h) with paths read through reflection, plus what only Unreal has.
// Everything the engine itself says (where the view is, the cursor, pause, the
// view target) is found without one; a profile only adds the game's own state
// that should hold the head pose off, by reflected name.
namespace uht::profile {

namespace head_bones = ::cameraunlock::camera::head_bones;

using Gate = BasicGate<ue::Path>;
using Follow = BasicFollow<ue::Path>;
using Ads = BasicAds<ue::Path>;
using Zoom = BasicZoom<ue::Path>;

// The game's own crosshair. On UE4 and UE5 either every live object of class
// `holder` keeps a crosshair widget in its object property `property`, or
// every live widget of a class in `widgets` is one. On UE3 the crosshair is
// drawn by the game's script from screen positions it keeps in Vector2D
// properties (`positions`), each a direction off the clean view; for the
// length of the event `draw` they are moved to where that direction lands in
// the drawn view. Or (UE4 and UE5) the game asks its controller where the
// crosshair goes on screen (`screenPosition`), and the HUD's asks are answered
// with where the shot lands in the drawn view.
struct Reticle : ReticleShared {
    // UE4 and UE5, with `widget`: the path to a number, how far down the
    // screen the game draws its crosshair and shoots through, as a share of the
    // height, for a game whose crosshair is not in the middle (Hogwarts
    // Legacy's ReticuleVerticalScreenPosition, 0.417).
    std::optional<ue::Path> height;
    // UE3: the event the crosshair is drawn in, "controller.myHUD.PostRender()":
    // the object it runs on and the function's name, as ProcessEvent sees it.
    std::optional<ue::Path> draw;
    // UE3: Vector2D properties of an object, in pixels of `screen` with y
    // down, spanning the drawn view across and down. A float property named
    // for its X (the HUD's CenterX) stands for itself and the float named for
    // its Y declared right after it (CenterY).
    std::vector<ue::Path> positions;
    // UE3: or float pairs, X then Y, that the game halves to find the middle
    // it draws its crosshair at (a canvas's ClipX and ClipY, which native HUD
    // code centres a tile on), in pixels with y down. For the length of the
    // event `draw` each is set to twice where the crosshair goes, and they
    // are their own screen. Whatever else the draw centres on them moves too.
    std::vector<ue::Path> halves;
    std::array<double, 2> screen{0, 0};
    // UE3: or the width and height read at each draw, for a game whose
    // positions are in the pixels of the canvas it draws on: the HUD's
    // ["controller.myHUD.SizeX", "controller.myHUD.SizeY"].
    std::vector<ue::Path> screenPaths;
    // UE3: or a Vector2D the game's native HUD code draws its crosshair at
    // once each view is drawn, outside any event, and eases each tick toward
    // the Vector2D `easedToward` (Dishonored's m_CrosshairCurPos and
    // m_CrosshairTargetPos). While the game's target is the middle of the
    // screen, the crosshair down the clean aim, `eased` is set right after
    // each view is drawn to where the aim lands in the drawn view, and the
    // game's tick eases it back from there; a target anywhere else is a point
    // the game projected onto the drawn view itself, and is left to it. Both
    // are in units of which `screenPaths` (two paths) is the screen's size,
    // with the screen's left and top edges `screenInset` (two paths) before
    // their 0, for a HUD movie fitted inside a wider screen.
    std::optional<ue::Path> eased, easedToward;
    std::vector<ue::Path> screenInset;
    // UE3: or a Scaleform clip moved through its movie's script
    // SetVariableNumber(Path, F) on "<clip>._x" and "._y" once each view is
    // drawn, and read back through GetVariableNumber(Path) where it rests:
    // `gfxMovie` the movie object, `gfxClip` a string property (or a static
    // array of them, indexed by the number at `gfxClipIndex`) holding the
    // clip's ActionScript path, `gfxScale` two paths, the stage's units per
    // pixel of the game window across and down (Mass Effect 2's reticle).
    std::optional<ue::Path> gfxMovie, gfxClip, gfxClipIndex;
    std::vector<ue::Path> gfxScale;
    // UE3, with gfx_movie or script: clips on the root of the crosshair's
    // movie, by name, that the game draws on the crosshair (Mass Effect 2's
    // hitMarker and headMarker). Each is moved by the crosshair's offset, in
    // stage units, from where the game last put it, read back through the
    // movie's GetVariableNumber each drawn frame. Only root clips are taken: the
    // offset is in the root's units, and a clip deeper down may be scaled.
    std::vector<std::string> with;
    // UE3, with gfx_movie or script: an array of the objects that place the
    // game's markers on things in the world on the crosshair's stage, projected
    // through the clean view. `markers` is a path to the array, from a root or,
    // with script, from "player", the crosshair's movie player. Of each object,
    // `markerFields` names the string property holding its clip's ActionScript
    // path, the Vector2D where the game projected the marker on the stage, and
    // the actor it marks (null for none). Each drawn frame a clip is moved from
    // where the game last put it by where its point lands in the drawn view less
    // where it landed in the clean one, the point taken at the depth of the
    // actor's Location (Mass Effect 2's and 3's m_aReticles).
    std::optional<ue::Path> markers;
    std::array<std::string, 3> markerFields;
    // UE3 32-bit: or the end of the name of an ActionScript method the game
    // calls each frame to place its crosshair ("TargetCursor.Show"), and
    // which two of its numeric arguments are the place, in fractions of the
    // screen from its centre, x right and y down. Every call of it is moved
    // onto the drawn view (Arkham City's gadget reticle and lock-on cursors).
    std::string invoke;
    std::array<unsigned, 2> invokeXy{0, 0};
    // UE3 64-bit: or the one native function whose code names the string
    // `native` (ASCII or UTF-16), called with the object that keeps the
    // crosshair's place as `this`: the Vector or Vector2D at the property
    // chain `nativePosition` of that object, in pixels of `screen`, is put on
    // the drawn view for the length of each call (Mass Effect 1's reticule
    // handler, whose native hands m_Reticule.m_vPosition to its Flash).
    std::string native;
    std::vector<std::string> nativePosition;
    // UE3 64-bit, with native: the game's markers on things in the world
    // that the same native hands on, each a property chain of that object
    // like nativePosition, through at most one array of structs (the rest of
    // the chain is in each element), ending in a Vector or Vector2D in pixels
    // of `screen`, projected through the clean view. Each is put where the
    // drawn view shows the same direction for the length of each call (Mass
    // Effect 1's m_SelectionIndicator and m_aLOSIndicators). With native the
    // whole of `screen` is taken as shown centred, its height filling the view
    // when the view is wider and its width when it is narrower: read from Mass
    // Effect 1's code, the one game with native so far.
    std::vector<std::vector<std::string>> nativeMarkers;
    // UE3: or the game's script aims along the ray its HUD gets from
    // Canvas.DeProject and draws its crosshair with Canvas.DrawMaterialTile
    // (Dungeon Defenders' targeting cursor). With `canvas`, the canvas's
    // DeProject is handed the clean view, so the script's aim and the world
    // point it marks (`point`, a Vector property of the object drawing) lie on
    // the clean aim. Each DrawMaterialTile the script function `drawnIn`
    // ("Class.Function") makes with its tile centred on the canvas is moved
    // to where that point lands in the drawn view; one the script already put
    // there through Canvas.Project is left alone. A build where any of it is
    // not found refuses to start.
    bool canvas = false;
    std::string drawnInClass, drawnInFunction;
    std::string point;
    // UE3: the flags of the line traced down the aim while the view leans; the
    // default takes actors in (0x20BF, as script Trace builds it).
    std::optional<std::uint32_t> traceFlags;
    std::string holder;
    std::string property;
    std::vector<std::string> widgets;
    // Object name patterns, for a crosshair that is a plain Image or panel
    // known only by its name in the widget tree; with no `widget` the class
    // must still be a UMG Widget (a texture can share the name).
    std::vector<std::string> names;
    // A class pattern one of the widget's outers must match: the HUD that
    // holds it.
    std::string within;
    // UE4 and UE5: which of `names` are canvas panels that lay a picture with black edges over the whole screen. Black is
    // laid beside them, so that no scene shows there when they are moved (screen_cover.h).
    std::vector<std::string> covers;
    // UE3: the widget classes are GFxObjects moved through their script
    // SetPosition and GetPosition called through ProcessEvent, flat (the
    // ancestors' scales and the stage read through GetObject, GetFloat and the
    // movie player's GetVariableNumber), for a build whose native Scaleform
    // functions are not found by their code shape (Aliens: Colonial Marines).
    bool script = false;
    // UE3, with script, in place of widget: the path to the one GFxObject
    // that is the crosshair, read again each drawn frame, for a game whose
    // crosshair is a plain GFxObject that a class cannot pick out from the
    // rest of the HUD (Thief's mCrosshairMC).
    std::optional<ue::Path> object;
    // UE3, with script: the HUD's movie is drawn into a texture that reaches
    // the screen through a lens of the game's own, measured in game: a point
    // (u, v) of the stage, as fractions of its half width and half height from
    // its centre, y down, shows at u * (x[0] + x[1] u^2 + x[2] v^2) across and
    // v * (y[0] + y[1] u^2 + y[2] v^2) down, in the same fractions of the
    // screen. The move is solved through its inverse. None: the stage is the
    // screen.
    std::optional<std::array<std::array<double, 3>, 2>> lens;
    // UE3, with script: the game shows the HUD movie's stage whole, in a box of
    // the stage's own shape centred on the screen, and the stage it reads back
    // is that box, not the screen (Thief). False: the stage is the screen.
    bool fitted = false;
    // UE4/5: "Class.Property", a Vector2D property of a controller class: where
    // the game puts its crosshair, as a fraction of the view across and down.
    // The class's virtual that hands it back (reading `override` too, when one
    // is named) is detoured; asks made from the code of class `askedBy` get
    // where the line through that point of the clean view lands in the drawn
    // view, and every other ask (the game's own aim) gets the game's answer.
    std::string screenClass;
    std::string screenProperty;
    std::string screenOverride;
    std::string askedBy;
    // UE4: class patterns of the GFxMoviePlayers (the ScaleformUI plugin's)
    // whose whole movie is the crosshair, drawn in a small viewport of its
    // own at the middle of the screen; the viewport is moved through the
    // player's SetViewport to where the aim lands in the drawn view.
    std::vector<std::string> movies;
    // UE4: a class pattern for the HUD that draws the crosshair on its
    // canvas as a small texture at the middle (HUD.DrawTexture or
    // DrawTextureSimple from its Blueprint). Each such draw a HUD of the class
    // makes is moved to where the aim lands in the drawn view.
    std::string hud;
    // UE4 (the GTA Trilogy Definitive Edition): the names of the
    // textures the game's RenderWare 2D sprites draw its crosshairs with, as
    // T_hud_siteM16_BC. Every quad the game draws with one of them is moved
    // to where the aim lands in the drawn view.
    std::vector<std::string> im2dTextures;
    // The textures of dots it draws the same way over the world, as Vice City's
    // laser sight. The game places them by the drawn view, so they stay where
    // they are, but in VR they would be on the HUD's panel and are not drawn.
    std::vector<std::string> im2dDots;
};

// A sphere swept from the game's eye along the lean stops the eye short of
// what it hits; a stock project's near clip plane is 10 cm.
struct Collision : CollisionShared {
    // ETraceTypeQuery: 0 is TraceTypeQuery1, the Visibility channel in a stock
    // project, which a pawn's capsule ignores.
    int channel = 0;
    // Trace against the meshes' own triangles, not their simple collision,
    // where a game's simple hulls stand well off the walls.
    bool complex = false;
    // UE3: the flags the line check is made with, in place of TRACE_World
    // (0x2086); 0x20BF takes actors in too.
    std::optional<std::uint32_t> traceFlags;
    // UE3: the filter word of a line check that takes a Params block
    // (BioShock Infinite's), which has no default.
    std::optional<std::uint32_t> traceFilter;
    // [collision] line_function (UE4 and UE5): the lean's line, and the aim's,
    // through a reflected line check of the game's own in place of the
    // engine's traces, for a world whose meshes have no UE collision. GTA
    // Trilogy Definitive Edition: its levels collide only in the original
    // game's code, which Gameterface:CheckWorldLine checks.
    struct GameLine {
        std::string function;  // its path, "/Script/Package.Class:Function"
        ue::Path on;           // what it is called on, read each frame
        // From line_params: its start and end, and the out vectors of the hit
        // point and the hit surface's normal.
        std::string start, end, hit, normal;
        std::vector<std::string> setTrue;  // line_true: bool parameters passed true
    };
    std::optional<GameLine> line;
};

// [head]: the character's own neck and head bones turn with the tracked head
// (head_bones.h). `neck` empty is the head bone's parent. With `camera` false
// the view stays the game's and only the character's head turns, for a game
// whose camera is not the character's eyes (a top-down shooter).
struct Head {
    ue::Path mesh;
    // Components attached to a bone of `mesh` (hair, glasses). The engine places
    // them as the animation ends, so where the head is turned later, from the
    // view (skeleton::Animator::PoseFromView), they are placed again after it.
    std::vector<ue::Path> pieces;
    std::string bone = "head";
    std::string neck;
    // In first person the body leans with the lean drawn at the eye, bent from
    // this bone up to the neck (lean_body.h), so the head stays round the eye;
    // empty leaves the body where the animation put it.
    std::string leanFrom;
    double neckShare = head_bones::kNeckShare;
    double multiplier = 1.0;
    bool camera = true;
    // A server RPC the game already has, called with the head's turn so the
    // server relays it to the other players: "pawn.Server_UpdateLook(NewLook)"
    // passes the turn as the Rotator parameter NewLook. At most `onlineHz`
    // calls a second.
    std::optional<ue::Path> online;
    double onlineHz = 20;
    // A Rotator the game's own camera adds to the view, such as a free-look
    // rotation the online RPC sets: "pawn.FreeLookCache". Its Pitch, Yaw and
    // Roll are taken off the view the game hands over before the pose goes
    // on, so the turn the game makes from it is not made twice.
    std::optional<ue::Path> viewCarries;
    // UE3: the head is a bone with nothing hung from it, turned through the
    // skel control the mesh's own anim tree has on `bone`.
    bool skelControl = false;
};

// [first_person]: a view from the character's eyes for a game that has none.
// The eye sits on `bone` of the skeletal mesh at `body`, offset in the frame of
// the controller's yaw, and faces the ControlRotation; the head pose goes on top.
// The bone is hidden while the view is on.
struct FirstPerson {
    ue::Path body;
    std::string bone = "head";
    // From the bone to the eye, in metres: right, up, forward.
    std::array<double, 3> eyeOffsetM{0, 0.1, 0.1};
    // Vertical FOV in degrees; 0 keeps the game's.
    double fov = 0;
    double nearClipM = 0.05;
    bool startOn = true;
    // aim_by_camera_view (UE4 and UE5): the game aims along the view its camera
    // manager keeps (GetCameraCacheView) and not GetPlayerViewPoint's, so while
    // the view is at the eye, code that takes the manager off the player
    // controller is given the clean eye there too (Hogwarts Legacy's spells).
    // First person stays off where the getter is not found or not detoured,
    // since shots would go down the game camera's line.
    bool aimByCameraView = false;
    // The way the view at the eye faces: the controller's ControlRotation, or
    // the game's own camera's pitch and yaw, rolled level, for a game whose
    // controller is never turned (a racer whose chase camera follows the car).
    // Facing the camera, eyeOffsetM is laid on its pitch as well as its yaw.
    enum class Facing { Control, Camera } facing = Facing::Control;
    // turn_body_yaw (UE4 and UE5): the body is drawn facing the view's yaw
    // plus this many degrees, the yaw the game gives the actor when the
    // character faces along Unreal's yaw 0. With [[module]]
    // unreal.gta_trilogy.steering the pawn's actor is turned every frame, and
    // the game puts it back on the character's own heading every tick. With
    // no module the actor is left alone and the animated pose is turned about
    // the mesh's origin, for a game that walks the character the way its actor
    // faces (Hogwarts Legacy, run h7). Either way the legs play the game's
    // forward walk whichever way the character moves. Unset leaves the body to
    // the game.
    std::optional<double> turnBodyYaw;
    // turn_body_except, with turn_body_yaw and no module: bones left, with all
    // below them, where the animation put them. For a bone the game hangs its
    // own camera from: turned to the view it turns that camera, which turns
    // ControlRotation, which is the view, and the view spins (Jedi: Fallen
    // Order's camera_game).
    std::vector<std::string> turnBodyExcept;
    // follow_camera, with [[module]] unreal.gta_trilogy.steering, which needs
    // it: how the game's own on-foot camera follows the character, which is
    // what the module holds still. "trailing" keeps its place and is pulled
    // along behind him as on a string (Vice City): the module puts it back
    // behind him on the view's heading, and holds the game's pitch near level
    // so the view pitches by itself. "turning" keeps a heading and a pitch
    // and moves both as he walks (San Andreas): the module puts both back,
    // and steers his walk so the keys step him left, right and back with his
    // body facing the view.
    enum class FollowCamera { Trailing, Turning };
    std::optional<FollowCamera> followCamera;
    // Primitive components hidden from the player's own view while it is at
    // the eye, as paths ("pawn.Mesh"): a head that is a mesh of its
    // own, taking its bones from the body, so no bone of the body hides it
    // (Arkham City), or hair that is a component of its own (Hogwarts Legacy's
    // "pawn.Customization.<SkeletalMeshComponent@Hair>"). Hidden with its
    // shadow kept (bCastHiddenShadow); UE4 and UE5 hide it by SetHiddenInGame,
    // so it is gone from mirrors too, as the hidden head bone is.
    std::vector<ue::Path> hideComponents;
    // UE4: a leaf bone of the body that moves none of its skin, best the last
    // one: the engine drops a hidden bone from the pose, and A Way Out's
    // animation goes wrong for the bones after it. In ABZU (4.12) the head goes
    // to the place of the spare bone's parent, so the parent has to come before
    // the head and have skin on it, which a root bone may not: the neck was
    // drawn as a band across the view (body_copy_map.h). With it the
    // head is not hidden on the body, whose place in mirrors and in another
    // split-screen player's view keeps it; the player's own view gets a copy of
    // the body without it, and a shadow with it (body_copy.h). For a character that is one
    // mesh, with no head component for hide_components to name.
    std::string spareBone;
    // keep_off_walls (UE4 and UE5): the eye is swept from the pawn's own place by [collision], 3 times near_clip_m off (more with a wide GameFov), for a head
    // that goes into what the body is pressed against.
    bool keepOffWalls = false;
    // For a game that turns the character to where it moves (Arkham City),
    // so a step back would turn it round under the view: fields of the pawn
    // the game reads to face the body somewhere (its animation's face-at and
    // aim-at requests), written before every call of the pawn's event
    // `faceViewBefore` while the view is at the eye, so the game itself
    // faces the body along the view. When it ends, a field still holding
    // what was written gets back what it held when it began. UE3 only.
    struct FaceViewWrite {
        ue::Path path;  // from "pawn", to a bool, byte, int or float
        enum class Value { Number, AimX, AimY } value = Value::Number;
        double number = 0;  // Value::Number's
    };
    std::string faceViewBefore;
    std::vector<FaceViewWrite> faceView;
    // The body is left to the game while any of these reads truthy: a move
    // the game plays on it against something (a vault, a strike).
    std::vector<ue::Path> faceViewUnless;
    // Fields of the pawn the game reads to turn the body, held at a value
    // while the view is at the eye, so the body faces the view standing and
    // moving. Written once a frame; a value the game writes in between is
    // taken as its own, and its last such write is what the field gets back
    // when the view leaves the eye. UE4 and UE5 only.
    struct HoldWrite {
        ue::Path path;  // from "pawn", properties only, to a bool, integer or real
        double value = 0;
    };
    std::vector<HoldWrite> hold;
    // third_person_while: while one of these holds, the camera flies out to the
    // game's own and everything first person held is put back, as when it is
    // switched off; when none does, it flies back in, unless the player
    // switched first person off meanwhile. For a move the game plays on the
    // character in a close camera of its own (Jedi: Fallen Order's squeeze
    // through a narrow gap). "pawn.bSqueezing" holds while it reads truthy;
    // "<Class>.Property" is read from every live object of the class, and one
    // that ends on an object holds while that object is the pawn
    // (third_person_while.h). Comes before the gates, which cut. UE4 and UE5 only.
    std::vector<ue::Path> thirdPersonWhile;
    // third_person_until: the reasons of the [[gate]]s that end such a move
    // though the game leaves it set (the character died in it): it counts again
    // once the game has cleared it and set it afresh.
    std::vector<std::string> thirdPersonUntil;
    // [hotkeys] first_person: this game's own default for FirstPersonKey, given
    // only where the fleet's key (Scroll Lock) clashes with one of the game's; empty
    // follows Defaults.ini.
    std::string key;
};

// [weapon]: a held weapon the game draws as if through a FOV of its own
// (core camera/viewmodel_fov.h), so with the head turned it swings further from the middle
// of the screen than the aim does. On UE3 the game draws it through a
// projection that narrow (Colonial Marines' first-person arms and gun, at the
// controller's ForegroundFOV); The Outer Worlds' material scales it across the view's
// axis, from its FOV parameter. On UE3 each part, and on UE4 and UE5 the one
// part's bones, are turned about the drawn eye for the draw so the clean aim
// lands where the world's projection puts it.
struct Weapon {
    // The top-level parts: everything else of the weapon hangs from them. One
    // skeletal mesh on UE4 and UE5.
    std::vector<ue::Path> parts;
    // The weapon's horizontal FOV in degrees, read each frame: a path, or
    // (UE4 and UE5) the name of a scalar parameter of the part's first
    // material, a MaterialInstanceDynamic. Exactly one is set.
    std::optional<ue::Path> fov;
    std::string fovParameter;
    // UE4 and UE5, optional: the asset path of the MaterialParameterCollection
    // fovParameter is a scalar of, for a game that keeps the FOV there and not
    // on the weapon's material.
    std::string fovCollection;
    // UE3, optional: a number the game multiplies that FOV by.
    std::optional<ue::Path> fovScale;
    // UE3, optional: the picture shape (width over height) the FOV is
    // horizontal at, where the game keeps the weapon's height at every other
    // shape. 0 where the FOV is horizontal at any shape.
    double fovAspect = 0;
    // Whether the weapon's FOV narrows with the view's, in proportion to the
    // FOV drawn at longest (aiming down the sights).
    bool narrowsWithZoom = false;
    // UE4 and UE5, required there: the bone of the part the game hangs its
    // camera from; it and the bones above it keep the animation's place, so
    // the camera does not turn with the weapon.
    std::string viewBone;
    // UE4 and UE5, optional: only this bone and those under it turn, for a
    // mesh that is more than the arms (a whole body whose legs stay put).
    std::string turnBone;
};

// [weapon] view_fov_collection and view_fov_parameter (UE4 and UE5), in place of every other
// [weapon] key: the MaterialParameterCollection and its scalar that hold the horizontal FOV, in
// degrees, the held weapon's materials draw it at (weapon_view_fov.h).
struct WeaponViewFov {
    ue::Path collection;
    std::string parameter;
};

// [[eye_parameter]] (UE4 and UE5): a MaterialInstanceDynamic the game hands
// its camera's position in a vector parameter, such as a post-process that
// rebuilds the world from the eye. Each frame the drawn eye is written to
// `parameter` as (X, Y, Z, 1), so the material agrees with the view the head
// pose drew; a null `material` is a scene without it. Voices of the Void's
// tutorial draws a checkerboard with the eye leaned and the clean eye there.
struct EyeParameter {
    ue::Path material;
    std::string parameter;
};

// [[eye_anchor]] (UE4 and UE5): a scene component with no collision that the
// game places by its clean eye each tick and tests by whether it was drawn.
// Each frame it is moved by the lean (drawn eye minus clean eye), so it keeps
// its place in front of the eye the frame is drawn from; the game's own
// placement is kept as the base. One with collision is never moved. A null
// path is a scene without it, unless `presentWhile` reads truthy: then the
// scene has one that is not found yet (a class-rooted path is searched for over
// a few frames), and the lean is held off until it is.
struct EyeAnchor {
    ue::Path component;
    std::optional<ue::Path> presentWhile;
};

// [[hide_while_turned]] (UE4 and UE5): parts of the skeletal mesh at `mesh`
// hidden while the head pose turns the drawn view more than `beyondDeg` to the
// side of the clean one, and shown again once it does not: first-person arms
// modelled to be seen from straight ahead only, so a turned head looks into
// their open ends. `bones` are hidden with every bone under them; `attached`
// are patterns for the static mesh assets of the mesh's attached static mesh
// components, each hidden whole. `beyondDeg` is required.
struct HideWhileTurned {
    ue::Path mesh;
    std::vector<std::string> bones;
    std::vector<std::string> attached;
    double beyondDeg = 0;
};

// [hud_projection] (UE3, 64-bit): the camera whose native HUD code places
// world-pinned markers and prompts through a world-to-clip matrix it keeps
// (view_projection, built from the camera's view and its projection matrix),
// rebuilt with the head's pose each time the C++ method behind the camera's
// script function `update` has run, so they sit on their places in the drawn
// view. Thief: controller.PlayerCamera's mInvRotationInvTranslationPerspectiveMatrix,
// built by Update (thief-headtracking's notes, "World-anchored HUD").
struct HudProjection {
    ue::Path camera;
    std::string viewProjection, projection, update;
};

// [stereo]: 3D (UE4 and UE5).
struct Stereo {
    // How far off what sits on the screen itself is, in metres. Nearer comes out of the screen.
    double screenM = 1;
    // Why this game is not drawn in 3D; empty where it is.
    std::string off;
    // While all of these read truthy the game changes its picture in a way that only suits one view: both eyes get that
    // picture.
    std::vector<ue::Path> flatWhile;
    // The classes of the main menu's controller. Under any other, a level is flat in 3D and VR until play has begun in it.
    std::vector<std::string> flatUntilPlay;
    // Each eye is a frame of its own to the engine's renderer.
    bool eyeByEye = false;
    // Components that are not drawn while 3D or VR is on, with all that is attached to them.
    std::vector<ue::Path> without;
    // Console commands, "name number", given to the engine once, as both eyes are first drawn. They stay for the run,
    // since an older engine does not say what a setting was at, so none may be the player's own.
    std::vector<std::string> engineLimits;
    // The game's own LocalPlayer gives the second eye the projection of the first: both are asked of the engine's instead.
    bool engineLens = false;
    // The game draws its HUD only in a Draw into the viewport that its viewport client holds, so the client holds the eyes' as
    // one begins.
    bool clientViewport = false;
};

// [vr] (UE4 and UE5): the player inside the game with a VR headset on.
struct Vr : BasicGlass<ue::Path> {
    // How many of the game's metres, 100 of the engine's units each, the player's own metre makes.
    double scale = 1;
    // Entries of [reticle] widget and name: those that are the crosshair alone, which a mark in the world takes the
    // place of. The rest, as an interaction prompt, stay where the game has them. All are the crosshair without it.
    // With no [reticle], as the game puts its crosshair on the shot itself: the classes of its widgets.
    std::optional<std::vector<std::string>> crosshair;
    // The player's own hands and what they hold, where the game draws them small and near: SceneComponents that are made
    // `handsScale` times as large, and as far from the eye, for the eyes alone.
    std::vector<ue::Path> hands;
    double handsScale = 1;
    // The game's own code lays out its marks on the world before the frame is drawn, and picks nothing by where that
    // puts a point on the screen.
    bool marksBeforeDraw = false;
    // The game's native functions, by path, that a widget which moves itself lays out its mark on the world with: it is
    // painted there from the next frame on.
    std::vector<std::string> marksLate;
    // The game's native classes, by path, whose overrides of their parent's functions ask for the player's projection
    // themselves, before the frame is drawn, to lay out its marks on the world, and pick nothing by it.
    std::vector<std::string> marksBy;
    // The game picks what to draw by a view it works out for itself before the frame is drawn, and nothing else.
    bool cullsBeforeDraw = false;
    // The game has no crosshair, and picks what to use by its aim all the same: the mark shows it.
    bool aimMark = false;
    // How wide a ring goes round the mark that takes the crosshair's place, in degrees; 0 for none.
    double aimRingDeg = 0;
    float AimRing() const { return static_cast<float>(std::tan(aimRingDeg / 2 * std::numbers::pi / 180)); }
    // While all of these read truthy the game is played on the headset's flat screen, as something in it can only be right
    // for one view.
    std::vector<ue::Path> flatWhile;
    // What the game draws a scope of its own over the whole picture with, which is left out of the headset. UE4 and UE5: a material
    // in a post process component of the pawn's, by its name or its instance's parent's.
    std::string ownScope;
    // Why nobody can stand inside this game; empty where they can.
    std::string off;
};

// [held] (UE4 and UE5): what the player's character holds to read, which is turned up towards the eyes in a headset.
struct Held {
    ue::Path object;                  // the skinned mesh that is held or used now
    std::vector<std::string> meshes;  // the mesh assets, by name, that this is for; a door is used in the same way
    std::optional<ue::Path> action;   // `while`: what was held still is, though `object` reads nothing, while this reads an object
    ue::Path body;                    // the skinned mesh whose arms hold it
    std::vector<std::string> arms;    // the bones that are turned with it, with all below them
    double share = 0;                 // of how far down the game's camera is tilted
};

// [aim_point] (UE4 and UE5): the game's function that says where a weapon aims, asked for the crosshair without the trace
// that it makes for the shot.
struct AimPoint {
    std::string function;  // by path, of a component of the weapon; its ReturnValue is the point
    std::string traced;    // its bool parameter that has it trace
};

struct Profile : Shared<ue::Path> {
    std::optional<AimPoint> aimPoint;
    std::optional<Held> held;
    bool cursorGate = true;
    std::vector<ue::Path> cursorUnless;  // the cursor gate stands aside while all of these read truthy
    bool pausedGate = true;
    bool viewTargetGate = true;
    // [player] actor (UE4 and UE5): the actor that is the player in a game
    // whose controller possesses no pawn, read where PlayerController.Pawn is
    // null. The pawn root then reads it, and the engine's no-pawn gate holds
    // only while it does not read. GTA Trilogy Definitive Edition: the player
    // is a GTAPlayerActor, an Actor the original game's code moves.
    std::optional<ue::Path> playerActor;
    // [view] fov_aspect (UE3): the picture shape, width over height, the game's
    // horizontal FOV is meant for. A wider picture keeps the height the view has
    // at this shape and shows more at the sides, where the game would crop the
    // top and bottom (ue3_wide_view.h). 0 to leave the game's own view.
    double viewFovAspect = 0;
    std::optional<Reticle> reticle;
    // [ads] forward_stop_m: the eye relief measured for this game. With the
    // sights up a lean in takes the eye no further forward than this, so it
    // never passes the rear sight; 0 for none.
    double adsForwardStopM = 0;
    Collision collision;
    std::optional<Head> head;
    std::optional<HudProjection> hudProjection;
    std::optional<Weapon> weapon;
    std::optional<WeaponViewFov> weaponViewFov;
    Stereo stereo;
    Vr vr;
    std::optional<FirstPerson> firstPerson;
    std::vector<EyeParameter> eyeParameters;
    std::vector<EyeAnchor> eyeAnchors;
    std::vector<HideWhileTurned> hideWhileTurned;
    // [[module]] names: code for one game that a profile's paths cannot reach,
    // switched on by name (kModules).
    std::vector<std::string> modules;
    // [absent]: what the game does not have, by feature name (kAbsent), for a
    // feature the profile has no section for. It is the reason the feature
    // line gives in place of "no profile names ...", which reads as work left.
    std::map<std::string, std::string> absent;
};

// The features [absent] may name, as the feature lines name them.
inline constexpr const char* kAbsent[] = {"crosshair", "ads", "light-follow", "head", "first-person"};

// Why `feature` is off: what [absent] says the game lacks, else `otherwise`.
inline std::string OffReason(const Profile& p, const char* feature, const char* otherwise) {
    const auto it = p.absent.find(feature);
    return it != p.absent.end() ? it->second : std::string(otherwise);
}

// The one an Unreal 3 game can have: the blur of a run, for both eyes in 3D (ue3_speed_blur.h).
inline constexpr const char* kSpeedBlur = "unreal.mirrors_edge.speed_blur";

// The modules a [[module]] may name. The others steer a game by its [first_person] view.
inline constexpr const char* kModules[] = {"unreal.the_ascent.steering", "unreal.weird_west.steering",
                                           "unreal.gta_trilogy.steering", "unreal.abzu.steering", kSpeedBlur};

// The profile for `exeName`: `dir`\<exe stem>.toml, else the one in `dir`
// whose [game] exe or also_exe names it, else the engine defaults. Throws on
// a file that does not parse or names a key, kind or root it does not know.
Profile Load(const std::wstring& dir, const std::wstring& exeName);

// Parses one profile's text; `source` names it in errors.
Profile Parse(const std::string& text, const std::string& source);

// Throws std::runtime_error when the profile asks for something only the UE3
// path reads: UE4 and UE5 have no WorldInfo and no trace flags, and name the
// crosshair's widget. ue3::CheckProfile is its UE3 counterpart.
void RefuseUe3Only(const Profile& p);

// The roots a gate path may start from, besides "<Class>". world_info is
// UE3's alone and view_target, world and game_instance are UE4's and UE5's;
// each engine refuses the others' at load.
inline constexpr const char* kRoots[] = {"controller", "pawn", "camera_manager", "view_target", "world",
                                         "game_instance", "game_mode", "game_state", "world_info"};

}  // namespace uht::profile
