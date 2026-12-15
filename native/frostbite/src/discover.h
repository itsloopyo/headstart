// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include <cameraunlock/memory/x86_decode.h>

// What the backend needs from a Frostbite exe, read from its own code at load,
// with no per-build addresses.
//
// Each frame the render queues its views, and one function fills a render view
// slot from each request: (slot, view id, context, description, cull block,
// view block). The two blocks are camera-to-world transforms, row-major, rows
// right, up, back and eye, each kept twice (+0 and +64), and the slot builds
// its view, projection and frustum from them. The loop that queues the views
// stores the name "UnknownView" into the slot just before the call, and hands
// the blocks over as the fifth and sixth arguments, each a lea off the request
// node; the distance between the two leas is a block's size. The setup hands
// the view block to a copy that first tests it against the slot's: the first
// transform's rows and the field past both transforms, so the second
// transform starts where the first one's rows end. The description's
// vertical FOV, in radians, is what the slot's FOV setter is handed first in
// that function; the setter is the one it also calls on the slot's second
// view, a lea away.
//
// The game clock is the float the statistics code reads beside
// "impossibleCompletionTime" (seconds played): it runs in play and holds still
// in menus, while paused and while loading.
namespace uht::frostbite::found {

// A PE image laid out as the loader maps it: headers at 0, each section at its RVA. Sections are told
// apart by their flags, not their names.
class Image {
public:
    // `pointersAt` is the address the image's absolute pointers count from: where it was loaded, or for a file mapped
    // without its relocations, its preferred base.
    Image(const std::uint8_t* base, std::size_t size, std::uint64_t pointersAt);

    bool Has(std::uint64_t rva, std::uint64_t len) const { return rva + len <= size_ && rva + len >= rva; }
    std::uint64_t PointersAt() const { return pointersAt_; }
    // The image's bytes at `rva`, which the caller has checked with Has.
    const std::uint8_t* At(std::uint32_t rva) const { return base_ + rva; }
    // Every RVA in the read-only data where `text` occurs whole: a NUL before it and one after.
    std::vector<std::uint32_t> FindString(const char* text) const;
    // The instructions in the code whose RIP-relative operand names `target`, inside the functions the
    // exception directory lists.
    std::vector<std::uint32_t> RipRefs(std::uint32_t target) const;
    // The rel32 calls in the code to `target`.
    std::vector<std::uint32_t> CallsTo(std::uint32_t target) const;
    // Every RVA in the code where the `n` bytes at `bytes` occur.
    std::vector<std::uint32_t> FindInCode(const std::uint8_t* bytes, std::size_t n) const;
    bool InWritableData(std::uint32_t rva) const;
    // Every 8-byte aligned RVA in the data sections holding a pointer to `rva`.
    std::vector<std::uint32_t> PointersTo(std::uint32_t rva) const;
    // Every stub in the code that returns `rva`, `lea rax, [rva]; ret`, as a class's type getter does.
    std::vector<std::uint32_t> StubsReturning(std::uint32_t rva) const;
    // Every `lea rax, [rva]` in the code, a function the exception directory does not list (one that keeps no stack)
    // among them.
    std::vector<std::uint32_t> LeasOfRax(std::uint32_t rva) const;
    // Every `lea reg, [any register + disp]` in the code, with a four-byte displacement.
    std::vector<std::uint32_t> LeasFrom(std::uint32_t disp, int reg) const;
    // [begin, end) of the exception directory's entry holding `rva`.
    std::optional<std::pair<std::uint32_t, std::uint32_t>> PartOf(std::uint32_t rva) const;
    // [begin, end) of the function that starts at `rva`: its own entry and the entries right after it that chain back
    // to it, which hold the code the compiler moved out of line. Nothing when no entry starts at `rva`.
    std::optional<std::pair<std::uint32_t, std::uint32_t>> FunctionAt(std::uint32_t rva) const;
    std::optional<cameraunlock::memory::Insn> Decode(std::uint32_t rva) const;
    // The instructions from `begin` up to `end`, stopping early at one that does not decode.
    std::vector<cameraunlock::memory::Insn> DecodeRange(std::uint32_t begin, std::uint32_t end) const;

private:
    using Range = std::pair<std::uint32_t, std::uint32_t>;
    static bool In(const std::vector<Range>& ranges, std::uint32_t rva);

    const std::uint8_t* base_;
    std::size_t size_;
    std::uint64_t pointersAt_;
    // Executable and not writable; initialised read-only data; writable data that is not executable.
    std::vector<Range> code_, rdata_, data_;
    Range pdata_{};
};

struct Found {
    std::uint32_t queueCall = 0;     // the queue loop's call to the view setup
    std::uint32_t setupView = 0;     // (slot, view id, context, description, cull block, view block)
    std::uint32_t blockBytes = 0;    // the size of one cull or view block
    std::uint32_t secondTransform = 0;  // where a block's second transform starts
    std::uint32_t descFovY = 0;      // the description's vertical FOV, radians
    std::uint32_t fovSetter = 0;     // the slot's FOV setter, (slot, radians)
    std::uint32_t clock = 0;         // the game clock, float seconds
    std::uint32_t setupCallers = 0;  // rel32 calls to the view setup in the code, the queue loop's among them
};

// Throws, saying which step failed and why, when anything is missing or ambiguous.
Found Discover(const Image& image);

// The loop that queues the views, (views, the frame's times), and the one place that calls it. The times are the
// frame's clock: in Dead Space (Steam build 10602756) the frame's lengths and clocks as doubles from +0, the frame's
// number at +30, the simulation's tick at +40 and the fraction from the tick before to it at +50, read in the running
// game (2026-12-15), where the fraction climbs from 0 to 1 thirty times a second and the tick steps as it starts over.
struct QueueLoop {
    std::uint32_t start = 0;
    std::uint32_t call = 0;
};
inline constexpr std::uint32_t kTimesTick = 0x40;
inline constexpr std::uint32_t kTimesFraction = 0x50;

// `queueCall` is the loop's call to the view setup. Throws when the loop's start or its one caller is not found.
QueueLoop DiscoverQueueLoop(const Image& image, std::uint32_t queueCall);

// The global counting the simulation's ticks: the client's message manager is one static object, which counts its updates,
// one a tick. Its constructor names its queue "MessageManagerQueue" and then zeroes the count, its first 32-bit store to
// the object; the static object is the one a caller hands it by lea rcx, [rip + object] right before the call. In Dead
// Space (Steam build 10602756) the constructor is +11974D0, the object +5383130 and the count at +70 of it, and its
// update (+119AD00) adds one. Read in the running game (2026-12-15) it is the frame's own tick (QueueLoop), or up to three
// more where the simulation has run ahead of the frame drawn, and the head bone's pose is the one of the tick counted.
// Throws, saying which step failed, when the code does not read as above.
std::uint32_t DiscoverTickCount(const Image& image);

// Where the description holds the view's near and far planes, in metres. The view setup loads each from the
// description into a register and hands it, from that register, to a setter on the slot that only stores xmm1 to one
// field (ucomiss xmm1, [rcx + field]; a branch; an or of the slot's flags; movss [rcx + field], xmm1; ret). The near
// plane is handed first; on the path where the description gives no far plane, the setup adds the near plane into the
// far one (addss far, near). A value of 0 or less leaves the plane to the game's settings. Dead Space 1.0 loads them
// from +C0 and +D8 and hands them to +2298710 and +22985D0.
struct Planes {
    std::uint32_t descNear = 0;
    std::uint32_t descFar = 0;
};

// Throws, saying which step failed, when the view setup at `setupView` does not read as above.
Planes DiscoverPlanes(const Image& image, std::uint32_t setupView);

// The head bone's name hash, as the game's head bone getter asks for it (GameplayBones_HeadBone, a string in the
// exe). The class names below are the exe's own type info strings.
inline constexpr std::uint32_t kHeadBoneHash = 0xFB48630B;

// What first person reads: the local player's character and its head bone.
//
// The game finds its first player as `context` (a pointer global) + `players`, the player manager, handed with
// player index 0 to `findPlayer`; the player, moved by the int globals `shiftAdd` less `shiftSub`, is handed to
// `character`, which returns the player's ClientCharacterEntity or null. Dead Space 1.0 does this at 4 call sites;
// the finder places each by the shift (a subtract and an add right before the call to `character`) and reads the
// globals, the manager's offset and the two callees off the instructions before it.
//
// The head bone getter is the code that asks for kHeadBoneHash: `bone`(animatable + `boneBase`, hash, matrix out,
// flag) on a ClientAntAnimatableEntity, the class whose ClassInfo `animatable` is. Its callers check an entity is
// one by its ClassInfo (vtable slot 0 returns it, as lea rax, [ClassInfo]; ret) and the chain of supers at + `super`,
// which they walk (mov rbx, [rbx + super] in the loop that compares each class with the animatable's).
struct Player {
    std::uint32_t context = 0;
    std::uint32_t players = 0;
    std::uint32_t findPlayer = 0;
    std::uint32_t shiftAdd = 0, shiftSub = 0;
    std::uint32_t character = 0;
    std::uint32_t bone = 0;
    std::uint32_t boneBase = 0;
    std::uint32_t animatable = 0;
    std::uint32_t super = 0;
};

// Throws, saying which step failed, when the code does not read as above.
Player DiscoverPlayer(const Image& image);

// The two fades that make an entity see-through as the game's camera comes close, each at the conditional jump that
// keeps it opaque when nothing is near; first person turns each into a plain jump while the frame is drawn from the
// eye, which the game's camera behind the player would otherwise fade the player for. The code is every entity's,
// so nothing near the game's camera fades while first person draws from the eye. Each is found in its class's
// per-frame update, the one function in the class's table of virtual functions with one short conditional jump to
// code that takes opacity 1.0 and a test of whether the opacity it settles on is 1.0 (subss, andps, comiss, setbe).
// The class is found by its name in the game's type info: the name's string, the type data pointing at it, the
// ClassInfo registered with that data, and the table whose slot 0 is the stub returning the ClassInfo. Read off Dead
// Space 1.0:
//   chimera: ClientChimeraOpacityComponent's update (vtable slot 39, +FF8000), jb at +FF8056 taken while its camera
//     distance is below 0 (no hit), to opacity 1.0;
//   decorator: EntityOpacityCameraChimeraDecorator's update (vtable slot 9, +B4D220), je at +B4D290 taken when its
//     sweep from the camera hits nothing of its entity, to opacity 1.0.
struct Fades {
    std::uint32_t chimera = 0;
    std::uint32_t decorator = 0;
};

// Throws, saying which one, when either update does not read as above.
Fades DiscoverFades(const Image& image);

// Where every light the renderer draws is handed its world transform. The renderer keeps its lights behind a light
// manager, an object the pointer global `manager` holds, and a light's transform reaches it through one function of
// the manager's table of virtual functions, at byte `slot`: (manager, light handle, transform), the transform four
// rows of four floats, the fourth row the light's place. A light entity's transform setter is a two-instruction stub,
// add rcx, <its handle's offset>; jmp to a thunk that loads the manager and jumps through that slot:
//   mov r9, rcx; mov r8, rdx; mov rcx, [rip + manager]; mov edx, [r9]; mov rax, [rcx]; jmp [rax + slot]
// It is found in PbrSpotLightEntity's table, where it is the one slot of that shape (slot 26, +2D970A0, in Dead
// Space 1.0, shared by every LocalLightEntity class). The thunk (+299C830) is the only code that calls that slot,
// and the ECS lights call it too, each with a transform built from the light's turn, scale and place (+1592A80).
// The manager's own function there (+2AC91E0 in the table at +4634B78) splits the handle into a kind, the top three
// bits, and an index, and hands the transform on to the light of that kind and index.
struct LightSetter {
    std::uint32_t manager = 0;
    std::uint32_t slot = 0;
};

// Throws, saying which step failed, when the code does not read as above.
LightSetter DiscoverLightSetter(const Image& image);

// Whether the function at `rva` opens by splitting a light handle as the light manager's transform setter does:
// within its first instructions, shr eax, n and and edx, 2^n - 1, in either order: the handle's top 32 - n bits are its kind and the rest
// its index. A function in the manager's slot that does not is not hooked: a renderer with no lights fills its table
// with an empty return shared by thousands of slots.
bool SplitsLightHandle(const Image& image, std::uint32_t rva);

// How a light hangs from another transform. Lights keep their transforms in a store, an object the pointer global
// `store` holds, and a light hung from a parent keeps a transform relative to it: the game then moves the parent and
// never sets the light again. Dead Space's flashlight beam is such a light, made when the gun is raised (rig run r7,
// 2026-12-15: turning its parent turned the beam on the wall, and turning the light at the muzzle did not).
// The light manager's transform setter ends by jumping to a thunk of the shape LightSetter describes, which loads the
// store and jumps through its transform setter at byte `set`: (store, transform handle, transform).
// The manager's function in slot `create`, (manager, description) returning the light's handle, makes a light. Unless
// the description brings a transform, as an effect's light does, it makes one through a function that calls the store's slot `createTransform` and keeps the handle
// that returns: mov rcx, [rip + store]; ...; call [rax + createTransform]; ...; mov [reg], eax. It then hangs the light
// from the parent its description names, when there is one, by a thunk to the store's slot `setParent`, (store,
// transform handle, parent's handle by pointer), which is also how the game hangs any other transform:
//   cmp dword [desc + n], 0; lea rdx, [desc + n]; je; lea rcx, [light's transform]; call thunk
// The manager's slot `transformOf`, (manager, light handle), returns where the light's transform handle is kept: it
// splits the light's handle as the transform setter does and returns the light plus the offset that setter takes the
// transform handle from: add rax, n; add rsp, m; ret.
// In Dead Space (Steam build 10602756) the store is at +56B5B20, set +38, create +10, transformOf +60, setParent +58
// and createTransform +20.
struct LightStore {
    std::uint32_t store = 0;
    std::uint32_t set = 0;
    std::uint32_t create = 0;
    std::uint32_t transformOf = 0;
    std::uint32_t setParent = 0;
    std::uint32_t createTransform = 0;
};

// `managerTable` is the light manager's table of virtual functions and `setter` its transform setter, both read in the
// running game. Throws, saying which step failed, when the code does not read as above.
LightStore DiscoverLightStore(const Image& image, std::uint32_t managerTable, std::uint32_t setter);

// The game's own line cast through its world, as its code casts one: the class GameWorldRayCaster, an object of three
// words, its table of virtual functions, a 0 and the world's query manager, whose slot `kCastSlot` is
// (caster, name, 1, from, to, hit out, flags, exclusions) returning whether it met anything.
// Its constructor, (caster, manager), writes just those three words:
//   lea rax, [rip + table]; mov dword [rcx + 8], 0; mov [rcx], rax; mov rax, rcx; mov [rcx + 10], rdx; ret
// and where the game makes one it takes the manager from a getter called right before. The game world's own constructor
// asks the same getter, keeps the answer at `manager` of itself and writes itself into the table of worlds at `worlds`,
// the client's first:
//   call getter; ...; mov [world + manager], rax; ...; lea rcx, [rip + worlds]; ...; mov [rcx + rax * 8], world
// In Dead Space (Steam build 10602756) the table is +44A7C50, the worlds +557C4A0 and the manager at +48.
// Flag 1 has the cast pass the player's own body by, and without it the cast stops at it: rig run g1 (2026-12-15) cast
// both ways from Isaac's head and from the camera through him.
// The cast does not check that the manager has a physics scene to look in, so the backend asks first, the way the cast
// itself does: its query, called after it loads the manager, starts with `mov ecx, [manager + sceneIndex]; call scene`,
// and `scene` answers 0 for an index with none. Here those are +18 and +20FA410.
struct Caster {
    std::uint32_t table = 0;
    std::uint32_t worlds = 0;
    std::uint32_t manager = 0;
    std::uint32_t scene = 0;
    std::uint32_t sceneIndex = 0;
};
inline constexpr std::uint32_t kCastSlot = 3;
inline constexpr std::uint32_t kCastPassesPlayer = 1;
// Where the hit keeps what was met: the surface's normal, three floats, and how far along the line it is, 0 to 1.
inline constexpr std::uint32_t kHitNormal = 0x10;
inline constexpr std::uint32_t kHitFraction = 0x54;

// Throws, saying which step failed, when the code does not read as above.
Caster DiscoverCaster(const Image& image);

// Whether a character is alive, the way the game's own "is alive" condition asks it (BoolProvider_IsAlive): the one
// function that looks an entity up for both its client and its server health component, and answers with one of that
// component's virtual functions:
//   lea rdx, [ClientCharacterHealthComponent's ClassInfo]; mov rcx, entity; call find; test rax, rax; ...;
//   lea rdx, [ServerCharacterHealthComponent's ClassInfo]; mov rcx, entity; call find; ...; jmp [rdx + slot]
// In Dead Space (Steam build 10602756) the function is +1240910, find +172A3B0 and the slot +228.
// `find` starts by loading the entity's list of components, at `parts`, and checks nothing: the list holds its length in
// a byte at kPartCount and its entries, kPartBytes each, from kParts.
struct Alive {
    std::uint32_t find = 0;
    std::uint32_t health = 0;  // ClientCharacterHealthComponent's ClassInfo
    std::uint32_t slot = 0;
    std::uint32_t parts = 0;
};
inline constexpr std::uint32_t kPartCount = 8;
inline constexpr std::uint32_t kParts = 0x10;
inline constexpr std::uint32_t kPartBytes = 0x20;

// Throws, saying which step failed, when the code does not read as above.
Alive DiscoverAlive(const Image& image);

// The name's hash, the number the game knows an input action by: h = h * 33 ^ c from 5381.
constexpr std::int32_t InputAction(const char* name) {
    std::uint32_t h = 5381;
    for (; *name; ++name) h = (h * 33) ^ static_cast<std::uint8_t>(*name);
    return static_cast<std::int32_t>(h);
}

// Which of the player's inputs the game has taken away, asked the way the game's own condition asks it
// (BoolProvider_IsInputRestricted): the one function that looks an entity up as a CharacterEntity and hands the player it
// gets from it, with an action's number, to the player's own check, by a jump:
//   lea r8, [CharacterEntity's ClassInfo]; ...; mov edx, [condition + action]; mov rcx, player; ...; jmp restricted
// and that check tests a bit for the action in the player, of at most kInputActions. In Dead Space (Steam build
// 10602756) the function is +1240B00 and the check +1AF2940.
struct Inputs {
    std::uint32_t restricted = 0;
};
inline constexpr std::uint32_t kInputActions = 0xA0;

// Throws, saying which step failed, when the code does not read as above.
Inputs DiscoverInputs(const Image& image);

// Whether the player's gun is raised. Each tick a function of ClientBeyondCharacter's table asks the thing the character
// holds, through one of its virtual functions, to write its state into the character:
//   mov rcx, [character + held]; test rcx, rcx; je; mov rax, [rcx]; lea rdx, [character + state]; call [rax + n]
// The state's byte at kStateRaised is 1 while the gun is up. In Dead Space (Steam build 10602756) the function is
// +BDAF20, held is +690 and state +6F0; in rig runs g0 and g1 (2026-12-15) the byte was 1 whenever the aim button was
// held and 0 standing, walking, reloading, hitting and in the inventory.
struct Aim {
    std::uint32_t held = 0;
    std::uint32_t state = 0;
};
inline constexpr std::uint32_t kStateRaised = 0x10;

// Throws, saying which step failed, when the code does not read as above.
Aim DiscoverAim(const Image& image);

// An animatable's bones, as the head bone getter (Player::bone) reads them. With B the animatable's bones (its
// Player::boneBase):
//   the getter finds a bone's index by its name hash with `findBone`(hash, where the map's pointer is): the map is at
//   [B + maps], plus `mapFull` when the byte at `useFull` is set and the int at `level` is not 1, else plus `mapLevel`;
//   it reads the pose [B + pose], or where there is none the published copy at B + `published`;
//   the pose's local transforms are at [pose + locals], 0x30 bytes a bone (scale, turn, place, four floats each), and
//   its skeleton at [pose + skeleton];
//   with S the skeleton, the int at S + bones counts its bones, the ints at [S + remap] say where in the local transforms
//   each bone is, -1 for one left as the skeleton has it, and the ints at [[S] + parentsLevel], or at [[S] + parentsFull]
//   where the first do not number `bones`, give each bone's parent.
// `publish`(published copy, pose) is what copies a finished pose for the rest of the game, once a tick: the one function
// called with rcx at B + published and rdx [B + pose].
struct Bones {
    std::uint32_t findBone = 0;
    std::uint32_t maps = 0, mapFull = 0, mapLevel = 0, useFull = 0, level = 0;
    std::uint32_t pose = 0, published = 0, publish = 0;
    std::uint32_t skeleton = 0, locals = 0;
    std::uint32_t bones = 0, remap = 0, parentsLevel = 0, parentsFull = 0;
};

// `getter` is Player::bone. Throws, saying which step failed, when the code does not read as above.
Bones DiscoverBones(const Image& image, std::uint32_t getter);

// Where the description holds the picture's shape, its width over its height. The FOV setter multiplies the tangent of
// half the FOV by the slot's shape to get the angle across (mulss xmm0, [slot + shape]), and the view setup hands a
// description float to the setter that opens by comparing xmm1 with that same field. In Dead Space (Steam build 10602756)
// it is +BC, handed to +2298500, which keeps it at +118 of the slot.
// Throws, saying which step failed, when the code does not read as above.
std::uint32_t DiscoverShape(const Image& image, const Found& f);

// The function every piece of the 2D interface is drawn by: (renderer, block, batch, place). A block (RimeRenderBlock)
// keeps, from `position` on, its position, three rows of turn and scale, the point it scales about, its pivot, whether it
// is placed by itself and its colour, 10h bytes each. `place` holds pointers to the 4x4 matrices it is drawn through, row
// vectors times rows: kPlaceScreen for the block's screen, and kPlaceParent for the block it sits in, the screen's
// already in it, which a block not placed by itself is multiplied by.
// It is the one function that multiplies a colour by the block's after a test of the byte past it, and that has a block's
// matrix built by a call whose callee reads just the fields above. In Dead Space (Steam build 10602756) it is +247BD90,
// position +60, and the function that builds the matrix +24663B0. Rig run h2 (2026-12-15) moved one block through it: 0.2
// of half a screen right and 0.1 up, and it landed on that pixel.
struct BlockDraw {
    std::uint32_t draw = 0;
    std::uint32_t position = 0;
};
inline constexpr std::uint32_t kBlockPivot = 0x50;
inline constexpr std::uint32_t kBlockPlacedAlone = 0x60;
inline constexpr std::uint32_t kPlaceScreen = 0x00;
inline constexpr std::uint32_t kPlaceParent = 0x10;

// Throws, saying which step failed, when the code does not read as above.
BlockDraw DiscoverBlockDraw(const Image& image);

std::string Hex(std::uint64_t v);

}  // namespace uht::frostbite::found
