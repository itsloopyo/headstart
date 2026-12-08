// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo
#pragma once

#include <string>
#include <vector>

#include "x64/image.h"

// Saber's combine engine (MudRunner, SnowRunner): a combine::CAMERA keeps its
// view, projection, cached inverse view and cached view-projection one 4x4
// apart, and every subsystem is a combine::SINGLETON_OBJECT<T> with a module
// slot. MudRunner builds camera views with d3dx9's D3DXMatrixLookAtLH;
// SnowRunner has no d3dx9 and the camera's own look-at setter calls the
// engine's builder. All of it is found from MSVC RTTI, the import table and the
// shape of the code around the calls, so no build is pinned.
namespace uht::saber::combine {

// MudRunner: what the side mirrors read of the player's truck, found in the
// code that builds a skinned mesh's bone palette. Per palette slot that code
// multiplies the slot's inverse bind matrix by the world matrix of the bone the
// slot names, through D3DXMatrixMultiply. The bone records' place, their size
// and the world matrix's place in one are read off how the bone's world matrix
// is reached from the slot's bone index; the inverse binds' place off how the
// slot's inverse bind is reached. The palette size is the one dword of the mesh that code
// compares between where it last loads the mesh and the call.
struct TruckLayout {
    unsigned modelBones = 0;        // MODEL's vector of bone records: begin, then end 8 bytes on
    unsigned boneStride = 0;
    unsigned boneWorld = 0;         // a bone record's world matrix
    unsigned meshPaletteSize = 0;   // a mesh container's palette size, a dword
    unsigned meshInverseBinds = 0;  // its inverse bind matrices, 64 bytes a slot
    unsigned meshPalette = 0;       // its palette, a word bone index a slot
    // combine::TRUCK's and combine::MODEL's type descriptors: the player record's
    // truck and the truck's model are checked to be one by their RTTI.
    unsigned truckType = 0;
    unsigned modelType = 0;
};

struct Discovery {
    // MudRunner: returns from the D3DXMatrixLookAtLH calls whose output is a heap
    // combine::CAMERA, marked stale right after at `inverseView` and
    // `inverseView + 0x40`. Shadow, reflection and minimap views build cameras
    // on the stack. More than one camera is built this way; the hook composes
    // only into the main one, which SPIN_TIRES holds.
    std::vector<unsigned> lookAtReturns;
    // SnowRunner: the camera's look-at setter, (camera, eye, at, up). It is the
    // one function that calls the engine's look-at builder with the camera as
    // the output and then marks both caches stale. 0 for MudRunner.
    unsigned setLookAt = 0;
    // SnowRunner: the camera's perspective setter, (camera, vertical FOV in
    // radians, aspect, near, far, flags, depth range). It stores the FOV at
    // `verticalFov` and the aspect right after it, rebuilds the projection and
    // marks the view-projection stale. 0 for MudRunner.
    unsigned setPerspective = 0;
    unsigned verticalFov = 0;
    unsigned inverseView = 0;  // the camera's cached inverse view
    // The camera's projection: where the perspective setter has it built, the
    // first argument of its first call (D3DXMatrixPerspectiveFovLH in MudRunner).
    unsigned projection = 0;
    // MudRunner, found with the truck and 0 when it is refused: the
    // perspective setter, the one function that calls D3DXMatrixPerspectiveFovLH
    // with the camera's projection as the output and marks the view-projection
    // stale, first stores its arguments in the camera: the vertical FOV (xmm1,
    // `verticalFov`), the aspect (xmm2), the near clip (xmm3), then the far
    // clip from the stack. 0 for SnowRunner.
    unsigned aspect = 0;
    unsigned nearClip = 0;
    unsigned farClip = 0;
    TruckLayout truck;  // MudRunner only
    // Why `truck` and the frustum fields were not found, which leaves the
    // mirrors off and nothing else.
    std::string truckError;
    // GUI_SYSTEM's instance slot, and where in GUI_SYSTEM the SINGLETON_OBJECT
    // base the slot points at sits.
    unsigned guiSystemSlot = 0;
    int guiSystemBase = 0;
    // combine::GUI_DIALOG's type descriptor: every dialog derives from it.
    unsigned guiDialog = 0;
    // SINGLETON_OBJECT<DRIVE_LOGIC>'s slot: the player record, whose +0x10 is
    // the truck the player drives. The mirrors find its mirror bones through it.
    unsigned driveLogicSlot = 0;
    // SINGLETON_OBJECT<SPIN_TIRES>'s slot: the game, which holds the main
    // camera (the engine's C_GetCameraEye reaches it the same way).
    unsigned spinTiresSlot = 0;
    std::string error;
};

// Whether `image` is the combine generation's: it keeps MSVC RTTI for its
// engine classes under namespace combine, and gs (RoadCraft) has none.
bool IsCombineImage(x64::ImageView image);

// All or nothing: false leaves `result` empty but for `error`. On MudRunner it
// also finds the truck's layout, which on its own refusal leaves `truck` empty
// and says why in `truckError`, and true is still returned.
bool Discover(x64::ImageView image, Discovery& result);

// The camera half of Discover alone (lookAtReturns, setLookAt, setPerspective,
// the camera's fields), on the same terms.
bool DiscoverCamera(x64::ImageView image, Discovery& result);

// The camera half and then the truck half: false when either is refused, the
// truck's refusal said in `result.truckError`.
bool DiscoverTruck(x64::ImageView image, Discovery& result);

}  // namespace uht::saber::combine
