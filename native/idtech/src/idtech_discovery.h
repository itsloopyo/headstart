// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <set>
#include <string>
#include <vector>

#include <cameraunlock/memory/memory_view.h>
#include "typeinfo.h"

// What the backend needs from an id Tech 4, 6, 7 or 8 build, found in the running
// image with no per-build data.
//
// Every id renderer from Doom 3 on checks the field of view of the view it is
// handed and stops with "<function>: bad FOVs: %f, %f" when either angle is
// not above zero (DOOM-3 and DOOM-3-BFG neo/renderer/RenderWorld.cpp; the same
// string is in Wolfenstein: The New Order, Dishonored 2 and, per
// indiana-jones-and-the-great-circle-headtracking's notes, Indiana Jones
// and the Great Circle). The one function that names it is the one every view
// of the world is drawn through, so the head pose goes on the view there and
// nothing the game itself reads ever sees it.
namespace uht::idtech {

// Which renderer names the check, which also says how its arguments are laid
// out: id Tech 4's idRenderWorldLocal::RenderScene(const renderView_t*), or
// the later idRenderWorldLocal::Render.
enum class Generation { Tech4, Later };

struct Discovery {
    Generation generation = Generation::Tech4;
    std::string anchor;           // the string the function was found by
    std::string narrowed;         // how one was chosen when several name it
    std::uintptr_t render = 0;    // its entry
    // x86 only: the bytes of arguments the function pops on return
    // (`ret imm16`), which the detour must pop too.
    std::uint32_t stackBytes = 0;

    // x86 id Tech 4 only, found in the render world's vtable beside
    // RenderScene; 0 with the reason in the matching `why` when not found.
    // UpdateLightDef(qhandle_t, const renderLight_t*), the function that names
    // "idRenderWorld::UpdateLightDef: index = %i".
    // `light` is where renderLight_t keeps what the torch follow reads and
    // turns, read from the code; without all of it UpdateLightDef is not
    // taken. The point light flag, which the follow leaves alone, is at +0x3a
    // in Doom 3 and, with forceShadows first, at +0x3b in BFG (RenderWorld.h).
    struct LightFields {
        std::int32_t axis = 0;
        std::int32_t origin = 0;
        std::int32_t allowInView = 0;  // allowLightInViewID
        std::int32_t pointLight = 0;
    };
    std::uintptr_t updateLightDef = 0;
    LightFields light;
    std::string updateLightDefWhy;
    // Trace(modelTrace_t&, const idVec3& start, const idVec3& end, float
    // radius, bool skipDynamic), and in BFG a bool skipPlayer after it: two
    // slots past GuiTrace, the function that names "idRenderWorld::GuiTrace:"
    // (DOOM-3 and DOOM-3-BFG neo/renderer/RenderWorld.h declare GuiTrace,
    // ModelTrace, Trace in that order). `traceStackBytes` is 20 or 24.
    // A build with no GuiTrace message (BRINK) has Trace found as the one
    // slot that opens as Trace does. Where not one vtable holds the render
    // function (BRINK: none), the slots are idRenderWorldLocal's by its
    // RTTI, kept in `worldVtable`, and a world is traced only when it has
    // that vtable.
    // Trace is taken only once it is seen to open with trace.fraction = 1
    // and trace.point = end, which puts modelTrace_t's fraction at +0 and its
    // point at +4; `traceNormal` is where its normal is, and `traceBytes`
    // the furthest store into the trace seen after it hands on trace.point,
    // both read from Trace's code.
    std::uintptr_t trace = 0;
    std::uint32_t traceStackBytes = 0;
    std::int32_t traceNormal = 0;
    std::int32_t traceBytes = 0;
    std::uintptr_t worldVtable = 0;
    std::string traceWhy;
    // x86 id Tech 4 only: where renderView_t keeps its viewID, read from the
    // renderer's test of which view a light is for; -1 with the reason in
    // `viewIdWhy` when not found.
    std::int32_t viewIdAt = -1;
    std::string viewIdWhy;
    // BFG's Flash HUD: idSWF::RenderSprite(gui, sprite, const
    // swfRenderState_t&, time, isSplitscreen), the function that names
    // "%s: RenderSprite: spriteInstance == NULL" (DOOM-3-BFG
    // neo/swf/SWF_Render.cpp). Every sprite of a Flash screen is drawn
    // through it, each with the matrix that places it on screen.
    std::uintptr_t renderSprite = 0;
    std::string renderSpriteWhy;
    // x86 only: where swfRenderState_t keeps its matrix's tx, ty after it, in
    // the renderer's pixels, read from the code RenderSprite multiplies the
    // state's matrix with; RenderSprite is not taken without it.
    std::int32_t spriteTx = -1;
    // Doom 3's GUIs (the crosshair is one, guis/cursor.gui): the slot of
    // idUserInterfaceLocal that is Redraw(int time), which draws the GUI's
    // desktop window with desktop->Redraw(0, 0), and the idWindow function
    // that call reaches, Redraw(float x, float y), whose x and y offset the
    // whole window tree in the GUI's 640 by 480 (DOOM-3
    // neo/ui/UserInterface.cpp idUserInterfaceLocal::Redraw, Window.cpp
    // idWindow::Redraw). Both vtables come from the classes' RTTI names, and
    // the offsets of the GUI's name and desktop from the code of Name() and
    // Redraw.
    std::uintptr_t guiRedraw = 0;
    std::uintptr_t windowRedraw = 0;
    std::uintptr_t windowVtable = 0;  // idWindow's, the desktop's own class
    std::int32_t guiNameAt = 0;       // idUserInterfaceLocal: the name's char pointer
    std::int32_t guiDesktopAt = 0;    // idUserInterfaceLocal: idWindow* desktop
    std::string guiWhy;
};

// The bytes the backend hands Trace for its modelTrace_t, more than any
// Trace seen writes (Doom 3's is 0x28 bytes, BRINK's Trace writes 0x44); a
// Trace seen storing further after it hands on trace.point is not taken.
inline constexpr std::size_t kTraceRecordBytes = 0x100;

struct DiscoveryResult {
    std::optional<Discovery> found;
    std::string why;  // what stopped it, when nothing was found
};

// `code` is the module's unwind table, which a 64-bit image has; a 32-bit
// image has none and the function's entry is read off the code instead. The
// backend reads the architecture it is built for.
DiscoveryResult Discover(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& code);

std::vector<std::string> Describe(const Discovery& d, const cameraunlock::memory::ModuleMap& map);

#if defined(_WIN64)
// id Tech 6's model matrix builder: the function that makes the matrix a
// model is drawn with from the renderer's entity and the view
// (out matrix, entity, idRenderView, ...). Its main path multiplies the
// entity's own 4x4 placement, kept at a fixed offset in the renderer's
// entity, by idRenderView.viewMatrix and then projectionMatrix; a world GUI
// model (the HUD, the crosshair) takes the same path, and the first-person
// models (the arms and gun) too (DOOMx64vk.exe 0x1ade630, DOOMx64.exe
// 0x1af88a0).
//
// It is the one function that loads idRenderView.viewMatrix and
// projectionMatrix into rcx, starts by reading the byte of the entity's
// idRenderModelParms that holds mvpIsIdentity (movzx from rdx), checks
// viewOriented with cmp byte ptr [rdx + parms + byte], 0x80, tests
// mvpIsWorldGui in the same byte as mvpIsIdentity, and points rdx at the
// entity's placement both with lea and with add rdx, imm32.
struct ModelMatrixShape {
    std::int32_t viewMatrix = 0;        // idRenderView.viewMatrix
    std::int32_t projectionMatrix = 0;  // idRenderView.projectionMatrix
    idt::Bit flags;                     // idRenderModelParms.mvpIsIdentity
    idt::Bit worldGui;                  // idRenderModelParms.mvpIsWorldGui
    idt::Bit viewOriented;              // idRenderModelParms.viewOriented
};
struct ModelMatrixBuilder {
    std::uintptr_t entry = 0;
    std::int32_t parms = 0;   // the renderer's entity: its idRenderModelParms
    std::int32_t matrix = 0;  // the renderer's entity: its 4x4 placement, row-major, translation in the last column
    std::string why;          // what stopped it, when entry is 0
};
ModelMatrixBuilder FindModelMatrixBuilder(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& code, const ModelMatrixShape& shape);

// Whether the render function is handed the idRenderView itself and copies
// the view at its start (idRenderView.g, at +0) into idRenderView.r as its
// first call: mov rdx, rcx then add rcx, <r>, ahead of the first call
// (DOOMTheDarkAges.exe 1.12.62.0 0x100f610, r at +0xb20). Such a function
// draws from r, so a pose written into g before the call is drawn.
bool CopiesHandedView(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, std::uintptr_t render, std::int32_t r);

// Indiana Jones and the Great Circle's HUD is its logic UI: elements laid out
// on a canvas, each drawing an SWF sprite (idLogicUISWFSpriteElement, its
// idSWFSpriteInstance_Lite in `sprite`), and system controllers that run
// them. The crosshair is the sprite element a controller holds
// (idLogicUISystemController_CrosshairRelic.spriteParent, with the dot, the
// spread and the whip marks laid out inside it). All of it is found through
// the classes' RTTI vtables and the fields the type tables give, each
// function by what its code does with those fields (TheGreatCircle.exe Game
// Pass build 0x6a16be24, RVAs in brackets):
//   the controller's update is the one slot of its vtable that writes the
//   field the profile names with mov [rcx + field], r32 (slot 8, 0x1c621f0,
//   which writes crosshairUpdateIndex when the game's crosshair state moves
//   on);
//   the element's draw is the one slot of its vtable that reads `sprite`
//   from rcx and the `visible` byte (slot 7, 0x1c08400, Draw(element,
//   context));
//   the sprite's position setter, SetPosition(sprite, x, y) in the canvas's
//   pixels, is the one function the element's slots tail-jump to with rcx
//   loaded from `sprite` (0x701360, from slot 19, which places the sprite at
//   its layout rectangle's corner).
// The element's layoutRectangle is that same place, so the crosshair's
// resting place on the canvas is read there.
struct LogicUiShape {
    std::string controller;         // the controller class
    std::string element;            // the element class, the type of its field
    std::int32_t elementAt = 0;     // the controller's field pointing at the crosshair element
    std::int32_t updateWrites = 0;  // a field the controller's update writes
    std::int32_t spriteAt = 0;      // idLogicUISWFSpriteElement.sprite
    std::int32_t visibleAt = 0;     // idLogicUIElement.visible
};
struct LogicUiCrosshair {
    std::uintptr_t controllerVtable = 0;
    std::uintptr_t update = 0;       // void(controller, rdx handed on)
    std::uintptr_t draw = 0;         // void(element, context)
    std::uintptr_t setPosition = 0;  // void(sprite, float x, float y)
    std::string why;                 // what stopped it, when draw is 0
};
LogicUiCrosshair FindLogicUiCrosshair(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const LogicUiShape& shape);

// A world-pinned marker of the logic UI (idLogicUIInworldMarkerElement) is
// projected through a renderView_t its draw is handed in its context: the
// draw's slot opens with mov rdx, [rdx + view]; call project, and
// project(element, const renderView_t*) builds the marker's projection from
// that view (TheGreatCircle.exe slot 7 0x1bd4400, view at +0xe0, project
// 0x1bd4b90). The view is the game's own, so a marker drawn through it stays
// where the unturned view would show it.
struct LogicUiMarkers {
    std::uintptr_t project = 0;  // bool(element, const renderView_t*)
    std::int32_t viewAt = 0;     // the draw context's renderView_t pointer
    std::string why;             // what stopped it, when project is 0
};
LogicUiMarkers FindLogicUiMarkers(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const std::string& cls);

// DOOM Eternal's Flash HUD draws its markers where one function puts them:
// bool project(const idVec3* world, const draw context*, idVec2* screen),
// which multiplies the point by rows 0, 1 and 3 of a static view projection
// matrix and scales the result to the context's size; it returns whether the
// point is ahead of the eye. The matrix is the game's own view's, so a marker
// stays where the unturned view would show it. In DOOMEternalx64vk.exe
// 1.0.56.0 it is 0xf366b0 and the matrix 0x46fa740. Its callers are all HUD
// elements: the objective markers (idHUD_POI, and idHUD_Nameplate, which
// inherits its drawing), idHUD_DamageNumber, idHUD_CharacterStatusText and
// the two diagnostics screens.
//
// It is the one function within two calls of the slots of the HUD class's
// vtable whose mulss and addss from writable data read exactly those twelve
// floats of one matrix, and which loads a point through rcx and stores two
// floats through r8 (idHUD_POI slot 9 0xefb7b0 calls 0xefa460, which calls
// it).
struct HudProjection {
    std::uintptr_t project = 0;
    std::uintptr_t matrix = 0;
    std::string why;  // what stopped it, when project is 0
};
HudProjection FindHudProjection(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& code, const std::string& cls);

// The engine's frame parameters, gameFrameParms_t in the type tables, whose
// isLoading and advanceTime say whether a level is loading and whether game
// time runs (it stops in the pause menu, an inventory screen and an alt-tab:
// indiana-jones-and-the-great-circle-headtracking src/game_state.cpp:38-52).
// Indiana Jones and the Great Circle keeps them
// inside the static idCommonLocal, which is found as the one object in the
// image's writable data that starts with idCommonLocal's RTTI vtable; where
// in it they sit is read from the one slot of that vtable that hands out
// their address: it loads its own vtable, takes lea rbx, [rcx + member], has
// another of its slots fill the member (mov rdx, rbx; call [vtable + slot])
// and returns it (mov rax, rbx; ret). TheGreatCircle.exe Game Pass build
// 0x6a16be24: the object at 0x4c366c0, slot 21 0xea0230, member +0x39b0, so
// the block at 0x4c3a070, the address the per-game mod pins
// (src/builds/gdk_offsets.cpp:91).
struct FrameParms {
    std::uintptr_t vtable = 0;  // idCommonLocal's
    std::uintptr_t common = 0;  // the static idCommonLocal
    std::int32_t at = 0;        // its gameFrameParms_t member; 0 when the slot is not found
    std::string why;            // what stopped it, when common is 0
};
FrameParms FindFrameParms(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map);
// The places in the image's writable data whose qword is `vtable`.
std::vector<std::uintptr_t> StaticsHolding(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, std::uintptr_t vtable);

// The two slots of an idUi shape pool's vtable that free its block of
// columns (DOOMTheDarkAges.exe 1.12.62.0, both idUiShapePool and
// idUiShapePerViewDataPool, read by hand; nothing calls or jumps to either
// directly):
// - the release (slot 3, 0x8e3eb0 and 0x8dad00) frees the block, then zeroes
//   a register with xor and stores it into the column pointers; it is the
//   one slot that stores a zeroed register into six or more fields of one
//   object. `cleared` holds those fields, as far as its first 0x100 bytes go.
// - the resize (slot 2, 0x8df6d0 and 0x8da5f0) builds a pool of its own
//   class on the stack (its vtable stored into a stack slot), moves the old
//   block there, has Init allocate a new one, copies every column across and
//   frees the old block. It takes `this` and the new capacity.
struct PoolRelease {
    std::uintptr_t fn = 0;
    std::uintptr_t resize = 0;
    std::set<std::int32_t> cleared;
    // Where the pool keeps its canvas id, a word: the one field of the pool
    // a slot loads with movzx and stores straight into the +4 of a column's
    // handles (DOOMTheDarkAges.exe 1.12.62.0 slot 4 of both pools, 0x8dff2c
    // and 0x8daa90: movzx eax, word ptr [pool + 0xc]; mov word ptr
    // [column + index * 8 + 4], ax).
    std::int32_t canvasIdAt = -1;
    std::string why;  // what stopped it, when fn is 0
};
PoolRelease FindPoolRelease(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, std::uintptr_t vtable, const std::string& cls);

// Where the gui DOOM Eternal's idSWF::RenderSprite is handed keeps the size
// its sprites are placed in. That gui is no idRenderModelGui but a draw
// context idSWF::Render builds on its stack: lea rcx, [rbp - 0x10] and a call
// of its constructor, which starts it at 1920 by 1080 (mov dword ptr
// [rcx + 0x20], 1920.0 and [rcx + 0x24], 1080.0, DOOMEternalx64vk.exe
// 1.0.56.0 0x1956ed5). Render then stores the gui's own width and height
// there and hands the same lea rdx, [rbp - 0x10] to RenderSprite (0x183cfc9,
// 0x183cfe5, 0x183d119). `at` is the width's offset, the height the float
// after it; -1 with `why` when no caller of RenderSprite builds it that way,
// or when the contexts built give more than one such offset.
struct SwfDrawSize {
    std::int32_t at = -1;
    std::string why;
};
SwfDrawSize FindSwfDrawSize(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& code, std::uintptr_t renderSprite);
#endif

#if !defined(_WIN64)
// x86: instructions that put the 32-bit address `target` in a register or on
// the stack (push imm32, mov r32 imm32, mov [esp + d8] imm32).
std::vector<std::uintptr_t> AbsoluteRefs(const cameraunlock::memory::Memory& mem, const std::vector<cameraunlock::memory::Range>& code, std::uintptr_t target);

// x86: the entry of the function holding `at`. Entries are the targets of
// direct calls and the code addresses held in the module's data (vtables,
// function pointers); the function is the nearest entry at or before `at`. 0
// when there is none within `maxSize` bytes.
std::uintptr_t EntryBefore(const std::vector<std::uintptr_t>& entries, std::uintptr_t at, std::size_t maxSize);

// x86: every function entry the module names, sorted.
std::vector<std::uintptr_t> FunctionEntries(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map);

// x86: what a function popped on return, read off its returns between `entry`
// and `end`: the imm16 of `ret imm16`, 0 for a plain `ret`. Nothing when the
// returns disagree or there is none.
std::optional<std::uint32_t> PoppedBytes(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, std::uintptr_t entry, std::uintptr_t end);

// x86: BRINK's GUIs are Splash Damage's sdUI, in gamex86.dll. A window's rect
// is its place in its parent; its place on screen is the sum of its
// ancestors' rects. Every frame the GUI lays its windows out from the desktop
// down, each through sdUIWindow's ApplyLayout (vtable slot 16), which redoes
// a window once its rect has changed and then lays out its children; a rect
// set through its property marks the window and everything in it to be laid
// out again. ApplyLayout redoes a window when its layout flag is set: it
// clears the flag, flags everything in the window, and places the window at
// its rect plus its parent's place. So a window whose rect is set and flagged
// as it is laid out moves this frame with everything in it. Read off brink
// gamex86.dll (sdUIWindow vtable 0x10565a4c): slot 5 GetName is
// mov eax, [ecx + 4] ... add eax, 8; slot 51, the sum of the ancestors'
// rects, starts mov eax, [ecx + 0x64] (the parent's tree node), takes
// mov esi, [eax + 0xc] (the node's window) and adds fadd [esi + 0x148] (its
// rect); slot 16 opens mov esi, ecx; mov al, [esi + 0x329]; test al, 2 and
// sets the rect with lea ecx, [esi + 0x140]; call
// sdPropertyValue<idVec4>::Set, which keeps the property in ebp
// (mov ebp, ecx) and its value at lea edi, [ebp + 8].
struct SdUi {
    std::uintptr_t vtable = 0;       // sdUIWindow's
    std::uintptr_t applyLayout = 0;  // slot 16, __thiscall, pops nothing
    std::uintptr_t setVec4 = 0;      // sdPropertyValue<idVec4>::Set(const idVec4&), __thiscall, pops 4
    std::int32_t nameAt = 0;         // the window's pooled name
    std::int32_t nameChars = 0;      // the name's characters in it
    std::int32_t parentNode = 0;     // the window's parent's tree node, 0 at the desktop
    std::int32_t nodeWindow = 0;     // a tree node's window
    std::int32_t rectProperty = 0;   // the rect's sdPropertyValue<idVec4>
    std::int32_t rectValue = 0;      // its x, y, width, height
    std::int32_t dirtyAt = 0;        // the byte of the layout flag
    std::uint8_t dirtyMask = 0;      // its bit
};
struct SdUiResult {
    std::optional<SdUi> found;
    std::string why;  // what stopped it, when nothing was found
};
SdUiResult DiscoverSdUi(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map);
#endif

}  // namespace uht::idtech
