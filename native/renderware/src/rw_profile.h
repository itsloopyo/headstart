// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "profile_shared.h"
#include "rw_find.h"

// A RenderWare game's profile: the shared sections ([game] engine =
// "renderware"), plus what the engine layer cannot know about one game.
//
// The engine layer finds the scene camera and poses it with no game data. A
// game's own state (its menus, cutscenes, scripted shots, crosshair, the
// copies it keeps of the camera matrix for culling) is read through [values],
// each placed by names its [[find]] shapes capture in the running game's code
// (rw_find.h), so no address in a profile belongs to one build. What a find
// does not turn up switches off the part of the profile that reads it.
//
// Paths name a value:
//   <value>                 truthy when it reads non-zero
//   <value>=A|B|7           truthy when it reads one of these, by [names.<value>] or as numbers
// Gates are while_true, while_false, while_equals, unless_equals, while_above, while_below.
namespace uht::rw::profile {

struct Path {
    std::string value;
    // Empty: the value's own truth. Otherwise the numbers it is compared with.
    std::vector<std::int64_t> oneOf;
    std::string text;
};

enum class Width { U8, I8, U16, I16, U32, I32, F32, Ptr, Matrix };

// Where a value is read: the captures in `at` added together, plus `index`
// (another value, read as an integer) times `stride`, then each hop reads a
// pointer there and adds the hop. A mask keeps only those bits of an integer
// read, for a flag packed into a bit field. Every name but `index` is a
// capture of the profile's [[find]] shapes.
struct ValueSpec {
    std::vector<std::string> at;
    std::string index;
    std::string stride;
    std::vector<std::string> hops;
    Width width = Width::U8;
    std::string mask;
};

// A matrix the game keeps of the scene camera and reads while it draws (to
// cull, to place coronas and markers): posed with the camera and put back
// with it. `toWorld` is camera-to-world like the frame; otherwise it is the
// world-to-camera inverse. Its axes may be ordered and signed as the game
// likes; only its being one or the other matters.
struct CameraCopy {
    std::string value;
    bool toWorld = true;
};

struct Reticle {
    uht::profile::ReticleShared shared;
    // The crosshair's place on screen, which the game draws it at: fractions
    // of the width and height from the top left, or, with hud_width and
    // hud_height, units of a HUD that many units across and down, stretched
    // over the whole screen from the top left.
    std::string x, y;
    double hudWidth = 0, hudHeight = 0;
    // [reticle] while: the crosshair is moved only while this reads true, for
    // a game that also puts x and y to another use (Bully places its mark on
    // a world point there for a lock-on, and draws that through the view).
    std::optional<Path> onlyWhile;
};

// [collision]: the game's own line test, which keeps a lean out of the walls
// and which the crosshair traces along the aim. `lineOfSight` is cdecl
// bool (const CVector& from, const CVector& to, CColPoint& out, CEntity*& hit,
// bool buildings, bool vehicles, bool peds, bool objects, bool dummies,
// bool seeThrough, bool cameraIgnore, bool shootThrough): CWorld::
// ProcessLineOfSight in III, Vice City and San Andreas (III's takes the first
// eleven, and the caller pops the twelfth). While it runs, `ignoreEntity`
// (CWorld::pIgnoreEntity) holds the entity it skips: `vehicle` while
// `inVehicle` holds, else `player`.
struct Collision {
    uht::profile::CollisionShared shared;
    std::string lineOfSight;
    std::string ignoreEntity, player, vehicle;
    std::optional<Path> inVehicle;
};

// [head]: values holding the RwFrame pointers of the player's head and, if
// the skeleton has one, neck. Or, for a skinned ped, `clump`: a value holding
// the player's RpClump, `hierarchy_of_clump`: the game's cdecl function that
// returns a skinned clump's RpHAnimHierarchy, and the head's and the neck's
// node IDs. The neck takes core head_bones::kNeckShare of the turn; what hangs
// below them is carried along.
struct Head {
    std::string head, neck;
    std::string clump, hierarchyOfClump;
    std::int32_t headBone = -1, neckBone = -1;
};

// [first_person]: the view moves from the game's camera to the player's eyes
// and back with a swoop (FirstPersonKey). The eye sits `eye_offset_m` (right,
// up, ahead, in metres, laid on the view's heading) from the player's head; the
// view turns as the game's camera does. `position` is an f32 value at the x of
// the player's position (x, y, z): the head is read as the game posed it for
// the last frame drawn, so it is carried by how far the player moved since.
// While the eye is drawn, the head and everything below it are drawn shrunk to
// the head's place. First person holds only while every `while` path reads
// true (the game's own camera, not a script's); while any `out_while` path
// reads true (the player in a vehicle) the view swoops out to the game's camera
// as if switched off, and back in after.
//
// The head is one of three kinds:
// - Packed, on the [camera] frame path (Bully): a packed RpHAnimHierarchy
//   (`hierarchy`, a ptr value) whose matrices the game poses in the world inside
//   the draw, in `hide_after`, a function the draw calls before it draws the
//   peds. `head` is an f32 value lying at the x of the head node's position in
//   those matrices, as the game reads it; the head is that node.
// - A frame, on the scene camera path (GTA III): `head_frame`, a ptr value
//   holding the head's RwFrame in the player's frame tree.
// - A skinned clump, on the scene camera path (Vice City, San Andreas, Manhunt):
//   `clump`, a ptr value holding the player's RpClump, `head_bone`, the head's
//   node ID, and either `hierarchy_of_clump`, the game's cdecl function
//   returning a skinned clump's RpHAnimHierarchy, or, for a game with no such
//   function (Manhunt), `hierarchy_of_frame`, RenderWare's
//   RpHAnimFrameGetHierarchy (cdecl, given an RwFrame), asked of each frame of
//   the clump's tree until one holds the hierarchy.
// On the scene camera path the head is hidden as the camera begins its update,
// after the game has posed the bones for the frame, and put back when it ends.
//
// On the scene camera path, `near_clip_m` is the near plane drawn at while the
// eye is drawn, set through `set_near_clip`, the game's
// RwCameraSetNearClipPlane (cdecl RwCamera* (RwCamera*, float)); the game's own
// goes back as the camera ends its update. Without it the game's near plane stays.
//
// `turn_body_while`: while every path reads true, the player's body is drawn
// turned to the view's heading about the head, so walking back or sideways
// does not show it turned round under the view. Only what is drawn turns; the
// game's own body keeps its heading. A packed head reads the body's heading
// from `heading`.
//
// The view's own look (packed head, on the [camera] frame path): `look_x` and
// `look_y` are i32 values holding how far the mouse moved since the game last
// read it, in counts (x right, y toward the player), as the game keeps them
// once a frame. While first person is on, the mouse turns the view itself by
// `look_degrees_per_count` (times `look_sensitivity`, an f32 value holding the
// game's own mouse sensitivity, when named), with no smoothing, and looks at
// most kLookPitchLimitDeg up or down from level; the game's camera seeds it as
// first person comes on, and again after the view was held for longer than
// kLookHeldMs. Once the view has turned by them, look_x and look_y are set to
// 0, so a read the game did not refresh (a lost mouse, a second draw before
// the next read) turns nothing. The camera frame holds the view's rotation, at
// the game's camera position, from before the game's readers of it on. While
// `look_invert` reads true, moving the mouse forward looks down. While any
// `look_still_while` path reads true (a menu over the game) the mouse turns
// nothing. While any `look_unless` path reads true (the player in a vehicle)
// the view turns as the game's camera does and the camera frame is the
// game's, and the look starts again from the game's camera after. For a game
// that steers the player by its camera's state rather than by the frame,
// `look_behind_object` is a ptr value holding the game's camera object,
// `look_behind_vtable` the capture of that object's vtable, and each
// `look_behind` capture the offset in it of two f32s (x, y) where it keeps the
// level direction from what it looks at back to its eye. Each draw the object
// is read again and, only when it is there and its vtable is that one, the
// view's direction is written at each offset, at the same time as the frame.
//
// The player's body turns to the view's heading while it stands still (packed
// head only): `face` is the game's cdecl void (ped*, int, float radians) that
// turns a ped at once when the int is 0, `player` a ptr value holding the ped,
// `heading` an f32 value holding its heading in radians (0 faces +y, turning
// toward -x). `face_unless` leaves the body to the game while any of its paths
// reads true (the player in a vehicle), and for a second after the game turned
// the body itself.
//
// `hold`: settings of the game's own that first person needs one way, each a
// u8 value at a fixed place and the number it is `set` to while the view is
// at the eye or flying in to it. What the value read before goes back once
// the view is held at or flying out to the game's camera (a gate, a car,
// first person switched off) or the scene camera is gone, unless the game has
// written it since. GTA III picks its on-foot camera and controls by one
// such byte.
//
// `walk`: for a game that turns the player to walk the way the keys push.
// `control` is the game's function that reads the keys into the heading the
// ped turns to (called with the ped as its first argument on the stack) and
// `velocity` the one, called with the ped in ecx after the ped's tasks, that
// turns the ped and lays the animation's movement along its matrix. Between
// the two, while the eye is where the view is going and `player` is that
// ped, `heading` and `heading_goal` (f32) are set to the view's heading and
// the movement (`shift_x` to the ped's right, `shift_y` ahead, f32) is turned
// from the keys' heading onto the body's, so he moves the way the keys push
// with his body to the view. `pushed` (f32) is above 0 while the keys are
// pushed; after, he slows down along the way they last pushed. A frame where
// a later task wrote another `heading_goal` is left to the game. With it the body is not drawn turned
// (`turn_body_while`): the game's own heading is the view's wherever `control`
// ran, and the game's wherever it did not (a climb, a car door).
enum class HeadKind { Packed, Frame, Skinned };
struct Walk {
    std::string control, velocity, player, heading, headingGoal, shiftX, shiftY, pushed;
};
struct HeldValue {
    std::string value;
    std::uint8_t set = 0;
};
struct FirstPerson {
    HeadKind kind = HeadKind::Packed;
    std::string hierarchy, head, hideAfter;
    std::string headFrame;
    std::string clump, hierarchyOfClump, hierarchyOfFrame;
    std::int32_t headBone = -1;
    std::string position;
    double eyeOffsetM[3] = {0, 0.1, 0.1};
    bool startOn = false;
    std::vector<Path> onlyWhile;
    std::vector<Path> outWhile;
    double nearClipM = 0;
    std::string setNearClip;
    std::vector<Path> turnBodyWhile;
    std::string face, player, heading;
    std::vector<Path> faceUnless;
    std::string lookX, lookY, lookSensitivity;
    double lookDegreesPerCount = 0;
    std::optional<Path> lookInvert;
    std::vector<Path> lookStillWhile;
    std::vector<Path> lookUnless;
    std::string lookBehindObject, lookBehindVtable;
    std::vector<std::string> lookBehind;
    std::vector<HeldValue> hold;
    std::optional<Walk> walk;
};

// How far up or down from level the view's own look may go.
inline constexpr double kLookPitchLimitDeg = 85.0;
// How long the view may be held (a gate, the eye not found) before the look
// starts again from the game's camera, which a cutscene or a load may have
// turned; a shorter hold keeps it.
inline constexpr double kLookHeldMs = 500.0;

// [frame_rate]: the game holds itself to a frame rate of its own choosing, and
// the backend raises it. `limit` is a u32 or i32 value holding the frames per second
// the game's own limiter waits for, a constant in its code: it is written
// there. `fps` is the rate wanted; 0 is the refresh of the display the game is
// on. With `wholeMs` the rate is lowered to the nearest one whose frame lasts a
// whole number of milliseconds, for a game whose clock drops the fraction of a
// millisecond each frame. The rate is never set below the game's own.
// `whileRaised` are other constants in the game's code (u8, u16 or u32 values)
// that hold only at its own rate, such as a sleep in the limiter that would
// overshoot a short frame: each is set to `set` while the rate is raised and
// put back after. One the shapes did not find is left as the game has it.
struct RaisedWrite {
    std::string value;
    std::uint32_t set = 0;
};
// `stepFloors` are the game's floors on its time step: a game that counts a
// frame shorter than the floor as the floor runs fast once its frames are that
// short, and frames jitter, so some are well before the rate's average does.
// Each names a u32 value that is the address operand of an instruction reading
// the floor (an f32 or an f64, `holds`). While the rate is raised the operand
// points at a copy the backend keeps instead, holding the game's floor times
// its own rate over the raised one: the same share of a frame as at the game's
// own rate. Every named floor must be found, or the rate is not raised.
enum class Holds { F32, F64 };
struct StepFloor {
    std::string value;
    Holds holds = Holds::F32;
};
constexpr std::size_t kMostStepFloors = 16;
// The rate is raised only while the player's FrameRateUnlock is on.
struct FrameRate {
    std::string limit;
    int fps = 0;
    bool wholeMs = false;
    std::vector<RaisedWrite> whileRaised;
    std::vector<StepFloor> stepFloors;
};

// [fxaa]: an FXAA pass the player can turn on (Fxaa, off by default). `before`
// is a function the game calls once a frame after its 3D scene is drawn and
// before its HUD: the pass runs on the render target bound as the game calls
// it, so the HUD is drawn sharp over the smoothed scene. `device` is a ptr
// value holding the game's IDirect3DDevice9.
struct Fxaa {
    std::string before, device;
};

// [video_modes]: for a game that asks for its video mode in a dialog before it
// starts RenderWare, windowed sizes added to that dialog's list
// (rw_video_modes.h). `count`, `info` and `set` are RwEngineGetNumVideoModes,
// RwEngineGetVideoModeInfo and RwEngineSetVideoMode. `width` and `height` are
// the i32 values the game keeps the screen's size in, which it sets itself
// only for a fullscreen mode; a windowed pick sets them to the window's size.
struct VideoModes {
    std::string count, info, set;
    std::vector<std::string> width, height;
};

// [widescreen]: a game whose 3D is drawn at a fixed shape kept so on a wider
// screen (rw_widescreen.h). `set_view_window` is RwCameraSetViewWindow;
// `engine` is the value holding RwEngineInstance, and `device` the value lying
// at its RwDevice. `frustum`, where the game culls against planes of its own,
// is the f32 value at the first of the four plane normals it keeps in camera
// space (x across the screen, y ahead, z up), `frustum_stride` bytes apart: 12
// when they are packed (the GTA games, the default), 16 when each is padded to
// four floats (Bully). `hud` is a function the game draws its HUD in, where
// some parts are drawn at a depth of their own (San Andreas's scope and weapon
// icon): what it draws is pulled in with the HUD whatever its depth. `hud_text`
// is a second such function, for a game that draws its messages apart from its
// HUD (Manhunt). While any of `black_sides_while` reads true (a scope's view,
// the pause menu), the screen past the middle 4:3 is drawn black. It is one
// path or a list.
//
// A game drawn from a [camera] frame of its own (Bully) has no scene camera
// update to widen in. There `camera` names the ptr value holding the RwCamera
// the game draws through, and its view window is widened each time the game
// sets it, inside RwCameraSetViewWindow. Such a game's camera raster need not
// be the screen's size (Bully keeps its at 640 by 480 whatever the screen), so
// `screen_width` and `screen_height` name the i32 values it keeps the screen's
// size in. Its frustum is widened each time `frustum_after` returns: the game's
// own working out of the planes, a thiscall taking no arguments. It must have
// both, or the widened sides are culled empty. Its 2D is
// drawn as the game draws it, so engine, device, hud and black_sides_while
// belong to the scene camera path only.
struct Widescreen {
    std::string setViewWindow, engine, device, frustum, hud, hudText;
    std::vector<Path> blackSidesWhile;
    std::string camera, screenWidth, screenHeight, frustumAfter;
    int frustumStride = 12;
};

// [entity_cull]: a game that picks the objects it draws against a frustum of
// its own, worked out from the clean camera before the pose goes on
// (rw_entity_cull.h). Every name is a [[find]] capture. `render` is the world
// render, `sphere_test` and `box_test` the tests of an object against the
// frustum's bounding sphere and against its planes. `set_angles`,
// `set_corners`, `set_planes` and `set_sphere` work a frustum out from its
// angles, its reach and the camera's matrix. `volume` and `sphere` are the
// game's own, `matrix` where the volume keeps its pointer to that matrix, and
// `far` the reach. The `entity_` names are offsets in an object: its bounding
// sphere, the plane it last failed against, its flags and the frame it was
// last drawn in.
struct EntityCull {
    std::string render, sphereTest, boxTest, setAngles, setCorners, setPlanes, setSphere;
    std::string volume, sphere, matrix, farDistance;
    std::string entitySphere, entityFirstPlane, entityFlags, entityLastDrawn;
};
// The room the backend gives a frustum of its own; Manhunt's takes 0x88 bytes.
inline constexpr std::size_t kCullVolumeRoom = 0x100;

// [glow]: a light's glow the game draws as a 2D sprite sized as a fraction of
// the screen (rw_glow.h). Every name is a [[find]] capture. `draw` draws one
// glow, called with the camera and the glow; `sprite` is the 2D sprite it
// calls, and `sprite_return` where that call returns to. `position` and
// `flags` are offsets in a glow, `distance` the global it leaves the glow's
// distance from the eye in, `depth_scale` and `depth_shift` the RwCamera's
// fields a 2D depth is worked out from. It draws through [widescreen] device.
struct Glow {
    std::string draw, sprite, spriteReturn, position, flags, distance, depthScale, depthShift;
};
// How much of an RwCamera a glow is drawn from: all of RenderWare 3.6's own.
inline constexpr std::size_t kGlowCameraRoom = 0x184;

// The [entity_cull] and [glow] keys, each with the capture it names.
std::vector<std::pair<const char*, std::string EntityCull::*>> EntityCullKeys();
std::vector<std::pair<const char*, std::string Glow::*>> GlowKeys();

struct Profile : uht::profile::Shared<Path> {
    double unitsPerMetre = 1.0;
    // [world] up = "y": the world has Y up, not Z.
    bool yUp = false;
    // The global the game keeps its scene camera in; when named, the scene
    // camera is the one it holds, waited for while it holds none.
    std::string cameraPointer;
    // A game that builds its view from an RwFrame of its own rather than from
    // a scene RwCamera's frame (Bully): the value holding that frame, the
    // function after whose return the frame holds the clean view for the
    // frame being drawn (the pose goes on then), and the function after whose
    // return the frame is drawn (the clean frame goes back then). Bully's
    // RenderWare packs its matrices into 0x34 bytes, axes as columns.
    std::string cameraFrame;
    std::string poseAfter, putBackAfter;
    // With [camera] frame: an f32 value holding the half-width of the drawn
    // camera's view window (the tangent of half the horizontal FOV, as
    // RwCamera.viewWindow.x keeps it), read for zoom compensation and for the
    // crosshair. Without it the frame path knows no FOV and leaves zoom
    // compensation off. `cameraViewWindowHeight` holds its half-height
    // (viewWindow.y), read for the crosshair only.
    std::string cameraViewWindow, cameraViewWindowHeight;
    // A function whose start comes after the game's update and before it culls
    // and draws: the pose goes on there, so culling, coronas and markers see
    // the posed view. Without it the pose goes on as the camera begins its
    // update, after the game has culled with the clean view.
    std::string poseAt;
    // [render] world_into_texture: the game may draw its world with the scene
    // camera on a texture in place of the screen (Manhunt's screen filter),
    // set after pose_at and taken off before the HUD. The pose, the widened
    // window and the crosshair put on at pose_at stay on through those draws.
    bool worldIntoTexture = false;
    std::vector<CameraCopy> copies;
    std::optional<Reticle> reticle;
    std::optional<Collision> collision;
    std::optional<Head> head;
    std::optional<FirstPerson> firstPerson;
    // [zoom] base_deg: the FOV the game draws play at, for a game with no FOV
    // setting to read; 0 leaves the reference to the FOV drawn at longest.
    double zoomBaseDeg = 0;
    std::optional<FrameRate> frameRate;
    std::optional<Fxaa> fxaa;
    std::optional<VideoModes> videoModes;
    std::optional<Widescreen> widescreen;
    std::optional<EntityCull> entityCull;
    std::optional<Glow> glow;
    std::map<std::string, std::map<std::string, std::int64_t>> names;
    std::vector<find::Shape> finds;
    std::map<std::string, ValueSpec> values;
    // [layout]: where the game's RenderWare keeps the fields the backend
    // writes and walks (rw_types.h Layout), each key a field and its value
    // the capture of the [[find]] shapes that holds the field's offset.
    // Every profile names frame_modelling and frame_ltm; the rest go with
    // what reads them:
    //   camera_view_window   the scene camera path (zoom and the crosshair)
    //   camera_near_plane    [first_person] set_near_clip
    //   frame_root, frame_child, frame_next
    //                        a head that is an RwFrame ([head] head,
    //                        [first_person] head_frame)
    //   col_point_normal     [collision] line_of_sight
    //   hierarchy_count, hierarchy_matrices, hierarchy_nodes,
    //   hierarchy_node_size, hierarchy_node_flags, hierarchy_matrix_size
    //                        a packed [first_person] hierarchy
    //   hanim_flags, hanim_count, hanim_matrices, hanim_nodes,
    //   hanim_parent_frame, hanim_node_size, hanim_node_flags
    //                        a skinned clump's head ([head] clump,
    //                        [first_person] clump)
    std::map<std::string, std::string> layout;
};

// The [layout] keys each part of a profile needs; empty when the part is not there.
std::vector<std::string> LayoutFrame();
std::vector<std::string> LayoutViewWindow(const Profile& p);
std::vector<std::string> LayoutNearPlane(const Profile& p);
std::vector<std::string> LayoutFrameTree(const Profile& p);
std::vector<std::string> LayoutColPoint(const Profile& p);
std::vector<std::string> LayoutHierarchy(const Profile& p);
std::vector<std::string> LayoutHAnim(const Profile& p);

Profile Parse(const std::string& text, const std::string& source);

// `dir`\<exe stem>.toml, else the profile whose [game] exe or also_exe names
// `exeName`. Throws when there is none.
Profile Load(const std::wstring& dir, const std::wstring& exeName);

// Every value name the profile reads, the ones values index by included.
std::vector<std::string> ValuesUsed(const Profile& p);
// Every capture the profile calls or hooks as a function.
std::vector<std::string> FunctionsUsed(const Profile& p);

std::size_t WidthBytes(Width w);

}  // namespace uht::rw::profile
