// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <map>
#include <optional>
#include <string>
#include <vector>

#include "code_shape.h"
#include "profile.h"
#include "values.h"

// Finds the camera pipeline and the profile's values from the image's own code.
namespace uht::four_a {

// How the head pose gets onto the camera block.
enum class BuilderKind {
    // Metro Exodus: the view builder is handed the block and pointers to the
    // position, forward and up it builds the view, view-projection and
    // frustum from.
    Block,
    // The Redux games: the render camera's update reads the position, forward
    // and up off the render camera object (`viewBuilder` is that update) and
    // writes the static block, its frustum included.
    RenderCamera,
};

// Where the camera pipeline sits in this build.
struct Pipeline {
    std::uint32_t viewBuilder = 0;
    std::uint32_t cameraBlock = 0;
    std::uint32_t narrow = 0;  // 0 for a RenderCamera build: that path hooks no narrowing
    BuilderKind kind = BuilderKind::Block;
    // RenderCamera only: where the render camera object keeps the position,
    // forward and up (three floats each), and what builds the block's frustum
    // from its view-projection: build(block + frustum, block + 0xC0, mask),
    // then finish(block + frustum).
    std::uint32_t cameraPosition = 0, cameraForward = 0, cameraUp = 0;
    std::uint32_t frustum = 0, frustumBuild = 0, frustumFinish = 0;
    std::uint32_t frustumMask = 0;

    bool operator==(const Pipeline&) const = default;
};

// The camera block's float 4x4 view, projection and view-projection, the
// same in Metro Exodus and the Redux games. A float 4x4's m11 is 0x14 past its m00.
constexpr std::uint32_t kBlockView = 0x40, kBlockProjection = 0x80, kBlockViewProjection = 0xC0;
constexpr std::uint32_t kM11FromM00 = 0x14;

// The Redux games' camera block keeps the camera's position, forward, up and
// right as float4 rows ahead of its view: the update stores four 16-byte rows
// there (metro.exe 0x6C4A66 to 0x6C4BEB, 2026 Steam build), and which is which
// is read off the player's eye, which copies them (FindEyeGetters).
struct BlockRows {
    std::uint32_t position = 0, forward = 0, up = 0, right = 0;

    bool operator==(const BlockRows&) const = default;
};

// The Redux games' player's eye: the two entity virtuals that say where the
// entity looks from, which the player answers with copies of the camera
// block's rows (FindEyeGetters).
struct EyeGetters {
    // eye(entity, position, forward): the block's position into [position], its forward into [forward].
    std::uint32_t eye = 0;
    // frame(entity, position, forward, right): the eye, then the block's right into [right].
    std::uint32_t frame = 0;

    bool operator==(const EyeGetters&) const = default;
};

// The Redux games' first-person hands and weapon (FindHudPlacement). The hud
// manager's update builds a camera matrix off the block's rows (right, up,
// forward, position), puts each hud item's own matrix on it and calls the
// item's placement with the result, the matrix as its second argument. The
// placement is reached from elsewhere too, so only the manager's call (the
// one whose return address is `placeReturn`) is the one built off the block.
struct HudPlacement {
    std::uint32_t manager = 0;
    std::uint32_t place = 0;
    std::uint32_t placeReturn = 0;

    bool operator==(const HudPlacement&) const = default;
};

// The FOV the hud is drawn at (FindHudFov): the renderer makes the hud's
// projection from 1 / tan of
//   [camera] * [scale] * [item] * view FOV * (pi / 360)
// where `camera` and `item` are statics in .data and `scale` a constant in
// .rdata (0.675 in the 2026 Steam metro.exe).
struct HudFov {
    std::uint32_t camera = 0, scale = 0, item = 0;

    bool operator==(const HudFov&) const = default;
};

// The hud manager's own record of the camera (FindHudSway), fields of the
// manager: the forward and the position it read off the block last frame,
// which it compares with this frame's to sway the items, and a forward it lags
// behind the block's, which offsets them while a global of the game reads 1
// (0x286180). Three floats each.
struct HudSway {
    std::uint32_t lag = 0, forward = 0, position = 0;

    bool operator==(const HudSway&) const = default;
};

// The Redux games' crosshair (FindCrosshair). The hud manager keeps a
// ui_crosshair widget, and its draw places the widget's ticks round the middle
// of a 1024 by 768 UI stretched over the viewport and hands each tick element
// to the UI's element draw in turn, which issues that tick's own draw call.
// `returns` are where those calls of the element draw return to.
// `setViewport`(`context`, x, y, width, height, min depth, max depth) sets the
// viewport, and the context, a static object, keeps the last one set at
// +`viewport` as four ints. On a screen three times as wide as it is high the
// engine draws the UI in the middle third (metro.exe 0x863155).
struct Crosshair {
    std::uint32_t elementDraw = 0;
    std::vector<std::uint32_t> returns;
    std::uint32_t setViewport = 0;
    std::uint32_t context = 0;
    std::uint32_t viewport = 0;
    // The function that draws the hud's widgets, the crosshair's among them.
    std::uint32_t drawnIn = 0;

    bool operator==(const Crosshair&) const = default;
};

// The Redux games' pick of what the use key takes (FindPickCamera):
// camera(player, planes, position, forward) hands the pick the block's position
// and forward and a frustum made of the block's view and the player's own
// use distance and angle, and answers whether it did.
struct PickCamera {
    std::uint32_t camera = 0;

    bool operator==(const PickCamera&) const = default;
};

// The Redux games' use prompt (FindUsePrompt): draw(widget, alpha, held) draws
// the icons and the text of what the use key would take.
struct UsePrompt {
    std::uint32_t draw = 0;

    bool operator==(const UsePrompt&) const = default;
};

// The Redux games' look ray (FindLookRay): look(player) casts a ray from the
// player's eye along the game's own aim once a tick and keeps the point it met
// in the world at +`point` of the player, or FLT_MAX in each float for nothing.
// While the player holds some kinds of object the ray starts from the position
// the hud manager keeps instead, at [[`holder`] + `object`] + `origin`; `holder`
// is 0 in a build whose ray has no such start.
struct LookRay {
    std::uint32_t look = 0;
    std::uint32_t point = 0;
    std::uint32_t holder = 0;
    std::uint32_t object = 0;
    std::uint32_t origin = 0;

    bool operator==(const LookRay&) const = default;
};

// Metro Exodus's first-person items (FindHudSync). Every attached item's
// world matrix comes out of one function, place(component, out, flag), as
// doubles in `out`; the player's hands, weapon and lighter are placed there off
// the clean camera, so the eye leaves them behind in a lean. The item's
// component holds its entity's reference at +owner, the entity holds its
// parent's reference at +parent, and a reference points `adjust` bytes into
// the entity it names. `player` reads the player's reference as the items'
// parent field holds it.
struct HudSync {
    std::uint32_t place = 0;
    std::int64_t owner = 0, parent = 0, adjust = 0;
    values::Chain player;

    bool operator==(const HudSync&) const = default;
};

struct Resolved {
    Pipeline pipeline;
    // RenderCamera only: the player's eye, which must hand out the game's own
    // camera, and the block's rows it copies.
    EyeGetters eye;
    BlockRows rows;
    // RenderCamera only: where the hands and weapon are placed, and the FOV
    // they are drawn at; both zero when either was not found, and the hands
    // are then left on the drawn view.
    HudPlacement hud;
    HudFov hudFov;
    // RenderCamera only, with `hud`: the manager's record of the camera, all
    // zero when it was not found and a head turn or lean still sways the items.
    HudSway hudSway;
    // RenderCamera only: the crosshair's ticks and their draw, all zero when
    // it was not found and the crosshair stays in the middle of the screen.
    Crosshair crosshair;
    // RenderCamera only: what the use key takes and its prompt, zero when not
    // found: the pick then follows the head, or the prompt stays in the middle.
    PickCamera pick;
    UsePrompt prompt;
    // RenderCamera only: how far away what the aim is on is, zero when not found,
    // and a lean then carries the crosshair and the gun off a near target.
    LookRay look;
    // Block only: where the first-person items are placed, all zero when it
    // was not found and a lean still shows the sides of the gun.
    HudSync hudSync;
    // The camera block's offset of the projection's m11, 1 / tan(vfov / 2), or
    // 0 when there is none to read (DiscoverProjectionM11 found none, or it lies
    // past the block's section) and the FOV goes unread.
    std::uint32_t projectionM11 = 0;
    // The transform row writer, where the build has one (DiscoverRowWriters), else 0.
    std::uint32_t rowWriter = 0;
    // Every value the profile reads that discovery found.
    std::map<std::string, values::Chain> values;
    // What the log should say: what was found, and what goes without the rest.
    std::vector<std::string> notes;
};

struct Resolution {
    std::optional<Resolved> found;
    std::string why;  // when nothing was found
};

// The view builder: the one function that narrows its block's double view
// matrix into +0x40 and its view-projection into +0xC0 through the same
// routine, back to back, then extracts the frustum planes into +0x200. That
// routine is the engine's matrix narrowing, and the block is the static its
// callers hand it, through any function that passes its own first argument on.
// A build with no such function is looked at for the render camera's shape
// (DiscoverRenderCamera).
bool DiscoverPipeline(const Image& img, const Analysis& an, Pipeline& out, Fail& fail);

// The Redux games' camera (metro.exe, 2026 Steam build): two functions build
// the frustum of one static block from its view-projection, each loading the
// view-projection's address and the address 0x40 past it (the planes) as the
// arguments of one direct call, then passing the planes' address alone to a
// second call after it. The block is everything the update stores whole from its rows to
// its frustum: it starts at the lowest byte of the run of bytes the update
// stores that reaches the view-projection, which must sit at +0xC0 of it, as
// the view hook reads it. One copies its three pointer arguments (position, forward, up) into
// fields of its first, the render camera object, and the other, the render
// camera's update, reads those three fields off its own first argument before
// it calls anything. The update is what gets hooked: its caller holds the
// camera object's lock around it, and it builds the block from those fields
// with the camera's effects and FOV added. In play (a write watch,
// 2026-11-08) the update wrote the camera object's FOV and the copier its
// position about as often as frames were drawn.
bool DiscoverRenderCamera(const Image& img, const Analysis& an, Pipeline& out, Fail& fail);

// The Redux games' player's eye. The base entity's eye virtual asks the
// entity's own eye position and direction (metro.exe 0x6D1D50, 2026 Steam
// build); the player's override copies two of the camera block's rows
// instead, the position and the forward, each copied from its RIP-relative
// row into an out pointer as an 8-byte movsd of the first two floats and a
// 4-byte mov of the third; the two out pointers are the function's second and
// third arguments or registers it moved them into (0x2615A0). Its frame virtual calls the eye and then
// copies the block's right through its fourth argument the same way
// (0x261680). The rows are the four the update stores whole below the view;
// the one neither copies is the up.
// The update leaves the head pose on those rows, and a hip shot fired at head
// yaw 25 landed on the drawn view's centre (2026-11-08) until these were made
// to hand out the game's own camera.
bool FindEyeGetters(const Image& img, const Analysis& an, const Pipeline& pipeline, EyeGetters& out, BlockRows& rows, Fail& fail);

// The hud manager's update (metro.exe 0x281C40, 2026 Steam build) is the one
// function that reads the block's right and up rows and makes a
// direct call straight after loading four 16-byte rows of one static outside
// the block (the copier and the update load the block's own matrices), the
// hud's offset matrix, with no call between the loads and it:
//   movaps xmm, [rip + S] ... movaps xmm, [rip + S + 0x10] ... [rip + S + 0x20] ... [rip + S + 0x30] ... call place
// The call is the item's placement (0x254DE0, which names itself
// "chud_item::update_hud"). On the owner's Metro 2033 Redux the hands and gun
// stayed put on the screen while the head turned (2026-11-08): the manager
// reads the head-posed rows the render camera's update leaves on the block.
bool FindHudPlacement(const Image& img, const Analysis& an, std::uint32_t block, const BlockRows& rows, HudPlacement& out, Fail& fail);

// The one place that multiplies an FOV into pi / 360 as
//   movss xmm0, [rip + camera] ; mulss xmm0, [rip + scale] ; mulss xmm0, [rip + item] ;
//   mulss xmm0, [reg + field] ; mulss xmm0, [rip + pi/360] ; call tan
// with only instructions that leave xmm0 alone between (metro.exe 0x82F85F).
// The fleet mod measured the hud's projection at m11 3.2534 against the
// world's 2.1143 at the hip (metro-2033-redux-headtracking's notes,
// "Known gap"), 34.2 against 50.6 degrees, which is 0.675 * 50.625 with both
// statics at 1.
bool FindHudFov(const Image& img, const Analysis& an, HudFov& out, Fail& fail);

// The hud manager's sway (metro.exe 0x281C40, 2026 Steam build). It takes the
// sine of this frame's turn as the block's right dotted with the forward it
// kept last frame, and its sideways step as the block's position less the
// position it kept, dotted with the right:
//   movss xmm7, [rip + block + 0x30] ... movaps xmm0, xmm7 ; mulss xmm0, [rdi + forward] ...
//   movss xmm10, [rip + block] ... movaps xmm3, xmm10 ; subss xmm3, [rdi + position] ...
// for each of the three floats, and feeds both to the sway it hands the
// placement. It also lags a forward behind the block's (0x286180), which it
// loads whole and stores back as movsd and movd:
//   movups xmm0, [rdi + lag] ... movsd [rdi + lag], xmm1 ; movd [rdi + lag + 8], xmm1
// All three are read off the block, which the render camera's update leaves
// head-posed, so a head turn or lean feeds them as a mouse turn or a strafe would.
bool FindHudSway(const Analysis& an, std::uint32_t block, const BlockRows& rows, std::uint32_t manager, HudSway& out, Fail& fail);

// The Redux games' crosshair (metro.exe, 2026 Steam build). The one function
// that names the hud manager's "ui.ui_crosshair" section (0x27F970) hands it
// to the widget the manager keeps at a field, as
//   lea rax, [rip + "ui.ui_crosshair"] ... mov rcx, [reg + widget] ... call load
// The widget's draw (0x520F90) is the one function that reads the floats
// 512.0 and 384.0, the UI's middle, and makes direct calls to one callee, the
// element draw (0x67DBE0), each with rcx = lea [base + element] for at least
// two elements, and stores two floats at the same place of each element; one
// of its callers loads rcx with [reg + widget] for that call (0x285006, in the
// hud manager's update, when the crosshair option is on). The viewport's
// setter (0xEDA90) is the function that writes the render command 0x7000000A
// and first stores its x, y and width side by side in the object it is handed;
// its callers hand it one static object (0xF54EE0). The owner reported the
// Redux crosshair following the head, with g_show_crosshair on in both games'
// user.cfg (2026-12-06).
bool FindCrosshair(const Image& img, const Analysis& an, Crosshair& out, Fail& fail);

// What the use key takes (metro.exe 0x399220, 2026 Steam build). Of the
// functions that hand a view-projection to the routine that builds the
// block's own frustum, the one that
//   - copies the block's position row whole through its third argument and its
//     forward row through its fourth (movaps xmm0, [rip + block] ; movups [rbp], xmm0),
//   - reads all four rows of the block's view, and
//   - has the frustum built in its second argument.
// The player's pick (0x397F60) and the query that gathers what is near it
// (0x398CF0) are its callers. The block is head-posed and this goes past the
// player's eye, so what the use key took followed the head.
bool FindPickCamera(const Image& img, const Analysis& an, const Pipeline& pipeline, const BlockRows& rows, PickCamera& out, Fail& fail);

// The use prompt's draw (metro.exe 0x533EC0, 2026 Steam build). The hud keeps
// its widget at the field it loads "ui.ui_use_objects_icons" into, as it does
// the crosshair's, and the function that draws the crosshair's widget
// (`crosshair.drawnIn`) hands this one to one callee, its draw.
bool FindUsePrompt(const Image& img, const Analysis& an, const Crosshair& crosshair, UsePrompt& out, Fail& fail);

// The look ray (metro.exe 0x399DD0, 2026 Steam build). It turns the player's
// own yaw and pitch (+0x650) into a direction and casts from the eye of the
// player's current camera (0x399F40), neither of which the head pose is on.
// When the object behind [player + 0xB70] is of type 0x16 or 0x18 it casts from
// the hud manager's +0x20 instead (0x399F2E to 0x399F39), which the manager's
// update copies off the camera block (0x28268E), head pose and all. It returns
// at once while a virtual of [0xFBD748] answers true (0x399DF7), and otherwise stores
//   movups [rdi + 0x1320], xmm6            the point met: eye + direction * distance
//   movdqa xmm0, [rip + FLT_MAX x 4] ; movups [rdi + 0x1320], xmm0    nothing met
// then hands the distance to the hud's focus (0x399520), which puts its own
// point that far along the block's forward from the block's position. It is
// the one function that stores both a row of FLT_MAX and something else at one
// field of its first argument and calls a function that reads those two rows.
// The hud manager's position is the one row it loads whole off two pointers
// that start at a static.
bool FindLookRay(const Image& img, const Analysis& an, std::uint32_t block, const BlockRows& rows, LookRay& out, Fail& fail);

// The function that reads the console variable "hud_sync_with_camera" (the
// variable's record keeps its value inside itself, and the one slot that
// points inside the record is its value's pointer; MetroExodus.exe EE
// 0x83DC50, the one reader). It places every attached item,
// and the player's hands, weapon and lighter go through it: shifting its result
// by the lean took all three back to where they sit unleaned on the screen
// (2026-11-09, rig run 9). It asks its component's entity first, through a call
// to a leaf of the shape
//   mov rax, [rcx + owner] ; ... mov rcx, [rax] ; ... lea rax, [rcx - adjust]
// and then that entity's parent:
//   mov rcx, [rax + parent] ; mov rax, [rcx] ; ... lea rcx, [rax - adjust]
// The 2020 build's reader (0x3CFA50) reads the same chain inline instead.
// Both write 16 doubles: each copies 0x80 bytes into `out` first, and each
// build's render getter hands `out` straight to its narrowing (EE 0x85507A to
// 0x81710, 2020 0x3D68DA to 0x8B150), which converts doubles to floats.
bool FindHudSync(const Image& img, const Analysis& an, HudSync& out, Fail& fail);

// Where the camera block keeps its projection's m11: the builder multiplies its
// view by the float 4x4 it loads off the block between its first call (the
// view) and its next.
bool DiscoverProjectionM11(const Image& img, const Analysis& an, std::uint32_t viewBuilder, std::uint32_t& m11, Fail& fail);

// The functions that set an entity's float transform rows through a pointer in
// their third argument: each keeps the pointer in rbx and writes all sixteen
// floats there twice, narrowing from doubles around its calls. The original
// Metro Exodus (1.0.0.7) has one, which is the only code that writes the
// torch's rows at +0x20 (a hardware write watch in play, 2026-11-02); the
// Enhanced Edition has none, since its narrowing writes the torch.
std::vector<std::uint32_t> DiscoverRowWriters(const Image& img, const Analysis& an);

// The aim states the engine's own "aiming" condition stands for, from the mask
// its condition loader ORs into the condition's byte at +`mask` after naming
// the field.
bool DiscoverAimingStates(const Image& img, const Analysis& an, std::int64_t mask, std::vector<std::uint64_t>& out, Fail& fail);

// The hand slots the active weapon comes from. The active-weapon fetch calls
// the inventory's slot fetch first, and that reads the active slot and, for
// the hands, lets through only a range test followed by one equality test,
// both taking the same branch: the slot less `first`, compared unsigned with
// `span` (an immediate, or a register the function set to a known number
// before), then the slot compared with `other`. The hands are slots first to
// first + span, and other (EE 0x8E8D62, original 0x4695D2: 1, 2 and 0x10 in
// both Steam builds).
bool FindHandSlots(const Image& img, const Analysis& an, std::uint32_t fetch, std::vector<std::uint8_t>& out, Fail& fail);

// The Redux games' level name. The main menu's script handler (the function
// registered beside "main_menu_handler") compares the name of the level the
// game holds with its own:
//   mov rax, [rip + game] ... mov rax, [rax + field] ... lea rcx, [rax + chars]
// The name is a shared string that keeps the CRC32 of its characters in the
// four bytes before them: in the running 2033 Redux they read 0x32E9CABB, the
// CRC32 of "2033\000", on the main menu and 0x5B6BB75E, that of
// "2033\l00_intro", in the first level, and in Last Light Redux 0x80C916AB,
// that of "2034\000", on its main menu (2026-11-08).
struct LevelName {
    std::int64_t field = 0;
    std::int64_t crc = 0;
};
bool FindLevelName(const Image& img, const Analysis& an, std::uint32_t game, LevelName& out, Fail& fail);

// The Redux games' sights: the player keeps a word of states that one function
// fills from three answers of virtual calls on an object it fetches, each cut
// to one bit, packed above a shift of kAimShift and ORed onto the word's other
// bits:
//   movzx esi, word [player + word] ; and si, ax ; or si, bp ... and bx, 1 ; and bp, 1 ; and di, 1 ...
//   shl bp, 0xA ; or bp, si
// The lowest of the three bits is set while the sights are up: in the running
// 2033 Redux it read 1 in two samples with the right mouse button held and 0 in
// three at the hip, and no other bit of the word changed (2026-11-08).
constexpr int kAimShift = 10;
struct AimBit {
    std::int64_t word = 0;
};
bool FindAimBit(const Image& img, const Analysis& an, AimBit& out, Fail& fail);

// What the engine's entity_players_torch accessor reads, in the order it reads
// it: the static, the holder list and holder, the player the cast is made on
// (`playerAt` from the holder's object) and its cast, the inventory, the
// torch's slot, the component's cast and the torch holder off the component.
struct PlayerWalk {
    std::uint32_t root = 0;
    std::int64_t holderList = 0, holder = 0;
    std::int64_t playerAt = 0;
    std::uint32_t playerCast = 0;
    std::int64_t inventory = 0;
    std::uint8_t torchSlot = 0;
    std::uint32_t componentCast = 0;
    std::int64_t torchHolder = 0;
};
bool WalkTorchAccessor(const Image& img, const Analysis& an, PlayerWalk& w, Fail& fail);

// The values a profile reads (values::kDiscovered). The player chain is the one
// the engine's own entity_players_torch accessor walks, the sights are the
// weapon's state its aim-state condition tests and the pause is the flag its
// PUSH PAUSE setter stores; the casts on the chain are left for the running
// game to answer (values::Cast). On the Redux games the player and its health
// come from the save code, the sights from the function that packs the
// player's state word and the level's name from the main menu's handler.
// A value that is not found is left out of `out`, and `missing` holds, by the
// value's name, what the step that looks for it saw.
void DiscoverValues(const Image& img, const Analysis& an, std::map<std::string, values::Chain>& out, std::map<std::string, std::string>& missing);

// A chain as the log writes it: "root 0x175FA28 +0x28 +0xE0 ... cast 4 at -0xE0
// through 0x848, check 5 u16 at 0x282".
std::string Describe(const values::Chain& c);

// Everything for `prof` in `img`. The camera pipeline is required; a value
// discovery cannot find leaves only what reads it off, with a note.
Resolution Resolve(const Image& img, const profile::Profile& prof);

}  // namespace uht::four_a
