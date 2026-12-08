// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

// What the GTA IV backend hooks and reads, found in a copy of the running
// image (`image` laid out as loaded at `base`), with no address of any build.
namespace uht::rage::iv {

// The primary vtable of an MSVC RTTI class (`name` as written in code, like
// "CViewportGame"), or nothing with `why` set when there is none or more than one.
std::optional<std::uintptr_t> FindVtable(const std::uint8_t* image, std::size_t size, std::uintptr_t base,
                                         const std::string& name, std::string& why);

// Where a class keeps its render viewport, read from the constructor of a class in
// the RTTI hierarchy of `vtable` (the game CViewport's, FindVtable). The root
// CViewport's constructor builds its render viewport first, as it sets its vtable:
//   lea ecx, [r + viewport]; mov dword [r], vtable; call
// (RVA 0x700949 in GTA IV 1.2.0.59, 0xb68c7 in Max Payne 3's Steam exe of
// 2026-11-11, both at +0x10). The hierarchy must be single, non-virtual
// inheritance, so the member the root builds sits at the same place in every
// class of it. Nothing, with `why` set, unless the constructors found agree on
// one offset of +4 or more and the root's (CViewport's) is among them.
std::optional<std::uint32_t> FindRenderViewport(const std::uint8_t* image, std::size_t size, std::uintptr_t base,
                                             std::uintptr_t vtable, std::string& why);

// The render viewport's camera setter (this, const Matrix34* camera), __thiscall: it
// copies the camera's four rows (three floats each) to this + camera, writes
// it as a 4x4 to this + camera + 0x100 through a call, and goes on to the view
// matrix and the frustum. Found by the copy, in one of two shapes, and the
// camera offset read from its stores (a multiple of 16, the copy's last store
// within an 8-bit displacement). GTA IV's copies through integer registers,
// and is found by its end: the last row's three load and store pairs, whose
// stores run camera + 0x30 to camera + 0x38 through one register, followed by
// lea r, [that register + camera + 0x100]; push r; call. Max Payne 3's copies
// through the x87 stack, fld [src + k]; fstp [dst + camera + k], and is found
// by its last three rows' nine pairs in a row (k from 0x10 to 0x38) followed
// by the call, with lea r, [dst + camera + 0x100] in the 0x30 bytes before
// them. Both games keep the camera at +0x40 (the copy's first store at RVA
// 0x319c3 in GTA IV 1.2.0.59, 0xaf0fe8 in Max Payne 3). The function start is the push ebp; mov ebp, esp
// the int3 padding leads into, at most 0x80 bytes before. Nothing, with `why`
// set, unless exactly one function has either shape.
struct CameraSetter {
    std::uintptr_t function = 0;
    std::uint32_t camera = 0;
};
std::optional<CameraSetter> FindCameraSetter(const std::uint8_t* image, std::size_t size, std::uintptr_t base,
                                             std::string& why);

// The HUD's reticle point (bool __thiscall(?, float* x, float* y)): asks the
// camera director for its active aim camera (kind 9) and copies the screen
// point the reticle sits at, 0 to 1 from the top left, from two floats of it.
// Found where it opens, after int3 padding:
//   mov ecx, [director]; push 0; push 9; call find; test eax, eax; je;
//   mov edx, [eax + x]; (six bytes); mov ecx, [eax + x + 4]
// Every call to it must sit in one function, the one it hands the point to
// (the HUD's crosshair update in 1.2.0.59, which lays out HUD_WEAPON_CROSSHAIR
// from it), or it is not taken: a getter the shot also read would put the aim
// on the head.
struct ReticlePoint {
    std::uintptr_t function = 0;
    std::uint32_t pointOffset = 0;  // where the aim camera keeps the point
    std::uintptr_t hud = 0;         // the one function calling it
};
std::optional<ReticlePoint> FindReticlePoint(const std::uint8_t* image, std::size_t size, std::uintptr_t base,
                                             std::string& why);

// Max Payne 3's crosshair: the UI layout that places an element in its parent,
// void __thiscall(UIElement*), one slot of the element's vtable (`vtable`, the
// UICrosshair class's, iv_discovery.h FindVtable). It sets the element's place
// across and down, 0 to 1 of the screen from the top left (0.5, 0.5 for the
// crosshair), through two of the element's virtual setters, each frame:
//   push ebx; mov ebx, ecx; mov eax, [ebx]; mov edx, [eax + d]; push esi;
//   push edi; call edx; cmp dword [eax + 8], 0; jne;
//   (the parent's place read, 45 bytes);
//   mov eax, [edi + across]; push ecx; mov ecx, ebx; fstp [esp]; call eax;
//   (the parent's down read, 14 bytes);
//   mov edx, [edi + down]; push ecx; mov ecx, ebx; fstp [esp]; call edx
// and each setter is movss xmm0, [esp + 4]; movss [ecx + field], xmm0; ret 4,
// the down field 4 bytes after the across one. The search checks the first
// seven instructions, mov edi, [ebx] and the two fetches by their opcodes,
// and the setters whole. Nothing, with `why` set,
// unless one slot of the vtable has that shape (rig run s10 of 2026-11-12: a
// write of the across field straight after the setter moved the drawn dot).
struct CrosshairLayout {
    std::uintptr_t layout = 0;
    std::uint32_t across = 0;  // the element's fields the setters write
    std::uint32_t down = 0;
};
std::optional<CrosshairLayout> FindCrosshairLayout(const std::uint8_t* image, std::size_t size, std::uintptr_t base,
                                                   std::uintptr_t vtable, std::string& why);

// The world's line test, bool __cdecl(const float* start, const float* end,
// CEntity* ignore, Result* results, std::uint32_t flags, int most): copies the
// segment, takes the ignored entity's physics instance by its kind (none when
// ignore is null), and runs the world probe with ecx = [probe owner], handing
// it flags from [ebp + 0x18] and most from [ebp + 0x1c]. Found by how that
// call's arguments begin:
//   mov ecx, [owner]; push 0; push [ebp + 0x1c]; push 7; push -1; push edx;
//   push eax
// Its start is the push ebp; mov ebp, esp the int3 padding leads into.
std::optional<std::uintptr_t> FindLineTest(const std::uint8_t* image, std::size_t size, std::uintptr_t base,
                                           std::string& why);

// One hit as a line test or probe writes it: its size, and where it keeps the
// physics instance it met (none when it met nothing) and the point it met it at.
struct HitLayout {
    static constexpr std::uint32_t kMostSize = 0x100;  // the room the backend keeps for one
    std::uint32_t size = 0;
    std::uint32_t instance = 0;
    std::uint32_t position = 0;
};

// The results of `lineTest` (FindLineTest), read from the code around the
// world probe it calls (the line test's first call, whose last two pushes are
// its fifth argument and a stack buffer for the results). Another caller of
// that probe clears a static array a result at a time before it calls the
// probe with that array: the clearing loop gives the array and its stride, the
// result size. After the call it walks the array a result at a time with esi,
// testing a pointer in each result for null; that pointer, read relative to
// the result it sits in, is the instance (RVA 0x653770 in GTA IV 1.2.0.59:
// size 0x60, instance +0). The position is
// FindHitPosition's, with the results the fourth argument.
std::optional<HitLayout> FindLineTestHits(const std::uint8_t* image, std::size_t size, std::uintptr_t base,
                                          std::uintptr_t lineTest, std::string& why);

// Where a hit `size` bytes long keeps the point it was met at, read off the
// callers of `fn`, which take the hits buffer as their argument `resultsArg`
// (0 for the last pushed) through lea r, [esp + d]; push r. A caller that
// measures from that point to another one shows where it is, in one of two
// ways after the call: it loads x, y and z from the hit at p, p + 4 and p + 8
// and subtracts the other point's from each, or it hands the hit's p and the
// other point to a distance function, one pushed and one in ecx, either way
// round. The distance function is recognised by its opening, which takes the
// x87 differences of the two points' three floats, and by an fsqrt before its
// ret 4.
// `fn` must end in a plain ret, its callers popping what they pushed.
// Every caller that shows one must show the same p. Each call is decoded with
// hde32 from the farthest start within 0x100 bytes that lands on it, and read
// for 0x100 bytes after it, straight through any jump, stopping at a ret.
// GTA IV 1.2.0.59's ped probe at RVA 0x57234c (inline, from the start) and
// Max Payne 3's at RVA 0x44e4fc (a distance from the end point) both read +0x10.
std::optional<std::uint32_t> FindHitPosition(const std::uint8_t* image, std::size_t size, std::uintptr_t base,
                                             std::uintptr_t fn, int resultsArg, std::uint32_t hitSize, std::string& why);

// Calling it: iv_game.h line_test.

// The local player's ped, CPed* __cdecl(): in a network game the player its
// index names, otherwise player 0's, through one call each. Found by the run
// 23 bytes into it:
//   test eax, eax; jle; mov ecx, [g]; push eax; call; test eax, eax; jne;
//   push 0; call
// in a function that opens with a call after int3 padding. The jne tells it
// from the getter beside it, which is the same up to there and has a je.
// Max Payne 3's is the one the player-by-index getter jumps to for index 0:
//   push esi; mov esi, [esp + 8]; test esi, esi; jne; pop esi; jmp getter
// where the getter reads the local player's info and its ped at +4:
//   mov eax, [g]; test eax, eax; je +4; mov eax, [eax + 4]; ret
std::optional<std::uintptr_t> FindPlayerPed(const std::uint8_t* image, std::size_t size, std::uintptr_t base,
                                            std::string& why);

// The follow camera's head look for the player (on CCamFollowPed,
// void __thiscall(cam, a, b, c), ret 0xc). It turns the
// player's head toward where the camera looks through the ped's IK manager:
//   push [hash]; addss; push name; lea ecx, [ped + ik]; movss; movss; call look
// look is the IK manager's look-at (name, hash, entity, ms, bone, const float* at,
// flags, blend in ms, blend out ms, priority), ret 0x28. The same function
// ends the look with push [hash]; lea ecx, [ped + ik]; push blend out; call
// abort, where abort is the IK manager's look abort (blend out ms, hash), ret 8.
// Before either it returns unless the camera's target (the ped at
// camera + target) is the player's. The function starts with push ebp;
// mov ebp, esp after int3 padding.
struct HeadLook {
    std::uintptr_t function = 0;
    std::uintptr_t look = 0;
    std::uintptr_t abort = 0;
    std::uint32_t target = 0;  // where the camera keeps the ped it follows
    std::uintptr_t hash = 0;  // where the look's id is kept
    std::uintptr_t name = 0;  // the look's name, for the game's debug output
    std::uint32_t ik = 0;     // the ped's IK manager
};
std::optional<HeadLook> FindHeadLook(const std::uint8_t* image, std::size_t size, std::uintptr_t base, std::string& why);

// Max Payne 3's ped head look (void __thiscall(CPed*)); the game has no follow
// camera head look of GTA IV's shape. Run in the ped's update, it may turn the
// ped's head toward another ped through the ped's IK manager, in two calls of
// one shape:
//   push 0xffd0 (the other ped's head); push ms; push eax (the other ped);
//   push 0 (no id); push name; lea ecx, [esi + ik]; call look
// look is the IK manager's look-at (name, id, entity, ms, bone, const float* at,
// flags, blend in ms, blend out ms, priority, chance, flag, arg), ret 0x34. A
// look of lower priority than the one running is refused, and one of equal or
// higher priority replaces it (RVA 0x5d091e in the Steam exe of
// 2026-11-11); this function's are priority 0. The function starts after the
// int3 padding before the calls, less than 0x200 bytes back, on a 16-byte
// boundary as the compiler lays functions out. Nothing, with `why`
// set, unless exactly two calls have the shape, both in one function, with one
// look and one ik.
struct PedLook {
    std::uintptr_t function = 0;
    std::uintptr_t look = 0;
    std::uintptr_t name = 0;  // the first call's name, for the game's debug output
    std::uint32_t ik = 0;     // the ped's IK manager
};
std::optional<PedLook> FindPedLook(const std::uint8_t* image, std::size_t size, std::uintptr_t base, std::string& why);

// The render viewport's perspective setter (this, vertical FOV in degrees, aspect, near, far),
// __thiscall, ret 0x10: it stores its four arguments at this + lens on, marks
// the projection as a perspective one and rebuilds it. Found where it opens,
// after int3 padding, GTA IV's with push ecx first, Max Payne 3's without: four
// movss pairs that copy each argument from the stack into the lens, the next
// 4 bytes on each time, then a byte flag set to 1, the call to the rebuild and
// ret 0x10 (after pop ecx where it pushed). The first argument sits at
// [esp + 8] after the push, else [esp + 4]. GTA IV 1.2.0.59
// keeps the lens at +0x2b8 (RVA 0x31470), Max Payne 3 at +0x338 (RVA 0xaf1770).
// The rebuild (up to its ret, or the jmp it ends in, before int3 padding)
// writes the perspective entries of the render viewport's 4x4 projection through
// one register: the scales across (+0) and up (+0x14), the depth scale
// (+0x28), -1 (+0x2c) and the depth offset (+0x38). projection is the one
// 16-byte offset with all five, +0x1c0 in both games (RVA 0x315c9 on in GTA
// IV, 0xaf0c78 on in Max Payne 3, which also zeroes all sixteen first).
// Nothing, with `why` set, unless exactly one function has that shape and its
// rebuild one such offset.
struct Perspective {
    std::uintptr_t function = 0;
    std::uint32_t lens = 0;        // the vertical FOV, aspect, near and far, four floats
    std::uint32_t projection = 0;  // the 4x4 projection (camera_matrix.h ProjectionScale)
};
std::optional<Perspective> FindPerspective(const std::uint8_t* image, std::size_t size, std::uintptr_t base,
                                           std::string& why);

// The game's camera tree, read from the HUD's reticle point getter
// (FindReticlePoint's shape): `root` is where the root camera (a CCamFinal) is
// kept, and `find` the tree's search, CCam* __thiscall(CCam* from, int type,
// int skip), which returns the first camera of that type at or below `from`,
// or null.
struct CameraTree {
    std::uintptr_t root = 0;
    std::uintptr_t find = 0;
};
std::optional<CameraTree> FindCameraTree(const std::uint8_t* image, std::size_t size, std::uintptr_t base,
                                         std::string& why);

// How a camera picks the child whose frame it takes, read from CCam's child
// update (RVA 0x25ca00 in 1.2.0.59). It walks from the last child back to the
// first through `previousSibling` and takes the frame of the first one whose
// `flags` byte has 0x4 (the child is updated) and 0x8 (its frame goes up) set
// and 0x2 clear. The search matches the update from its call to the last child
// helper to the end of the loop. `flags` is read from the loop's test of 0x4,
// and must be the byte it then loads to test 0x8 and 0x2; `previousSibling` is
// read from the load that steps the loop to the next child back.
// `firstChild` is read from the last child helper's first load from the
// camera, and `nextSibling` from its load from a child that is then tested for
// null. `typeSlot`, the camera type getter's byte offset in the vtable, is read
// from the virtual call the tree's search `find` makes on its own camera as it
// starts.
// The game has the same pick as a function of its own (RVA 0x67c940).
// CCamFinal keeps a CCamCutscene and a CCamScript among its children from the
// start, so a type's being in the tree does not say the game draws it.
struct CameraLinks {
    std::uint32_t firstChild = 0;
    std::uint32_t nextSibling = 0;
    std::uint32_t previousSibling = 0;
    std::uint32_t flags = 0;
    std::uint32_t typeSlot = 0;
};
std::optional<CameraLinks> FindCameraLinks(const std::uint8_t* image, std::size_t size, std::uintptr_t base,
                                           std::uintptr_t find, std::string& why);

// The ped's bone matrix getter, __thiscall(CPed*, float* out, int tag), ret 8:
// the bone's world matrix as four rows (right, forward, up, position) of four
// floats. Read from the handler of the native that reads a ped bone's world
// position (`handler`, as the native table gives it). The handler passes its
// context to the native's implementation, which reads the ped from its handle
// and then, once in its first 0x80 bytes, calls the getter with the ped in ecx,
// a stack buffer for the matrix and the bone tag pushed before it. Max Payne
// 3's handler loads the context first, and its implementation takes the tag
// from ecx and may store a float argument between the pushes and the call.
std::optional<std::uintptr_t> FindBoneMatrix(const std::uint8_t* image, std::size_t size, std::uintptr_t base,
                                             std::uintptr_t handler, std::string& why);

// Where an entity keeps the pointer to its world matrix (rows right, forward,
// up, position of four floats), read from the bone matrix getter (`getter`,
// FindBoneMatrix): for a ped with no skeleton it copies the ped's own matrix,
// loading the pointer at +matrix of the ped (once in its first 0x180 bytes; GTA IV's at RVA 0x5e7180 in 1.2.0.59). With
// a skeleton it copies the bone's matrix out of the array the skeleton keeps
// (+0x14 of it, 0x40 bytes a bone), which holds what the skeleton was last
// built to, not anything the entity has done since. A vehicle is taken to
// keep its matrix at the same offset, as GTA IV's peds and vehicles share the
// entity base class that holds it; only the ped's getter was read.
std::optional<std::uint32_t> FindEntityMatrix(const std::uint8_t* image, std::size_t size, std::uintptr_t base,
                                              std::uintptr_t getter, std::string& why);

// Max Payne 3's aim stance: how far the active aim camera has blended toward
// its aimed framing, 0 at the hip and 1 with right mouse held. Read from the
// handler of the native that says an aim camera is active (`handler`). The
// handler's test asks a getter for the camera manager, which returns a static
// object's address as an immediate, and a check on it reaches the manager's
// active camera, the pointer at +camera. The blend is the float the aim camera
// eases each update, toward 1 while aiming and toward 0 otherwise. The search
// finds the one function that makes both steps: each loads the float at
// [esi + blend], moves it a frame's share of the way to its target and stores
// it back, and the search checks those four loads and stores at the distances
// they sit apart.
// The function holding those steps has one caller, an update reached through
// one vtable slot, and only a camera with that vtable keeps the blend there.
struct AimBlend {
    std::uintptr_t manager = 0;
    std::uint32_t camera = 0;
    std::uint32_t blend = 0;
    std::uintptr_t vtable = 0;  // the aim camera class's
};
std::optional<AimBlend> FindAimBlend(const std::uint8_t* image, std::size_t size, std::uintptr_t base,
                                     std::uintptr_t handler, std::string& why);

// Where a ped says it is in a vehicle, read from the handler of the native that
// asks it (`handler`): the ped is in one when the byte at `flags` has `mask`
// set and the pointer at `vehicle` is not null, and then that pointer is it.
// GTA IV's handler reads the ped's handle through the context's +8 and Max
// Payne 3's through its +0xc, and each passes it to the native's
// implementation. The implementation calls for the ped from the handle, tests
// the byte at `flags` against `mask`, then compares the pointer at `vehicle`
// with 0, leaving after either fails. `flags` and `vehicle` are read from
// those two instructions' 32-bit offsets and `mask` from the test's immediate;
// in Max Payne 3 the ped is first checked for null.
struct InVehicle {
    std::uint32_t flags = 0;
    std::uint8_t mask = 0;
    std::uint32_t vehicle = 0;
};
std::optional<InVehicle> FindInVehicle(const std::uint8_t* image, std::size_t size, std::uintptr_t base,
                                       std::uintptr_t handler, std::string& why);

// Max Payne 3's world probe, which has no line test of GTA IV's shape. `core`
// is int __cdecl(Params*), the probe under every line-of-sight test, returning
// how many hits it wrote (iv_game.h line_test has the Params and the hit). It
// is found in the line-of-sight test that calls it, by the call's last three
// arguments: after push edx (the Params) come three stores into the outgoing
// arguments, the skipped instance, the byte 7 and the number of hits `most`,
// then the call. The backend asks for as many hits as it does.
// The same function turns the entity it skips into the physics instance the
// probe takes, which this reads too: it reads the entity's kind from a shifted
// and masked field, and for a ped takes its ragdoll instance when a flag bit
// is set and the ragdoll is there, else its ped instance; for a vehicle it
// asks a virtual function for the instance; anything else gives the entity's
// own instance field. The search reads the kind field, shift, mask, the ped and
// vehicle kinds, the flag bit, the ped and entity instance offsets and the
// vehicle's virtual slot from those instructions, checks the opcodes
// of the ones whose operands it reads, and checks where the vehicle branch
// lands. Since a ped's ragdoll instance is taken when the probe's flags have
// that bit, the backend's flags must not.
// The core is taken only where it opens with push ebp; mov ebp, esp after int3
// padding.
// Where the Params keep each part is read off the same function's build of
// them, every store to [esp + d] taken as Params + d - p, p from the
// lea edx, [esp + p] before the push (after it, d - 4 - p):
//   types, seven and most: the three stores after push edx above;
//   flags: the store of edx just before the lea;
//   skips and skipCount: the loop copying the skipped instances, which stores
//     each into an indexed slot of skips and runs while its index is below the
//     count at skipCount;
//   start and end: the eight movss stores into Params, two vec4s 0x10 apart,
//     start the first, as the core hands them on as its segment's two points;
//   one: the one byte store into Params;
//   results: the store of an array's address into Params, the array being one
//     the function clears before, a hit at a time, with a loop that writes
//     0xffff to a word at l, 0 to a dword at i and 0 to the word at the
//     pointer, and steps the pointer by the hit size to the array's end. The
//     pointer starts (end - array) % size past the array, which holds `most`
//     hits of `size`: instance and levelIndex are i and l from there.
// In Max Payne 3's Steam exe of 2026-11-11 (the test at RVA 0x2f5a70) that is
// results +0, skips +4, skipCount +0x84, flags +0x88, types +0x8c, seven +0x90,
// most +0x94, start +0xb0, end +0xc0, one +0xd0, hits 0x80 with the instance
// at +0 and levelIndex at +4. The hit's position is FindProbeHitPosition's.
struct ProbeParams {
    static constexpr std::uint32_t kRoom = 0x100;  // the room the backend keeps for them
    std::uint32_t results = 0;
    std::uint32_t skips = 0;
    std::uint32_t skipCount = 0;
    std::uint32_t flags = 0;
    std::uint32_t types = 0;  // -1, as CProbeDataStandard's constructor leaves it
    std::uint32_t seven = 0;  // the byte the line-of-sight test sets to 7
    std::uint32_t most = 0;
    std::uint32_t start = 0;
    std::uint32_t end = 0;
    std::uint32_t one = 0;    // 1, as CProbeDataStandard's constructor leaves it
};
struct Probe {
    static constexpr int kMostHits = 64;
    std::uintptr_t core = 0;
    ProbeParams params;
    HitLayout hit;                  // position 0 until FindProbeHitPosition sets it
    std::uint32_t hitLevelIndex = 0;  // 0xffff in a hit the probe left empty
    int most = 0;                // the hits the line-of-sight test asks for, at most kMostHits
    std::uint8_t ragdollFlags = 0;
    std::uint32_t kind = 0;      // where an entity keeps its kind
    std::uint8_t kindShift = 0;  // and how it is read: (that >> shift) & mask
    std::uint8_t kindMask = 0;
    std::uint8_t pedKind = 0;
    std::uint8_t vehicleKind = 0;
    std::uint32_t pedInst = 0;      // where a ped keeps its instance
    std::uint32_t vehicleInst = 0;  // the vtable slot, as a byte offset, of a vehicle's instance getter
    std::uint32_t entityInst = 0;   // where any other entity keeps its instance
};
std::optional<Probe> FindProbe(const std::uint8_t* image, std::size_t size, std::uintptr_t base, std::string& why);

// Where `probe`'s hits keep their position: FindHitPosition over the callers
// of every function that calls the core and ends in a plain ret, taking the
// hits as their second argument (Max Payne 3's sorted probe at RVA 0x2f6680 takes the request, the
// hits and how many).
std::optional<std::uint32_t> FindProbeHitPosition(const std::uint8_t* image, std::size_t size, std::uintptr_t base,
                                                  const Probe& probe, std::string& why);

// The player's on-foot move task (GTA IV's CTaskSimpleMovePlayer, `vtable` its
// vtable by RTTI) and what holding the player in the game's own strafe needs.
// One slot of the vtable is the task's update, bool __thiscall(task, CPed*),
// ret 4, which moves the player one of two ways, by a byte of the task that
// is cleared each update unless something asked for it since the last one:
//   cmp byte [ebx + asked], 0; jne; mov byte [ebx + strafes], 0;
//   cmp byte [ebx + strafes], 0; mov byte [ebx + asked], 0; push esi;
//   mov ecx, ebx; je; call strafe; jmp; call walk
// walk turns the ped to where the stick points and runs him that way. strafe
// (the way the game moves the player while he aims) does not turn him to the stick
// and splits the stick into ahead and aside along his body. From strafe:
//   push 1; mov ecx, edi; call thunk         (in its first 0x40 bytes)
//   mov ecx, [ecx + blender]; jmp set        (thunk: void __thiscall(CPed*, bool),
//                                             ret 4, the blender's strafing on or off)
//   mov al, [esp + 4]; mov edx, [ecx + flags]; test al, al; je; test dl, strafing
//                                            (set: the blender's flags and the bit)
//   mov eax, [edi + matrix]; movss xmm3, [esp + n]; movss xmm0, [eax];
//   mulss xmm0, [esp + m]                    (the ped's matrix, for his axes)
//   call ratios; (up to 0x30 bytes); sqrtps xmm0, xmm0; comiss xmm1, xmm0;
//   movss [eax + ratio], xmm0                (how fast the stick asks to go, 0 to 3)
//   movss xmm0, [esp + 8]; mov eax, [ecx]; movss [ecx + aside], xmm0;
//   movss xmm0, [esp + 4]; movss [ecx + ahead], xmm0; call [eax + n]
//                                            (in ratios: the blender's two ratios)
// and a call to the ped's desired heading setter, whose whole body is
//   movss xmm0, [esp + 4]; movss [ecx + desiredHeading], xmm0; ret 4
// strafe is read up to its first ret that an int3 follows. Nothing, with
// `why` set, unless one slot has the update's shape, the thunk, its setter,
// the matrix and the ratios are each found once, and every such heading
// setter strafe calls writes one field.
struct MoveTask {
    std::uintptr_t update = 0;
    std::uint32_t strafes = 0;         // the task's byte: move as a strafe this update
    std::uint32_t asked = 0;           // the task's byte: strafes was set since the last update
    std::uint32_t ratio = 0;           // the task's float: how fast the stick asks to go
    std::uintptr_t setStrafing = 0;
    std::uint32_t blender = 0;         // the ped's move blender
    std::uint32_t flags = 0;           // the blender's flags
    std::uint8_t strafing = 0;         // and the bit of them that says it strafes
    std::uint32_t matrix = 0;          // the ped's pointer to its matrix
    std::uint32_t aside = 0;           // the blender's floats: the ratio asked for sideways
    std::uint32_t ahead = 0;           // and ahead
    std::uint32_t desiredHeading = 0;  // the ped's float: the heading it turns to, radians
};
std::optional<MoveTask> FindMoveTask(const std::uint8_t* image, std::size_t size, std::uintptr_t base,
                                     std::uintptr_t vtable, std::string& why);

// The camera that follows the player on foot (GTA IV's CCamFollowPed, `vtable`
// its vtable by RTTI). One of its virtual functions is its update, bool
// __thiscall(camera), which takes the camera's new direction from the line
// between where it stood after its last update and the player's pivot now:
//   subss xmm0, [esi + position + 8]; movss xmm2, [esp + n];
//   movss xmm1, [esp + m]; subss xmm2, [esi + position];
//   subss xmm1, [esi + position + 4]
// Each function is read up to its first ret that an int3 follows, or to where
// another function of the vtable begins. Nothing, with `why` set, unless one
// function of the vtable has that shape once and ends in a ret that takes
// nothing off the stack.
struct FollowCamera {
    std::uintptr_t update = 0;
    std::uint32_t position = 0;  // the camera's three floats: where it stood after its last update
};
std::optional<FollowCamera> FindFollowCamera(const std::uint8_t* image, std::size_t size, std::uintptr_t base,
                                             std::uintptr_t vtable, std::string& why);

}  // namespace uht::rage::iv
