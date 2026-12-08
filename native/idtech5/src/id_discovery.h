// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include <cameraunlock/memory/memory_view.h>
#include "typeinfo.h"

// Everything the backend needs from an id Tech 5 build, found in the running
// image with no per-build data: class layouts from the engine's type tables,
// functions from the strings their code names, vtables from MSVC RTTI.
namespace uht::idt {

struct Layout {
    // idRenderView: the game's renderView_t `g`, which Setup copies into the
    // render copy `r` and builds every matrix from.
    std::int32_t game = 0;
    std::int32_t render = 0;
    // renderView_t
    std::int32_t vieworg = 0;
    std::int32_t viewaxis = 0;
    std::int32_t fovX = -1;            // fov_x, -1 when the build has none
    std::int32_t fovY = 0;
    bool fovRadians = false;           // fov_y_RADIANS (Void) instead of fov_y in degrees
    std::int32_t explicitProjection = -1;  // useExplicitProjectionMatrix, -1 when the build has none
    // A model drawn at a FOV of its own: renderView_t.inhibitModelFovScale and
    // idRenderModelParms.fovScale (the held gun and hands in Wolfenstein), -1
    // when the build's tables lack either.
    std::int32_t inhibitModelFovScale = -1;
    std::int32_t modelFovScale = -1;
    std::string modelFovWhy;  // what the tables lack or give otherwise, while those are -1
    // idList's storage pointer and count (ListLayoutOf); -1 when the tables
    // give none, which leaves playerEntities and the sprite display list out.
    std::int32_t listData = -1;
    std::int32_t listNum = -1;
    std::string listWhy;
    // idGameLocal
    std::int32_t gamestate = 0;
    // gameState_t's ACTIVE and the largest state the game sets, read off its
    // code (ReadGameStates).
    std::int32_t gameStateActive = 0;
    std::int32_t gameStateLast = 0;
    std::int32_t paused = -1;          // gameIsPaused, -1 when the build has none (Void)
    std::int32_t players = -1;         // idList<idPlayer*> playerEntities: list, then num; -1 when none (Void)
    // idEntity
    std::int32_t entityNumber = -1;
    // idClientGame's world clip, -1 when the build has none
    std::int32_t clientClip = -1;
    // idView: the game's view, and the cached world-to-screen matrix the HUD's
    // world markers are projected with. -1 when the build has no idView.
    std::int32_t viewGameview = -1;
    std::int32_t viewMatrix = -1;
    std::int32_t viewMatrixFrame = -1;
    // idSWFSpriteInstance's displayList (an idList: entries, then their count),
    // and the alpha of an entry's colour multiply (swfDisplayEntry_t.cxf.mul.w),
    // which Wolfenstein takes to 0 to hide the crosshair with the sights up.
    // -1 when the build's tables lack them.
    std::int32_t spriteDisplayList = -1;
    std::int32_t displayEntrySize = 0;
    std::int32_t displayEntryAlpha = -1;
    // Where a sprite draw's render state places it, as float indices:
    // swfRenderState_t.matrix plus swfMatrix_t.tx and ty (TNO: state[4] and
    // state[5]). -1 when the tables lack them.
    std::int32_t stateTx = -1;
    std::int32_t stateTy = -1;
    // trace_t's size and its fraction, which Translation fills; size 0 when
    // the tables lack them.
    std::int32_t traceSize = 0;
    std::int32_t traceFraction = -1;
};

// The most a trace_t may take, the buffer Translation is handed.
inline constexpr std::int32_t kTraceBuffer = 0x200;

// Void's HUD world markers project through idView's cached matrix, which the
// game rebuilds from its own view whenever it sets it, so the tracked view is
// put in their projections instead. The world-to-screen is the one wrapper of
// an idView projection with a single caller, and every function calling it is
// a marker function. The screen-to-world (the one caller of the matrix getter)
// also has callers outside the markers, and the view's origin/axis accessor is
// called from all over the game, so only their calls from marker code are
// redirected, told apart by return address (dishonored-2-headtracking's notes "HUD markers").
struct MarkerProjection {
    std::uintptr_t worldToScreen = 0;  // (idView*, const idVec3* point, float* outPixels)
    std::uintptr_t screenToWorld = 0;  // (idView*, const float* pixels, idVec3* outPoint), returns a bool
    std::uintptr_t originAxis = 0;     // (idView*, idVec3* outOrigin, idMat3* outAxis)
    // Return addresses of the calls to screenToWorld and originAxis made by the
    // marker functions and by what they call that reads the view and only marker
    // code calls, sorted.
    std::vector<std::uintptr_t> markerReturns;
};

// Read from the callers of idView's matrix rebuild: the getter copies the
// matrix out (movups from `viewMatrix`), the projections multiply by it.
// Nothing found leaves worldToScreen 0.
MarkerProjection FindMarkerProjection(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& code, std::uintptr_t rebuild,
                                      std::uint32_t viewMatrix, std::uint32_t viewOrigin, std::uint32_t viewAxis);

struct Discovery {
    TypeInfo types;
    Layout layout;
    std::uintptr_t setup = 0;        // idRenderView::Setup
    std::uintptr_t translation = 0;  // idClip's traced translation, 0 when not found
    std::string translationWhy;      // why a Translation found was not taken
    // Void's line check against the level: (unused, const idVec3* start,
    // const idVec3* end, uint32 requiredFlags, float* hitDistance), true when
    // the line is clear. 0 when not found.
    std::uintptr_t worldLine = 0;
    std::uintptr_t gameVtable = 0;   // idGameLocal
    std::uintptr_t clientGlobal = 0; // the global holding the idClientGame pointer, 0 when not found
    std::uintptr_t spriteRender = 0; // the SWF sprite draw, 0 when not found
    std::uintptr_t viewMatrixUpdate = 0; // rebuilds idView's matrix when stale, 0 when not found
    // Builds a model's MVP for a view: (float* out, const idRenderModelParms*,
    // const float* modelMatrix, idRenderView*, ...). A model whose fovScale is
    // not 1 is drawn there through a projection of its own (id_weapon.h). 0
    // when not found, or when the build has no per-model FOV.
    std::uintptr_t modelMvp = 0;
    MarkerProjection markers;
};

struct DiscoveryResult {
    std::optional<Discovery> found;
    std::string why;  // what stopped it, when nothing was found
};

DiscoveryResult Discover(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& code);

// Reads l.gameStateActive and l.gameStateLast off the code that compares and
// sets idGameLocal.gamestate at l.gamestate. False, with why, when no one
// state is compared most and also set.
bool ReadGameStates(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, Layout& l, std::string& why);

// The log lines that say what was found where.
std::vector<std::string> Describe(const Discovery& d, const cameraunlock::memory::ModuleMap& map);

// Which function names `label` in most of the calls made right after loading
// it: the shape of a call that passes a "<file>.cpp(<line>) : <label>" string
// to name itself. 0 when no call follows any such string.
std::uintptr_t VoteLabelledCallee(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const std::string& label);

// The writable global that most of the calls to `callee` after a `label`
// string load with mov reg, [rip + disp], counting only call sites that also
// carry the 32-bit immediate `mark` (the offset added to what it points at).
// 0 when there is none.
std::uintptr_t VoteLabelledGlobal(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const std::string& label, std::uintptr_t callee,
                                  std::uint32_t mark);

// The one function that calls `castRay`, carries a 32-bit immediate in
// [lo, hi) and whose first use of its fourth argument (r9) stores it to the
// stack, as Void's line check stores its flags word into the query it hands
// the cast. 0 when none or more than one does.
std::uintptr_t CallerStoringFourthArgument(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& code, std::uintptr_t castRay,
                                           std::uint32_t lo, std::uint32_t hi);

// A HUD element that draws the crosshair, as Void's arkHUDElementCrosshair
// does: one of its virtuals (the update) either places the crosshair over a
// world point and clears a latch byte, or centres it once and sets the latch,
// leaving it alone while the latch holds.
struct ElementReticle {
    std::uintptr_t update = 0;  // the virtual
    std::uintptr_t place = 0;   // (element, const idVec3* worldPoint): draws the crosshair over the point
    std::int32_t latch = -1;    // the byte in the element that says it is centred
};

// Read from the virtuals of `cls`'s RTTI vtable: the one whose body has a call
// followed by `mov byte [reg + disp32], 0` and a call followed by the same
// with 1. Nothing found leaves update 0.
ElementReticle FindElementReticle(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& code, const std::string& cls);

// The one function that names `text`. 0 when none or more than one does.
std::uintptr_t FunctionNaming(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& code, const std::string& text);

// The one function that compares the field at `compared` (cmp with that
// displacement) and also carries the 32-bit immediate `mark`. 0 when none or
// more than one does.
std::uintptr_t FunctionComparing(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& code, std::uint32_t compared,
                                 std::uint32_t mark);

// The one function that compares the byte at `compared` (cmp with that
// displacement) and also carries the 32-bit word `mark`. 0 when none or more
// than one does.
std::uintptr_t FunctionComparingByte(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& code,
                                     std::uint32_t compared, std::uint32_t mark);

// The one function that names `text` and whose body carries the 32-bit
// immediate `mark`. 0 when none or more than one does.
std::uintptr_t FunctionNaming(const cameraunlock::memory::Memory& mem, const cameraunlock::memory::ModuleMap& map, const cameraunlock::memory::CodeMap& code, const std::string& text,
                              std::uint32_t mark);

}  // namespace uht::idt
