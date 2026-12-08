// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

// What the backend reads from the game's own code when it starts, by the
// class names the engine's RTTI carries and the shapes of the code they point
// to; nothing is pinned to a build. It runs on the image as the game has
// loaded it.
namespace uht::dawn::found {

// A PE image laid out at its RVAs. `pointerBase` is what its absolute
// pointers are relative to: the load address in the game.
struct Image {
    const std::uint8_t* base = nullptr;
    std::size_t size = 0;
    std::uint64_t pointerBase = 0;

    bool Has(std::uint64_t rva, std::uint64_t len) const { return rva + len <= size && rva + len >= rva; }
};

// The primary vtable (complete object locator offset 0) of the class whose
// type descriptor names `mangled` (".?AVZRenderGraphNodeCamera@@"), as an
// RVA, or the reason there is none or more than one.
std::optional<std::uint32_t> FindVtable(const Image& img, const std::string& mangled, std::string& why);

// The render graph's camera node. Each frame the game writes the camera's
// world transform into the node, at +`matrix` as twelve floats (the camera's
// three axes, then its position). The node's render call, slot `slot` of its
// vtable, reads them first of everything the frame takes from them; the
// world's pipeline camera reads them again after it. The call is the vtable
// slot whose code keeps `this` in a register and reads three 16-byte rows
// from it 0x10 apart before anything else of `this`. Its first call copies
// the node's projection, a 4x4 at +`projection`, whose [1][1] is
// 1 / tan(vertical FOV / 2): the call's first loads through its `this` are
// four movaps 0x10 apart.
struct CameraNode {
    std::uint32_t vtable = 0;  // RVA
    int slot = 0;
    std::int32_t matrix = 0;
    std::int32_t projection = 0;
};

// The game state manager keeps one bit per game state that is entered: each
// ZGameState_* class's enter call sets its bit and its exit call clears it, in
// a bit array at +`array` of the state's context, read through the pointer
// there unless the dword at +`array`+`inlineAt` has bit `inlineBit` set, when
// the bits sit at +`array` itself (the test every enter and exit call makes).
// The context is the one ZGameStateContext object in the image, at RVA
// `context`.
struct StateBit {
    int byte = 0;
    std::uint8_t mask = 0;
};

struct States {
    std::uint32_t contextVtable = 0;
    // 0 while the game has not built its state manager yet (its launcher is
    // up): FindStateContext looks again.
    std::uint32_t context = 0;
    std::int32_t array = 0;
    std::int32_t inlineAt = 0;
    std::uint32_t inlineBit = 0;
    StateBit play, playerCam, pause, dead, loading;
};

// How many bytes of DisplayInfo the backend hands GetDisplayInfo and
// SetDisplayInfo; the fields-set word must fall inside them.
inline constexpr std::int32_t kDisplayInfoBytes = 0x200;

// The HUD's crosshair, a Scaleform movie clip. ZUIElement_Reticle's update,
// slot `update` of its vtable, runs each frame the HUD is up: it is the slot
// ZUIElement leaves as a bare `ret` that the reticle and the most other
// ZUIElement_* classes fill in. The reticle keeps the clip that holds the
// crosshair ("reticleContainer_mc") as a shared pointer at +`container`, set
// where the code names that clip. The clip is a flash::gfx::ZDisplayObject
// wrapper: its GFx value is at +`value`, and the value's object interface and
// data at +`valueInterface` and +`valueData`. ZDisplayObject's accessors read
// and write the clip's place through the interface's GetDisplayInfo and
// SetDisplayInfo (RVAs `getInfo`, `setInfo`), called as (interface, data,
// info), where info is Scaleform's DisplayInfo: x, y, rotation, x scale and
// y scale (percent) as doubles at +`infoX`, +`infoY`, +`infoRotation`,
// +`infoXScale` and +`infoYScale`, flagged set by bits 0 to 4 of the word at
// +`infoFlags`, as SetDisplayInfo reads them (`infoKnown`; else `infoWhy`,
// and the update is still the HUD's sign of life, but nothing is placed). ZDisplayObject's
// localToGlobal (RVA `localToGlobal`, the code naming "localToGlobal") maps a
// point in the clip's own space onto the HUD's stage in place, called as
// (wrapper, float* x, float* y) and returning whether it ran; the movie the
// clip is in is at +`movieRoot` in the value's object interface, as that code
// reaches it.
struct Reticle {
    std::uint32_t vtable = 0;
    int update = 0;
    std::int32_t container = 0;
    std::int32_t value = 0, valueInterface = 0, valueData = 0;
    std::uint32_t getInfo = 0, setInfo = 0;
    std::int32_t infoFlags = 0;
    std::int32_t infoX = 0, infoY = 0, infoRotation = 0, infoXScale = 0, infoYScale = 0;
    bool infoKnown = false;
    std::string infoWhy;
    std::uint32_t localToGlobal = 0;
    std::int32_t movieRoot = 0;
};

// Where a Scaleform movie keeps its view, read off the movie's vtable: its
// viewport at +`viewport` (the target's width and height, then the viewport's
// left, top, width and height, as ints; GetViewport, the slot that copies
// them out), and the part of the stage the viewport shows at +`visible`
// (left, top, right and bottom as floats, `visibleScale` stage units each;
// GetVisibleFrameRect, the slot that scales them out).
struct MovieView {
    std::int32_t viewport = 0, visible = 0;
    float visibleScale = 0;
};

// The view of the movie whose vtable is at RVA `vtable`.
std::optional<MovieView> FindMovieView(const Image& img, std::uint32_t vtable, std::string& why);

// Fills in `r.localToGlobal` and `r.movieRoot` (Reticle) for a reticle whose
// clip's value is reached as `r.value` and `r.valueInterface`; false, with
// `why`, when the code is not as described there.
bool FindLocalToGlobal(const Image& img, Reticle& r, std::string& why);

// The player's sights. An armed character's state machine keeps one object
// for the stance the character is in, and the object's class is that stance:
// TCharacterState<GoingToIronSight@Stance@Armed> while the sights come up and
// TCharacterState<IronSight@Stance@Armed> while they are up (vtable RVAs
// `goingToIronSight`, `ironSight`). Every character's states reach their
// character the same way, [[[state + context] + data] + character]; the
// player's character is a ZPlayerCharacter (primary vtable `player`), every
// other one is not. `slots` are the slots of either stance's vtable whose code
// starts down that chain, as (vtable, slot): in v1.19 IronSight's entry and
// exit and GoingToIronSight's exit and per-frame update.
struct Sights {
    std::uint32_t ironSight = 0, goingToIronSight = 0, player = 0;
    std::vector<std::pair<std::uint32_t, int>> slots;
    std::int32_t context = 0, data = 0, character = 0;
};

// The engine's ray query: ZCollisionManager's vtable (RVA `vtable`), the slot
// of it that turns a collision layer into its mask (`layerMask`: 1 << layer),
// the one static ZCollisionManager object (RVA `manager`) and the slot the
// game's code calls on it most often right after asking for a mask
// (`closestHit`): the closest hit along a line, called as (manager, input,
// output).
// The word the game's code stores in a closest-hit query's pair of flag
// bytes (0 then 1), which is also how the flags' place is found.
inline constexpr std::uint16_t kQueryFlagsWord = 0x100;

// How the game fills in a closest-hit query and reads its answer, read off
// its own calls of it. The input: where the callers store the mask the layer
// mask slot hands back (`mask`), the pair of flag bytes the callers, or the
// input's constructor they call, store as kQueryFlagsWord (`flags`), and the
// line's two ends, the two 16-byte rows the closest hit reads first (`ends`,
// the second 0x10 after it). The output: where the output's reset, the
// closest hit's first call, made on its output, stores the fraction of the
// line run as 1 (`fraction`) and the end of the output's list of hits as -1
// (`listEnd`); the word whose bit `listInline` says the list is the output's
// own inline one (`listWord`) and the list's pointer (`list`), which the
// callers test, in that order, after the call to free a list the query
// allocated; the reference to what was hit that the query leaves the caller
// (`owned`) and the function the callers let go of it with, called as
// (&reference, reference) (RVA `release`); and the surface's normal, the
// 16-byte field a caller dots with the up axis (`normal`), when a call does
// (else `normalWhy`).
struct QueryLayout {
    std::int32_t mask = 0, flags = 0, ends = 0;
    std::int32_t fraction = 0, listEnd = 0, list = 0, listWord = 0;
    std::uint32_t listInline = 0;
    std::int32_t owned = 0;
    std::uint32_t release = 0;
    std::optional<std::int32_t> normal;
    std::string normalWhy;
};

// The room the backend gives the query's input and output; every field above,
// and everything the output's reset clears, must fall inside it.
inline constexpr std::int32_t kQueryInputBytes = 0x80, kQueryOutputBytes = 0x100;

struct Rays {
    std::uint32_t vtable = 0;
    int layerMask = 0;
    // 0 until the game has built its collision manager (not yet while its
    // launcher is up): FindCollisionManager looks again.
    std::uint32_t manager = 0;
    int closestHit = 0;
    // The game's calls of the closest hit through the manager, which
    // FindQueryLayout reads the layout off.
    std::vector<std::uint32_t> closestHitCalls;
    QueryLayout layout;
};

struct Found {
    std::optional<CameraNode> cameraNode;
    std::string cameraNodeWhy;
    // The projection the first-person pass (the player's weapon) is drawn
    // with, a 4x4 at this offset in the camera node: ZRenderPipelineCamera
    // hands the node to a function that copies out the node's projection rows
    // and then this one's.
    std::optional<std::int32_t> firstPersonProjection;
    std::string firstPersonProjectionWhy;
    std::optional<States> states;
    std::string statesWhy;
    std::optional<Reticle> reticle;
    std::string reticleWhy;
    std::optional<Sights> sights;
    std::string sightsWhy;
    std::optional<Rays> rays;
    std::string raysWhy;
};

Found Discover(const Image& img);

// Finds the one ZGameStateContext object in the image into `st.context`,
// leaving it 0 when there is none yet; false, with `why`, when there are
// several.
bool FindStateContext(const Image& img, States& st, std::string& why);

// Finds the one ZCollisionManager object and the slot the game calls on it
// most often after a mask into `r.manager` and `r.closestHit`, leaving
// `r.manager` 0 while the game has not built the manager, or nothing points
// to it yet; false, with `why`, when there are several or no slot stands out.
bool FindCollisionManager(const Image& img, Rays& r, std::string& why);

// Fills in `r.layout` from the game's calls in `r.closestHitCalls` (set by
// FindCollisionManager once the manager is built); false, with `why`, when
// the calls do not agree on a field or name it too seldom, or a field falls
// outside the room the backend gives the query.
bool FindQueryLayout(const Image& img, Rays& r, std::string& why);

// The RVA of slot `slot`'s function in the vtable at `vtable`, or 0 when the
// slot is not a pointer into the image.
std::uint32_t SlotTarget(const Image& img, std::uint32_t vtable, int slot);

}  // namespace uht::dawn::found
