// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <cstdint>
#include <set>
#include <string>
#include <tuple>
#include <vector>

#include <cameraunlock/memory/x64_analysis.h>

// Creation Engine functions and member offsets found in the game's code, with
// no per-build addresses: each is anchored on a setting's name, a class's RTTI
// or a string the code passes, and read off the instructions that use it.
// Each finder takes what it was asked for only when exactly one answer fits,
// and otherwise returns false with the reason.
namespace uht::creation::code {

using cameraunlock::diagnostics::Fail;
using cameraunlock::memory::pe::Image;
using cameraunlock::memory::x64::Analysis;
using cameraunlock::memory::x64::FindVtable;
using cameraunlock::memory::x64::MangledClass;

// The one function that reads the value of every named setting
// ("fActivatePickLength:Interface"). A Setting is {vtable, value at +8, name
// at +0x10}, in .data.
bool SettingReader(const Image& img, const Analysis& an, const std::vector<std::string>& names, std::uint32_t& fn, Fail& fail);

// Fallout 4's projectile launch, uintptr(LaunchData*), which takes a shot's
// direction from the NiCamera's forward; the auto-aim solver it runs again,
// void*(Actor*, float maxDistance, char sighted), whose cached point a shot
// converges onto; the projection the solver picks its actor with (as
// FindAimProjection); and where the launch data holds the actor firing and
// the shot's yaw and pitch in radians.
struct Fire {
    std::uint32_t launch = 0;
    std::uint32_t autoAim = 0;
    std::uint32_t boundToScreen = 0;
    std::uint64_t shooterAt = 0;
    std::uint64_t yawAt = 0;
    std::uint64_t pitchAt = 0;
};

// The solver is the one reader of `autoAimReads`. It caches the point it aims
// at as three floats in the actor; the launch is the one function that reads
// those three floats back and also reads the PlayerCamera singleton.
bool FindFire(const Image& img, const Analysis& an, const std::vector<std::string>& autoAimReads, Fire& out, Fail& fail);

// The projection the auto-aim solver, the one reader of `autoAimReads`, picks
// its actor with: uintptr(NiCamera*, const float* bound, float* near, float*
// far, float tolerance). Starfield gives the NiCamera its clean world back on
// its first call after a camera update.
bool FindAimProjection(const Image& img, const Analysis& an, const std::vector<std::string>& autoAimReads, std::uint32_t& out,
                       Fail& fail);

// The function that copies the camera into the one the stars are drawn
// through: the one function called with the `skyClass` singleton in rcx and,
// in rdx, what a call on the `cameraClass` singleton just returned. A
// singleton is the one global the class's constructor stores it in.
bool FindSkyCamera(const Image& img, const Analysis& an, const std::string& skyClass, const std::string& cameraClass,
                   std::uint32_t& out, Fail& fail);

// Starfield's conversion of the player's NiCamera into the ship's exterior
// space, void(context, cell, NiCamera* source, float parent[3][4]): the one
// function called with, in r8, what a call handed a member of the
// `cameraClass` singleton (Camera::Manager's camera module) in rcx returned.
bool FindCameraConvert(const Image& img, const Analysis& an, const std::string& cameraClass, std::uint32_t& out, Fail& fail);

// Starfield's ship pilot, Actor*(ship) handing back no reference, and the
// global the player character is kept in: the first call of the one function
// that uses `text` (the GetPilot console command), handed the ship that
// arrived in r8, and the first global that call loads.
struct ShipPilot {
    std::uint32_t pilot = 0;
    std::uint32_t player = 0;
};
bool FindShipPilot(const Image& img, const Analysis& an, const std::string& text, ShipPilot& out, Fail& fail);

// How many bytes of the object handed in `cameraReg` the function at `fn`
// and the calls it hands it to read, rounded up to 16, counting each read
// as 32 bytes wide; fails where it is handed to a call through a pointer.
bool CameraReadSpan(const Analysis& an, std::uint32_t fn, int cameraReg, std::size_t& out, Fail& fail);

// Scaleform's GFx::Value release, void(Value*): the first function `cls`'s
// GetVariable (vtable slot `getSlot`) calls, on the value it is handed when
// that value still holds a reference.
bool FindValueRelease(const Image& img, const Analysis& an, const std::string& cls, int getSlot, std::uint32_t& out, Fail& fail);

// Scaleform's DisplayInfo scope as `cls`'s virtuals use it: init(scope,
// clip) reads the clip's DisplayInfo into scope + currentAt, apply(scope)
// writes the one at scope + pendingAt when the u16 at scope + flagsAt has a
// field marked, by tail-jumping to `set` with that DisplayInfo in r8.
struct Scope {
    std::uint32_t init = 0;
    std::uint32_t apply = 0;
    std::uint64_t currentAt = 0;
    std::uint64_t pendingAt = 0;
    std::uint64_t flagsAt = 0;
    std::uint32_t set = 0;
};

bool FindScope(const Image& img, const Analysis& an, const std::string& cls, Scope& out, Fail& fail);

// The DisplayInfo flags for the fields the crosshair reads and writes: x, y,
// x scale and y scale.
constexpr std::uint32_t kDisplayX = 0x01;
constexpr std::uint32_t kDisplayY = 0x02;
constexpr std::uint32_t kDisplayXScale = 0x08;
constexpr std::uint32_t kDisplayYScale = 0x10;

// Where in a DisplayInfo its x, y and scales sit, as doubles: read off the
// function the scope's apply hands the pending DisplayInfo to (Scope::set,
// the DisplayInfo setter), the double it loads after it tests each
// field's flag in the u16 that follows them. Both FO4 builds: x +0, y +8, x
// scale +0x18, y scale +0x20.
struct DisplayFields {
    std::uint64_t xAt = 0;
    std::uint64_t yAt = 0;
    std::uint64_t xScaleAt = 0;
    std::uint64_t yScaleAt = 0;
};
bool FindDisplayFields(const Analysis& an, const Scope& scope, DisplayFields& out, Fail& fail);

// The virtuals a menu base class (`cls`, IMenu) has the UI call as it puts a
// menu on its stack and takes it off: the one pair of neighbouring slots of
// which the first sets one bit of a dword in the menu (or dword [rcx + x],
// bit) and the second clears the same bit (and dword [rcx + x], ~bit), each
// before anything else is called. Fallout 4's IMenu has them at 0xB and 0xC,
// Starfield's at 16 and 17.
struct MenuStack {
    int opened = -1;
    int closed = -1;
    std::int64_t flagAt = 0;  // the dword in the menu the pair sets and clears
    std::uint32_t flag = 0;   // its one bit: the menu is on the stack
};
bool FindMenuStack(const Image& img, const Analysis& an, const std::string& cls, MenuStack& out, Fail& fail);

// What the UI does each frame for the menus on its stack, read off the one
// function that tests `stack`'s flag on a menu and calls through the menu's
// vtable with the frame's time in xmm1 (Starfield's UI per-frame update):
// that call's slot is the menu's per-frame virtual (it must lie in IMenu's
// vtable), and the one direct call the same function makes with the time in
// xmm1 advances and captures the menus' movies. In that function the virtual
// called through the vtable of the object in rcx with the time in xmm1 is the
// movie's advance, and the next one so called with dl = 1 is its capture;
// both slots must lie in `movieClass`'s vtable.
// Starfield 1.16.244.0: update 11, capture 25.
struct MenuFrame {
    int update = -1;
    int capture = -1;
};
bool FindMenuFrame(const Image& img, const Analysis& an, const MenuStack& stack, const std::string& movieClass, MenuFrame& out,
                   Fail& fail);

// The menu message handler of a menu base class (`cls`, IMenu), the slot the
// UI hands each message for the menu: the one virtual of `cls` that, before
// it calls anything, reads a dword of the message it is handed in rdx (its
// type) and loads the movie from the menu's member at `movieAt` (which it
// hands a Scaleform event). Skyrim SE 1.7.104.0: slot 4, which HUDMenu's
// override runs every frame the HUD is up (skyrim-special-edition-headtracking
// src/hooks/hud_menu_hook.cpp, measured with a write breakpoint).
bool FindMenuMessage(const Image& img, const Analysis& an, const std::string& cls, std::uint64_t movieAt, int& slot, Fail& fail);

// The movie's visible frame: the one virtual of `cls` that copies sixteen
// bytes off the movie into the rect it is handed in rdx and hands it back,
// calling nothing. Starfield 1.16.244.0: slot 18.
bool FindVisibleRect(const Image& img, const Analysis& an, const std::string& cls, int& slot, Fail& fail);

// Scaleform's AS3 MovieRoot GetVariable(value, path) and SetVariable(path,
// value, set type) as slots of `cls`. Get: the game calls Movie::GetVariable
// with a literal path in r8 and a stack value in rdx, and that function only
// hands on to the root it keeps (mov rcx, [rcx + root]; mov rax, [rcx]; jmp
// [rax + slot]). Set: the one other virtual of `cls` that, before it calls
// anything, splits its path at a dot (cmp byte [path], '.'), as SetVariable
// splits off the member it sets. Where a GFx::Value keeps its type and its
// number: the field the game tests (or loads and masks) after such a call,
// and the double it loads, each as an offset into the value it handed in rdx
// that all the callers agree on.
// Starfield 1.16.244.0: get 50, set 49, type +0x18, number +0x20.
struct RootVariables {
    int getSlot = -1;
    int setSlot = -1;
    std::int64_t typeAt = -1;
    std::int64_t numberAt = -1;
};
bool FindRootVariables(const Image& img, const Analysis& an, const std::string& cls, RootVariables& out, Fail& fail);

// The virtuals Starfield's clips are moved through, as the finders above read
// them: the menu's per-frame update and the movie's capture (FindMenuFrame),
// the movie's visible frame (FindVisibleRect), the root's GetVariable and
// SetVariable, and where a GFx::Value keeps its type and number
// (FindRootVariables).
struct ScaleformSlots {
    int update = -1;
    int capture = -1;
    int rect = -1;
    int get = -1;
    int set = -1;
    std::int64_t valueType = -1;
    std::int64_t valueNumber = -1;
};

// The per-frame virtual of a HUD component (`cls`, Fallout 4's HUDCrosshair):
// the one slot `cls` overrides from its first base in its RTTI hierarchy
// (HUDComponentBase) where the override calls the base's own function for
// that slot, and that function calls `scope`'s init and apply (the base fades
// the component through the DisplayInfo scope each frame). `base` is the base
// class's mangled name.
struct ComponentUpdate {
    int slot = -1;
    std::string base;
};
bool FindComponentUpdate(const Image& img, const Analysis& an, const std::string& cls, const Scope& scope, ComponentUpdate& out,
                         Fail& fail);

// Whether `cls` (Fallout 4's FlashHitIndicator) updates through `update`: its
// RTTI hierarchy lists the same base, and its function in that slot is the
// base's own or calls it.
bool UpdatesLike(const Image& img, const Analysis& an, const std::string& cls, const ComponentUpdate& update, Fail& fail);

// Where a camera (`cls`, TESCamera) keeps its current state: the one counted
// member its virtuals load and release (a dword of what it points at taken
// down by dec, or by xadd of a register holding -1) that none of them stores
// the pointer it is handed into, which is the camera's root node (its node
// setter). The functions the virtuals call with the camera in rcx are read as
// well. Both FO4 builds and Skyrim SE 1.7.104: +0x28, beside the root at +0x20;
// Starfield 1.16.244.0: +0x10, beside the root at +0x8.
bool FindCameraState(const Image& img, const Analysis& an, const std::string& cls, std::uint64_t& at, Fail& fail);

// Where a camera (`cls`, TESCamera) keeps its root node: the one member its
// virtuals store the pointer they are handed in rdx into (the node setter),
// which they also release as a counted reference. Both FO4 builds and Skyrim
// SE 1.7.104: +0x20; Starfield 1.16.244.0: +0x8.
bool FindCameraRoot(const Image& img, const Analysis& an, const std::string& cls, std::uint64_t& at, Fail& fail);

// TESCamera::Update as a slot: the one virtual of `base` (TESCamera) that
// `cls` (PlayerCamera) keeps as `base`'s own function; PlayerCamera overrides
// every other one. Read off the vtables alone, so it is found where another
// mod has patched the function's code or pointed another slot out of the
// module; a mod that repoints the Update slot itself leaves none to find.
// Skyrim SE 1.7.104: slot 2;
// both FO4 builds and Starfield 1.16.244.0: slot 3.
bool FindCameraUpdate(const Image& img, const std::string& base, const std::string& cls, int& slot, Fail& fail);

// The planes of a camera's frustum (`frustumAt`, FindFrustum's) the view
// reads, from the projection a NiCamera virtual, or a function it calls
// handing on the camera or a member of it, works out from the frustum: it
// takes the reciprocal of right less left, top less bottom and far less near,
// and adds left to right and bottom to top but never near to far. The near
// plane is the one frustum float subtracted from another it is never added
// to; right and top are the two floats others are both added to and
// subtracted from, right the one at the lower offset, as NiFrustum keeps left
// and right before top and bottom. Both FO4 builds: near +0x170, right
// +0x164, top +0x168 with the frustum at +0x160; Skyrim SE 1.7.104: +0x160,
// +0x154, +0x158 with it at +0x150; Starfield 1.16.244.0: +0x1D0, +0x1C4,
// +0x1C8 with it at +0x1C0 (its world update, slot 79, hands the projection
// the frustum in r8).
struct FrustumPlanes {
    std::uint64_t nearAt = 0;
    std::uint64_t rightAt = 0;
    std::uint64_t topAt = 0;
};
bool FindFrustumPlanes(const Image& img, const Analysis& an, const std::string& cls, std::uint64_t frustumAt, FrustumPlanes& out,
                       Fail& fail);

// Where `cls` (NiCamera) keeps its view frustum, {left, right, top, bottom,
// near, far} as floats: the one run of six floats one after another that a
// virtual of `cls` reads whole off the camera it is handed.
bool FindFrustum(const Image& img, const Analysis& an, const std::string& cls, std::uint64_t& at, Fail& fail);

// Where `cls` (NiCamera) keeps its world to camera matrix, sixteen floats:
// the one run of sixteen floats stored one after another into the camera by
// a function that also reads the frustum at `frustumAt` whole, among `cls`'s
// virtuals and the functions they call or jump to handing the camera on in
// rcx (Fallout 4's world to camera update, which NiCamera's world update
// jumps to).
bool FindWorldToCam(const Image& img, const Analysis& an, const std::string& cls, std::uint64_t frustumAt, std::uint64_t& at,
                    Fail& fail);

// Where `cls` holds its member of class `member` (both by C++ name), from the
// constructors that store `member`'s vtable into it, inline or through
// `member`'s own constructor.
bool FindMember(const Image& img, const Analysis& an, const std::string& cls, const std::string& member, std::uint64_t& at,
                Fail& fail);

// The call that loads the Scaleform movie named `movie` into its menu: where
// the menu keeps the movie view, and whether Fallout 4 stretches the movie
// across the window (no fit flag after the scale mode and alpha, or 0) or
// pillarboxes it to its own aspect (1).
struct MovieLoad {
    std::uint64_t movieAt = 0;
    bool stretched = false;
};

bool FindMovieLoad(const Image& img, const Analysis& an, const std::string& movie, MovieLoad& out, Fail& fail);

// Scaleform's GFxMovieView::SetVariable(path, value, set type) and
// GetVariable(value, path), as vtable slots: the slots the game's code calls
// with a literal path ("HUDMovieBaseInstance.Crosshair._x") on a movie view it
// has just read from a menu's movie member at `movieAt`. A
// GetVariable call is handed a stack value in rdx and the path in r8, with r9
// left alone; a SetVariable call the path in rdx, a value in r8, a constant
// set type in r9 and no fifth argument, which tells it from the movie's
// invoke, which takes one. Where a GFx::Value keeps its type and its number:
// what the callers of those slots with a literal path read back of the value
// after GetVariable (a tested or masked field, a movsd load) and write into it
// before SetVariable (a dword constant, a movsd store), on a view from a
// menu's member or not, each the one offset all of them agree on.
// The release: the function those callers call to let go of a value whose
// type has the managed bit (0x40), the release of the value's object,
// handed the value's interface in rcx, the value in rdx and its object in r8,
// each read off the value at the offset the callers load it from.
// Skyrim SE 1.7.104: set 16, get 17, type +8, number +0x10, release 0xCF6890
// with the interface at +0 and the object at +0x10.
struct ValueRelease {
    std::uint32_t fn = 0;
    std::int64_t interfaceAt = -1;
    std::int64_t objectAt = -1;
    bool operator<(const ValueRelease& o) const {
        return std::tie(fn, interfaceAt, objectAt) < std::tie(o.fn, o.interfaceAt, o.objectAt);
    }
};

struct MovieVariables {
    int setSlot = -1;
    int getSlot = -1;
    std::int64_t typeAt = -1;
    std::int64_t numberAt = -1;
    ValueRelease release;
};

bool FindMovieVariables(const Image& img, const Analysis& an, std::uint64_t movieAt, MovieVariables& out, Fail& fail);

// The PlayerCharacter member holding the light the player carries: the one
// member the reader of `reads` keeps the address of in a register the calls
// it makes leave alone, and reads as a pointer through it.
bool FindPlayerLight(const Image& img, const Analysis& an, const std::vector<std::string>& reads, std::uint64_t& at, Fail& fail);

// Fallout 4's gun state: a field of a dword in Actor, 6 with the sights up
// and 8 firing with them up. `cls`'s own virtuals (FirstPersonState, which
// picks the iron-sights camera by it) load that dword and test the field for
// 6 or 8, either shifted down (shr shift, and mask) or masked in place (and
// mask << shift), then compared with one value or, as both FO4 builds do,
// less 6 tested against ~2 (masked: less 6 << shift against ~(2 << shift));
// the one member and field they read is the gun state. Both FO4 builds: +0x134,
// bits 14 to 17.
struct GunState {
    std::uint64_t at = 0;
    int shift = 0;
    std::uint32_t mask = 0;
};
bool FindGunState(const Image& img, const Analysis& an, const std::string& cls, GunState& out, Fail& fail);

// Starfield's iron sights flag: a dword reached from the player's global
// through two pointers (PlayerCharacter, its AIProcess, the process's high
// data), nonzero with the sights up (starfield-headtracking
// src/game/ads_state.cpp). `cls`'s own virtuals (HUDCrosshairDataModel,
// whose bIronSights is that flag) load the global, the two pointers and
// compare the dword with 0; the one chain they read is the flag.
struct SightsChain {
    std::uint32_t global = 0;
    std::uint64_t first = 0;
    std::uint64_t second = 0;
    std::uint64_t flag = 0;
};
bool FindSightsChain(const Image& img, const Analysis& an, const std::string& cls, SightsChain& out, Fail& fail);

// Where `cls` (PlayerCharacter) takes `event` (TESHitEvent) as a
// BSTEventSink: the sink's offset in the object, from the class's RTTI
// hierarchy, its ProcessEvent, and the event's own accessor for what caused
// it, the call whose result ProcessEvent compares with the object.
struct EventSink {
    std::uint32_t offset = 0;
    std::uint32_t process = 0;
    std::uint32_t cause = 0;
};
bool FindEventSink(const Image& img, const Analysis& an, const std::string& cls, const std::string& event, EventSink& out,
                   Fail& fail);

// Starfield's ship target picker, which copies the forward and eye of the
// camera a member of a global holds into its own frame and hands pointers to
// the copies to the scorers it rates each candidate with
// (starfield-headtracking PickTarget, ScoreShip, ScoreSpace): the one call of
// the one function using `text` that does so. `forwardAt` and `eyeAt` are the
// camera's forward row and eye in its world transform.
struct TargetPicker {
    std::uint32_t pick = 0;    // uintptr(result*, flags)
    std::uint32_t global = 0;  // the global holding the object
    std::uint64_t member = 0;  // whose member is the camera
    // void(context*, ...): context[eyeSlot] and context[forwardSlot] point
    // at the picker's copies of the eye and the forward.
    struct Scorer {
        std::uint32_t fn = 0;
        int eyeSlot = -1;
        int forwardSlot = -1;
    };
    std::vector<Scorer> scorers;
    // It hands back the pointer it was handed, to one dword: the target's
    // handle. Each call of it reads that dword back at once and keeps it in a
    // global of its own; `ret` is where the call returns to.
    struct Caller {
        std::uint32_t ret = 0;
        std::uint32_t global = 0;
    };
    std::vector<Caller> callers;
    // The globals the picker's own instructions write, and how wide, put back
    // when a pick is undone.
    struct Store {
        std::uint32_t global = 0;
        std::uint8_t bytes = 0;
    };
    std::vector<Store> stores;
};
bool FindTargetPicker(const Image& img, const Analysis& an, const std::string& text, std::int64_t forwardAt, std::int64_t eyeAt,
                      TargetPicker& out, Fail& fail);

// Starfield's ship lock angle, float(ship, target), which hands its ship to
// `pilot` first and then reads the forward and eye of the camera a call on
// the `cameraClass` singleton returns (starfield-headtracking LockAngle and
// ActiveCamera): that call's target and where it returns to.
struct LockAngle {
    std::uint32_t angle = 0;
    std::uint32_t camera = 0;        // NiCamera*(Camera::Manager*)
    std::uint32_t cameraReturn = 0;  // the instruction after the angle's call of it
    // How many bytes of that camera the angle and the calls it hands it to
    // read, rounded up to 16 (as CameraReadSpan).
    std::size_t cameraSpan = 0;
};
bool FindLockAngle(const Image& img, const Analysis& an, const std::string& cameraClass, std::uint32_t pilot, std::int64_t forwardAt,
                   std::int64_t eyeAt, LockAngle& out, Fail& fail);

// Fallout 4's world pick, as the console command that places an object
// where the crosshair points casts it: init(PickData*, filter, const float*
// origin, const float* direction, float length) builds the ray and
// pick(cell, PickData*) casts it through the cell's world. The command is the
// one function using `text`; in it the pick is the one call handed, in rcx,
// a member of the object a global holds (the player, whose cell is at
// `cellAt`) and, in rdx, a stack buffer, and the init is the call just
// before it, handed that buffer in rcx.
//
// The buffer's layout is read off the code, each field by one rule that must
// pick exactly one offset:
// - filter, length: the dwords the init stores the edx and the fifth
//   argument it is handed into (followed lane by lane through its SSE code;
//   the length may be scaled by a constant, as the hit distance is).
// - hit distance: the dword the init sets to 0x7F7FFFEE, Havok's largest
//   distance, which a hit lowers.
// - budget: the word the init sets to 0x101, one byte for whether the pick
//   spends the game's per-frame budget and one for whether it is skipped
//   once that is spent.
// - skipped: the byte the init clears and the world cast (the call in the
//   pick handed the buffer in rdx) sets to 1.
// - hit filter: the dword the pick reads back after the world cast and masks
//   with 0x7F, the collision layer.
// - hit: the dword a call in the pick handed the buffer in rcx compares with
//   0 before it reads the world.
// - normal: the init zeroes two vectors for the hit; the command places its
//   object at the one it reads back, so that is the point and the other the
//   normal.
// - world: the qword the command reads back after the pick and releases: its
//   live word compared, the dword below it, whose low half is the reference
//   count, taken down with a cmpxchg, and a slot of its vtable called.
// `extent` is how far into the buffer the init, the pick, its world cast and
// its hit test reach (the calls those make are not followed).
struct CellPick {
    std::uint32_t init = 0;
    std::uint32_t pick = 0;
    std::uint32_t player = 0;
    std::uint64_t cellAt = 0;
    std::uint64_t worldAt = 0;
    std::uint64_t filterAt = 0;
    std::uint64_t lengthAt = 0;
    std::uint64_t normalAt = 0;
    std::uint64_t hitDistanceAt = 0;
    std::uint64_t hitFilterAt = 0;
    std::uint64_t hitAt = 0;
    std::uint64_t budgetAt = 0;
    std::uint64_t skippedAt = 0;
    std::uint64_t extent = 0;
    std::uint64_t worldLiveAt = 0;
    std::uint64_t worldCountAt = 0;
    std::uint64_t worldReleaseSlot = 0;
};
bool FindCellPick(const Image& img, const Analysis& an, const std::string& text, CellPick& out, Fail& fail);

// Where `cls` (PlayerCharacter) holds its first-person skeleton root: the
// one virtual `cls` overrides from `base` (TESObjectREFR) that hands back a
// member of the object in one branch and tail-jumps to `base`'s own function
// in the other (Fallout 4's Get3D: the first-person 3D in first person, the
// reference's own 3D otherwise).
bool FindFirstPersonRoot(const Image& img, const Analysis& an, const std::string& cls, const std::string& base, std::uint64_t& at,
                         Fail& fail);

// Where `base` (TESObjectREFR) keeps its loaded data and, in it, the
// reference's own 3D: read off `base`'s own function that the one `cls`
// override FindFirstPersonRoot reads tail-jumps to, the path of it that loads
// a member of the object and hands back a member of what that holds
// (Fallout 4's Get3D: +0xF0, then +0x08, on GOG 1.10.163 and Steam next-gen).
struct Loaded3D {
    std::uint64_t loadedAt = 0;
    std::uint64_t data3DAt = 0;
};
bool FindLoaded3D(const Image& img, const Analysis& an, const std::string& cls, const std::string& base, Loaded3D& out, Fail& fail);

// BSFlattenedBoneTree's flat table of bones (`cls`): the one of its virtuals,
// or the functions they call or jump to, that reads the table's count as a
// dword of the tree, loads the table from a qword of the tree, steps through
// it by a constant stride and stores sixteen dwords one after another, a
// bone's world transform, into each entry. Both FO4 builds: count +0x140,
// table +0x148, 0xA0 bytes an entry, the world at +0x40 of it.
struct FlatBones {
    std::uint64_t countAt = 0;
    std::uint64_t tableAt = 0;
    std::uint64_t stride = 0;
    std::uint64_t worldAt = 0;  // the entry's world transform
};
bool FindFlatBones(const Image& img, const Analysis& an, const std::string& cls, FlatBones& out, Fail& fail);

// How `cls` (NiNode) keeps its children: the array its own virtuals (those
// that are not `base`'s, NiAVObject's) loop over, comparing an index with a
// word of the node, the count, and reading the array at that index times the
// stride. NiObjectNET's extra data list, looped the same way, is looped in
// NiAVObject's virtuals too. Both FO4 builds: +0x128, a u16 count at +0x132,
// 8 bytes a child; Skyrim SE 1.7.104: +0x118, +0x122; Starfield 1.16.244.0:
// +0x138, +0x142.
struct ChildList {
    std::uint64_t childrenAt = 0;
    std::uint64_t countAt = 0;
    std::uint64_t stride = 0;
};
bool FindChildList(const Image& img, const Analysis& an, const std::string& cls, const std::string& base, ChildList& out, Fail& fail);

// How a node keeps its transform, read off the multiply that composes a
// node's world from its parent's and its own local, the one function among
// those `cls`'s (NiAVObject's) virtuals call that, handed the parent in rcx,
// the result in rdx and the local in r8, either multiplies a float of the
// local by the same float of the parent into the result (rows of three
// floats, the scale that float) or spreads the top lane of the parent's last
// of four 16-byte rows (rows of four floats, the scale that lane). The
// transform ends after the scale. Skyrim SE 1.7.104: rows of three, the scale
// at +0x30 (its multiply at 0x3059A0, called by NiAVObject's slot 48); both
// FO4 builds and Starfield 1.16.244.0: rows of four, the scale at +0x3C, 0x40
// bytes (GOG 1.10.163's at 0x1A0D00, slot 52; Starfield Steam's at 0x316A50,
// slot 79).
// Where a node keeps its parent, world and local transforms is read off the
// one call of the multiply in `cls`'s virtuals (the world update): the local's
// address in r8 and, in rcx, the parent's world, a member of the node loaded
// and moved on by lea, add or sub. Skyrim SE 1.7.104: parent +0x30, world
// +0x7C, local +0x48; both FO4 builds: +0x28, +0x70, +0x30; Starfield
// 1.16.244.0: +0x38, +0x80, +0x40.
struct TransformShape {
    bool padded = false;
    std::uint64_t scaleAt = 0;
    std::uint64_t size = 0;
    std::uint64_t parentAt = 0;
    std::uint64_t worldAt = 0;
    std::uint64_t localAt = 0;
};
bool FindTransform(const Image& img, const Analysis& an, const std::string& cls, TransformShape& out, Fail& fail);

// Where a node (`cls`, NiAVObject) keeps its name: the one member its virtuals
// compare, before any call, with the qword the pointer they are handed in rdx
// points at, handing the object back in rax by cmove when they match (the
// node's lookup by name). Skyrim SE 1.7.104, both FO4 builds and Starfield
// 1.16.244.0: +0x10.
bool FindNodeName(const Image& img, const Analysis& an, const std::string& cls, std::uint64_t& at, Fail& fail);

// Where a node's pooled name keeps its characters, counted from the pointer
// the node holds at `nameAt`. `cls` (NiObjectNET)'s deleting destructor, or a
// function it hands the node to, hands the address of the name to the string
// pool's release, through jump thunks and forwarders that pass rcx on. When
// the release reads the entry's header only behind the pointer it was handed
// (lea rsi, [rax - 0x18], Skyrim SE 1.7.104 at 0xEB2394), the pointer sits
// past the whole header and is taken to be the characters, which is where
// Skyrim's constructor points it (add rax, 0x18 at 0xEB1023): 0. A release
// that reads both sides of the pointer is refused. Otherwise the pointer is
// the entry, and the characters are
// where the pool's text getter hands them back: the leaf that loads the
// entry's flags dword and, while a bit of it is set, loads the entry's proxy
// into rcx and jumps back to its own start, and otherwise hands back entry +
// text; one whose flags dword and proxy the release also reads. Fallout 4
// GOG 1.10.163 at 0x1B45330 (flags +8, proxy
// +0x10) and Starfield 1.16.244.0 Steam at 0x28CAE80 (flags +0x14, proxy +8):
// +0x18.
bool FindNameText(const Image& img, const Analysis& an, const std::string& cls, std::uint64_t nameAt, std::uint64_t& at, Fail& fail);

// Where `cls` (BSLight) keeps its NiLight: the one member a virtual of `cls`
// stores the pointer it is handed in rdx into, before it calls anything
// (BSLight's light setter). Both FO4 builds: +0xB8.
bool FindLightObject(const Image& img, const Analysis& an, const std::string& cls, std::uint64_t& at, Fail& fail);

// How a BSLight says it is a spot: its u32 light type, the type a spot has,
// and where a spot keeps the cosine of half its cone. Read where the player's
// light is made: the reader of `reads` (FindPlayerLight's) calls the light
// form's builder, which calls the shadow scene node's light adder. The adder
// hands the light to the type setter (a function that compares the dword at
// [rcx + type] with edx and stores edx there) several times; for a spot it
// hands it a constant type, and the next call after that is the cosine of
// half the cone, which it stores into the light. Read within two calls of the
// reader, the one setter call with a constant type followed so. GOG 1.10.163
// and Steam next-gen: type +0x180, spot 6, cone +0xA4.
struct SpotLight {
    std::uint64_t typeAt = 0;
    std::uint32_t spotType = 0;
    std::uint64_t coneAt = 0;
};
bool FindSpotLight(const Image& img, const Analysis& an, const std::vector<std::string>& reads, SpotLight& out, Fail& fail);

// Where a node (`cls`, NiNode) keeps its world bound, its centre first: the
// one member whose address a virtual of `cls` hands a call in rcx, with the
// same member of another node in rdx (the node's bound update merging each
// child's bound into its own). Both FO4 builds: +0xB0.
bool FindWorldBound(const Image& img, const Analysis& an, const std::string& cls, std::uint64_t& at, Fail& fail);

// The engine's frame timer (Fallout 4's BSTimer) and the floor its update
// puts under a frame's milliseconds: a frame shorter than the floor is
// counted as the floor, so above 1000 / floor frames per second the game's
// clock runs ahead of real time.
//
// The readers of `clampSetting` (iFPSClamp:General) store 1 / clamp, one
// float, into a global: the timer's clamp. The timer is the global a call is
// handed by lea in rcx whose callee, the update, reads that clamp back as a
// float at [rcx + clamp less timer]. In the update's straight-line code the
// floor is the one `mov r32, imm` (1 to 255) whose register a cmovb then
// takes.
struct TimerFloor {
    std::uint32_t timer = 0;
    std::uint32_t update = 0;
    std::uint32_t floorAt = 0;  // the floor's imm32
    std::uint32_t floorMs = 0;
};
bool FindTimerFloor(const Image& img, const Analysis& an, const std::string& clampSetting, TimerFloor& out, Fail& fail);

// Starfield draws the held weapon in a pass of its own, through the camera
// the world is drawn through but a narrower projection, so a head turn on that
// camera swings the weapon further than the world
// (starfield-headtracking src/hooks/weapon_hook.cpp, notes of
// 2026-09-07). `build` is the pass builder, void(bool previous, bool reset,
// const float* camera, const float frustum[6], const bool* ortho, u64
// jitter, u8 pass, void* out): the one function a virtual of `sceneClass`
// (SceneSetupRenderPass) calls that another function calls for passes 0, 1
// and 2, as a literal byte in its seventh argument. `submitSlot` is the
// NiCamera virtual, u64(NiCamera*, void*), that builds the camera the passes
// are drawn through from the node's world: the one virtual of `cameraClass`
// that loads a global the scene virtual calling the builder also loads (the
// renderer's component registry). What the builder reads of the camera it is
// handed in r8, which it never hands on: the eye, a qword and the dword after
// it, at `eyeAt`; the view, four 16-byte rows, at `viewAt`; and nothing past
// `extent` bytes.
struct WeaponPass {
    std::uint32_t build = 0;
    std::uint32_t submit = 0;
    int submitSlot = -1;
    std::int64_t eyeAt = 0;
    std::int64_t viewAt = 0;
    std::int64_t extent = 0;
};
bool FindWeaponPass(const Image& img, const Analysis& an, const std::string& sceneClass, const std::string& cameraClass, WeaponPass& out,
                    Fail& fail);

// Starfield's laser sight beam update, bool(entry*), entry = {beam node,
// ?, laser module node, ...} (starfield-headtracking src/game/laser_beam.cpp).
// For a first-person weapon (the entry's byte at `firstPersonAt`) it moves the
// module's point through the one function called with the `cameraClass`
// (PlayerCamera) singleton in rcx and one stack point in both rdx and r8, puts
// the beam's local there and later updates the node through its virtual
// `nodeUpdateSlot`, handed in rdx a struct whose dword at `flagsAt` is loaded
// from the global `updateFlags`, the same way for every node it updates. The
// update is the one function making both calls; the first-person byte is the
// one it compares to branch over the first.
// Which members of the entry hold the beam and the module: the update hands
// the conversion a stack point copied from the world translation
// (`worldTranslateAt`) of the node one member holds, and stores the converted
// point into the local translation (`localTranslateAt`) of the node another
// holds (Starfield 1.16.244.0: beam +0, module +0x10, as
// starfield-headtracking src/game/laser_beam.cpp has them).
struct LaserBeam {
    std::uint32_t update = 0;
    std::int64_t firstPersonAt = 0;
    int nodeUpdateSlot = 0;
    std::uint32_t updateFlags = 0;
    std::int64_t flagsAt = 0;
    std::int64_t beamAt = 0;
    std::int64_t moduleAt = 0;
};
bool FindLaserBeam(const Image& img, const Analysis& an, const std::string& cameraClass, std::int64_t worldTranslateAt,
                   std::int64_t localTranslateAt, LaserBeam& out, Fail& fail);

// Fallout 4's first-person pass, which draws the arms and the held weapon
// through a NiCamera of its own. The render setup, void(), gives the camera
// kept in the global `pass` a frustum (the first-person FOV's, or the world's)
// and the world rotation of the camera kept in the global `world`; the
// function that calls it then, while the byte global `sameFrustum` is set,
// hands `pass` the world camera's whole frustum (cmp byte [sameFrustum], 0;
// je; mov rdx, [world]; mov rcx, [pass]; add rdx, frustumAt; call setter).
// That sequence is the anchor. The byte test in front makes it the only one:
// next-gen also hands one global camera's frustum to another at 0x21F0C43 and
// 0x21F0C6F, with no test. The render setup is the one function its caller calls that hands `pass` to
// the same setter and copies the rotation at `worldAt` of `world` to it.
// Steam next-gen 0x6A727FCC: setup 0x21F2BD0, world 0x3E62210, pass 0x3E622D0,
// sameFrustum 0x3E62250.
struct FirstPersonPass {
    std::uint32_t setup = 0;
    std::uint32_t world = 0;
    std::uint32_t pass = 0;
    std::uint32_t sameFrustum = 0;
};
bool FindFirstPersonPass(const Image& img, const Analysis& an, std::uint64_t frustumAt, std::uint64_t worldAt, FirstPersonPass& out,
                         Fail& fail);

// What draws the player's view of the world, for 3D and VR, which have it drawn once for each eye. `draw` is
// void(main, int) and draws all of the scene but no menu; `view`, its body, is the one function that queues "Clear Lists".
// The first-person arms have a camera of their own, in the global `armsCamera`, which `view` puts where the three floats
// at `armsEye` say. `setFrustum` gives a camera its frustum by the field of view each time a view is drawn, and hands it
// to `update`, void(node, void* time), which works its world out from its local. The matrices of every view drawn, last
// frame's among them, are in the array (data, u32 room, u32 count at +0x10) `viewsAt` into the static at `viewState`.
// Fallout 4's `frame`, which queues "CopyMainToMenuBG", calls `begin`, void(), which hands the view its camera and moves
// what comes before the array in that static on by a frame, and then `draw`, void(bool). Skyrim has no `begin`, and its
// `frame` is `draw`. Fallout 4's `draw` leaves the picture in a target of the engine's own, and `finish`, void(), which `frame`
// calls after it, brings it to the back buffer. Skyrim's `draw` does that itself, and `finish` is 0.
struct EyePasses {
    std::uint32_t frame = 0, begin = 0;
    std::uint32_t draw = 0, view = 0, finish = 0;
    std::uint32_t armsEye = 0, armsCamera = 0;
    std::uint32_t setFrustum = 0, update = 0;
    std::uint32_t viewState = 0;
    std::uint64_t viewsAt = 0, viewBytes = 0;
};
bool FindEyePasses(const Image& img, const Analysis& an, std::uint64_t frustumAt, std::uint64_t translateAt, EyePasses& out, Fail& fail);
// Fallout 4's, by where its arms' camera is set up.
bool FindEyePasses(const Image& img, const Analysis& an, const FirstPersonPass& arms, std::uint64_t translateAt, EyePasses& out, Fail& fail);

// What the engine's search for what is in sight leaves for the drawing of a view. The search runs once a frame, inside the
// drawing. `begin` makes three new empty lists of it, whose addresses are at `lists`, and `release`, void(), lets go of those
// and empties three more, whose counts are at `counts`.
struct SightLists {
    std::uint32_t release = 0;
    std::set<std::uint32_t> lists, counts;
};
bool FindSightLists(const Image& img, const Analysis& an, std::uint32_t begin, SightLists& out, Fail& fail);
// What tells each lamp and whatever else asked for it whether that search has found it, void(), and then forgets what was found:
// told by a second view drawn from the same search, a lamp learns that it is out of sight. It is called, or jumped to, by one of
// the functions that go through `lists`, and hands the answer in dl to an address of the asker's, for two kinds of asker.
bool FindSightTeller(const Image& img, const Analysis& an, const SightLists& lists, std::uint32_t& out, Fail& fail);
// What sets that search going ahead of `draw`, void(void* manager, void* camera). It takes the frustum at `frustumAt` into the
// camera and the place at `translateAt`.
bool FindSearch(const Image& img, const Analysis& an, std::uint32_t draw, std::uint64_t frustumAt, std::uint64_t translateAt, std::uint32_t& out, Fail& fail);
// The places of the functions that `finish` calls by address, each void(int target), to draw the HUD on the picture ahead of
// its last steps, and the place of the number of the target they end on.
struct HudCalls {
    std::vector<std::uint32_t> at;
    std::uint32_t target = 0;
};
bool FindHudCalls(const Image& img, const Analysis& an, std::uint32_t finish, HudCalls& out, Fail& fail);

// The temporal anti-aliasing `view` ends in, int(effect, int from, int to), which mixes the picture with the last one.
// It keeps pictures in pairs and swaps the two each time it runs: the dword at one of `flips` into the effect turns from 0
// to 1 and back. `targets` are both of every pair, each a place in the renderer's table at `table`. An entry there is
// 0x30 bytes: the texture, a copy of it, and the views to draw into, to read, to read the copy and to write, the one to
// read at `readAt` from the start of the table for the first. The depth buffers' views to read are `depthAt` into it,
// `depthBytes` apart.
struct History {
    std::uint32_t draw = 0;
    std::set<std::uint32_t> flips, targets;
    std::uint32_t table = 0;
    std::uint64_t readAt = 0;
    std::uint64_t depthAt = 0, depthBytes = 0;
    std::uint32_t places = 0;  // Fallout 4's, see FindKeptPictures; 0 where `targets` are the places themselves
};
bool FindHistory(const Image& img, const Analysis& an, std::uint32_t view, History& out, Fail& fail);
// Whether the renderer's targets are where both say, and end before the depth buffers. A member off, the engine's own pictures
// would be taken for ones it has lost.
struct ScreenSize;
bool SameTargets(const ScreenSize& screen, const History& history);
// Fallout 4's, which keeps one pair and turns it by what the eyes' `begin` counts: there are no `flips`, and `draw` is 0.
// The pair is what ImageSpaceEffectTemporalAA reads, and what it is made from may be drawn outside it. `draw` here is the
// function that draws the world's view. The engine numbers its targets, and gives each a place in the table as it makes it, so
// another at another size: the int at `places` + 4 * number, below 0 for one that has none.
bool FindKeptPictures(const Image& img, const Analysis& an, std::uint32_t draw, History& out, Fail& fail);

// How the drawing of the world's view tells the engine's other threads that they may go on. `signal`, void(int event), sets
// one of the drawing thread's events: some jobs wait for the culling to be done, and those that move and take away what is in
// the world for the whole drawing. `safe`, void(bool drawing), marks the thread as one that is reading the world; 0 where the
// drawing does not call it (Fallout 4). Both are told by their code among what `draw` calls, down to two calls deep.
struct DrawSignals {
    std::uint32_t signal = 0, safe = 0;
};
bool FindDrawSignals(const Image& img, const Analysis& an, std::uint32_t draw, DrawSignals& out, Fail& fail);

// Where Skyrim's renderer keeps the two grids its volumetric light adds up in from frame to frame: an entry is a 3D texture
// and its two views. The function that makes them names each for Direct3D, and hands a third one the renderer and a number.
bool FindLightGrids(const Image& img, const Analysis& an, std::array<std::uint32_t, 2>& out, Fail& fail);

// Fallout 4's volumetric light is a library's of NVIDIA's, GFSDK_GodraysLib, whose context mixes each picture with the last one
// it made. The engine opens one, status(uint version, void** context, ID3D11Device*, uint flags, void* memory), and keeps it in
// a global. `open` is where the exe has the address of the library's function.
struct LightShafts {
    std::uint32_t open = 0, context = 0, version = 0;
};
bool FindLightShafts(const Image& img, const Analysis& an, LightShafts& out, Fail& fail);

// Fallout 4 lights the world by a compute shader, DFTiledLighting, in tiles of `kTile` pixels a side. Which lights are in each tile
// goes through two buffers that are made once, as the game starts, for the size it has then: `make`, buffer*(renderer, uint
// bytes, uint count, bool shaderWrites, bool, const void* data, bool, bool), makes one and `release`, void(renderer, buffer*),
// lets go of it. A tile past their end is dark.
struct LightTiles {
    static constexpr std::uint32_t kTile = 8;
    struct Buffer {
        std::uint32_t at = 0, bytes = 0;  // the global that has it, and how much of it is a tile's
        bool operator==(const Buffer&) const = default;
    };
    std::uint32_t renderer = 0, make = 0, release = 0;
    std::vector<Buffer> buffers;
};
bool FindLightTiles(const Image& img, const Analysis& an, LightTiles& out, Fail& fail);

// The byte of the setting that holds the game to 60 frames a second, bLockFramerate:Display. Skyrim's, which waits for it
// ahead of each Present.
bool FindFrameLock(const Image& img, const Analysis& an, std::uint32_t& out, Fail& fail);

// How the engine takes on its window's size. `resize`, void(renderer, int window), has Direct3D let go of everything it has
// bound (ClearState, Flush) and resizes the back buffers (ResizeBuffers), all three told by their slots; it makes every
// picture anew, and does so only once the window is no longer of the size the renderer keeps at `windowAt` (two dwords).
// `frame`, void(renderer, int window), calls it, and is itself called by what calls the eyes' own `frame`. It also puts the
// window's size into the two dwords at `size`, which is how large everything on the back buffer is drawn: in Fallout 4 that is
// the menus and the HUD. The renderer's first window has its swap chain at `swapAt`.
struct ScreenSize {
    std::uint32_t frame = 0, resize = 0;
    std::uint32_t size = 0;
    std::uint64_t swapAt = 0, windowAt = 0;
    // How many targets the resize lets go of itself, and where in the renderer the first one's view to read is. 0 where it
    // has another function do that.
    std::uint64_t targetsAt = 0;
    std::uint32_t targets = 0;
    // Its depth buffers and after them its cube maps, `kept` pointers from `keptAt` on, each to a picture or a view. The
    // resize lets go of the depth buffers up to the first that there is none of, and never of a cube map. 0 where not read.
    std::uint64_t keptAt = 0;
    std::uint32_t kept = 0;
};
bool FindScreenSize(const Image& img, const Analysis& an, std::uint32_t frame, ScreenSize& out, Fail& fail);

// How a Scaleform movie is told which part of the game's picture is its own. `get`, void(movie, viewport*), is the one virtual
// that copies its 0x34 bytes out, `set`, void(movie, const viewport*), the one before it, and `shown` the one that IMenu calls
// for a menu's movie in each frame: in Skyrim it takes nothing else, and in Fallout 4 it is float(movie, float seconds, unsigned
// catchUp, bool capture), which moves the movie on by that time. `cursor` is the global that the menus' pointer is kept in, with
// x, y, the least of both and the most of both as floats from `cursorAt` on. 0 where it was not found.
// Fallout 4 keeps x and y as whole numbers of its window's, and hands them on: `tells`, message*(queue, int type, int button,
// int x, int y, float wheel, int key), makes what the menus are told of the pointer, and `ray`, bool(camera, int x, int y,
// float from[3], float way[3], float width, float height), finds what of a 3D menu is under it. 0 where not found.
struct MovieViews {
    std::uint32_t shown = 0, get = 0, set = 0;
    std::uint32_t cursor = 0;
    std::uint64_t cursorAt = 0;
    std::uint32_t tells = 0, ray = 0;
    std::uint32_t pointer = 0;    // what `ray` is asked about in most places: two whole numbers side by side, across and down,
    std::uint64_t pointerAt = 0;  // this far into what `pointer` points at
    // Fallout 4's VignetteMenu, the shade over the whole picture in VATS: its vtable, and its virtual, void(menu, float seconds,
    // void*), that shows its movie.
    std::uint32_t shade = 0, shadeShown = 0;
};
bool FindMovieViews(const Image& img, const Analysis& an, MovieViews& out, Fail& fail);

// The cameras that Fallout 4's menus with something solid in them are drawn with, power armor's instruments and its Pip-Boy
// among them: where what draws such a menu keeps its two over the whole picture, and the two functions of (it, target) that draw
// it. `ray` is MovieViews' own.
inline constexpr std::array<const char*, 2> kMenuCameras{"UI Camera (Native)", "UI Camera (Native/Far)"};
struct MenuCameras {
    std::array<std::uint64_t, 2> at{};
    std::uint64_t name = 0;  // where what draws such a menu keeps its own name
    std::array<std::uint32_t, 2> draws{};
};
bool FindMenuCameras(const Image& img, const Analysis& an, std::uint32_t ray, MenuCameras& out, Fail& fail);

}  // namespace uht::creation::code
