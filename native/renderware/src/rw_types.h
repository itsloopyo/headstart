// SPDX-License-Identifier: LicenseRef-Headstart AND Zlib
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <cstdint>

// The RenderWare Graphics 3.x objects the backend reads and writes, as the
// 32-bit engine lays them out. Every RenderWare game the backend runs on (GTA
// III, Vice City, San Andreas, Bully) links the same core: an RwCamera's
// update calls go through function pointers in the object itself
// (RwCameraBeginUpdate is `camera->beginUpdate(camera)` in release builds), its
// frame holds the camera-to-world matrix, and the camera's own sync callback
// rebuilds its frustum from that frame. Layouts after the RenderWare headers
// plugin-sdk ships (shared/RenderWare.h, zlib licence).
namespace uht::rw {

// RwObject.type
inline constexpr std::uint8_t kTypeFrame = 0;
inline constexpr std::uint8_t kTypeClump = 2;
// RpClump: its object, its atomic, light and camera lists, its world link and
// its callback; the game's hierarchy lookup walks the atomic list from it.
inline constexpr std::size_t kClumpExtent = 0x2C;
inline constexpr std::uint8_t kTypeCamera = 4;

// RwRaster.cType & kRasterTypeMask
inline constexpr std::uint8_t kRasterTypeMask = 0x07;
inline constexpr std::uint8_t kRasterTypeCamera = 0x02;
inline constexpr std::uint8_t kRasterTypeCameraTexture = 0x05;

// RwMatrix: right, up, at and pos, each a vector of three floats padded to
// four. A point p goes to p.x*right + p.y*up + p.z*at + pos.
struct Matrix {
    float right[3];
    std::uint32_t flags;
    float up[3];
    std::uint32_t pad1;
    float at[3];
    std::uint32_t pad2;
    float pos[3];
    std::uint32_t pad3;
};
static_assert(sizeof(Matrix) == 0x40);

struct V2 {
    float x, y;
};

// RwObject + RwObjectHasFrame (RwLLLink lFrame, sync), then RwCamera.
namespace camera {
inline constexpr std::size_t kType = 0x00;         // RwUInt8
inline constexpr std::size_t kFrame = 0x04;        // RwFrame*, object.parent
inline constexpr std::size_t kSync = 0x10;         // RwObjectHasFrame *(*)(RwObjectHasFrame*)
inline constexpr std::size_t kProjection = 0x14;   // 1 perspective, 2 parallel
inline constexpr std::size_t kBeginUpdate = 0x18;  // RwCamera *(*)(RwCamera*)
inline constexpr std::size_t kEndUpdate = 0x1C;    // RwCamera *(*)(RwCamera*)
inline constexpr std::size_t kViewMatrix = 0x20;   // RwMatrix
inline constexpr std::size_t kFrameBuffer = 0x60;  // RwRaster*
inline constexpr std::size_t kExtent = 0x88;       // enough to read every field above; the view window and near plane must lie inside it
}  // namespace camera

// Where this game's RenderWare keeps the fields the backend writes and walks,
// read off the game's own code by the profile's [layout] (rw_profile.h) as it
// starts. A field the profile does not ask for, or whose shape was not found,
// is 0. Set once, before any hook runs.
struct Layout {
    // RwFrame: its modelling matrix, its world matrix (LTM), the root of its
    // tree, and its first child and next sibling.
    std::size_t frameModelling = 0, frameLtm = 0, frameRoot = 0, frameChild = 0, frameNext = 0;
    // RwCamera: viewWindow (an RwV2d) and nearPlane (an RwReal).
    std::size_t cameraViewWindow = 0, cameraNearPlane = 0;
    // CColPoint: the surface normal at the hit, as the line test fills it.
    // The hit point is the struct's first member, as the shapes that find
    // the normal read it.
    std::size_t colPointNormal = 0;
    // Bully's packed RpHAnimHierarchy: its node count, matrices and node
    // infos, a node info's size and where its flags lie, and a matrix's size.
    std::size_t hierarchyCount = 0, hierarchyMatrices = 0, hierarchyNodes = 0;
    std::size_t hierarchyNodeSize = 0, hierarchyNodeFlags = 0, hierarchyMatrixSize = 0;
    // A skinned clump's RpHAnimHierarchy: its flags, node count, matrices
    // (RwMatrix each), node infos and parent frame, and a node info's size and
    // where its flags lie. A node info's ID is its first member, as the shapes
    // that find the rest read it.
    std::size_t hanimFlags = 0, hanimCount = 0, hanimMatrices = 0, hanimNodes = 0, hanimParentFrame = 0;
    std::size_t hanimNodeSize = 0, hanimNodeFlags = 0;
};
const Layout& CurrentLayout();
void SetLayout(const Layout& layout);

// Whether the game's world has Y up (Manhunt, the profile's [world] up) rather
// than Z up. Set once, before any hook runs.
bool WorldYUp();
void SetWorldYUp(bool yUp);

// The room the backend gives the line test's CColPoint, more than any of the
// games fills (0x28 bytes in III and Vice City, 0x2C in San Andreas).
inline constexpr std::size_t kColPointRoom = 0x40;

namespace frame {
inline constexpr std::size_t kType = 0x00;    // RwUInt8
inline constexpr std::size_t kParent = 0x04;  // RwFrame*, object.parent

inline Matrix* Modelling(std::uintptr_t f) { return reinterpret_cast<Matrix*>(f + CurrentLayout().frameModelling); }
inline Matrix* Ltm(std::uintptr_t f) { return reinterpret_cast<Matrix*>(f + CurrentLayout().frameLtm); }
// Enough to read the type, the parent and every frame field the layout holds.
std::size_t Extent();
}  // namespace frame

// The engine instance's first field: its current camera.
namespace engine {
inline constexpr std::size_t kCurrentCamera = 0x00;  // RwCamera*
}  // namespace engine

// The device's near screen depth, its render state setter and getter, and
// its four 2D draws.
namespace device {
inline constexpr std::size_t kNearScreenZ = 0x08;  // RwReal, what RwIm2DGetNearScreenZ returns
inline constexpr std::size_t kRenderStateSet = 0x10;
inline constexpr std::size_t kRenderStateGet = 0x14;
inline constexpr std::size_t kIm2DLine = 0x18;
inline constexpr std::size_t kIm2DTriangle = 0x1C;
inline constexpr std::size_t kIm2DPrimitive = 0x20;
inline constexpr std::size_t kIm2DIndexed = 0x24;
}  // namespace device

namespace raster {
inline constexpr std::size_t kWidth = 0x0C;   // RwInt32
inline constexpr std::size_t kHeight = 0x10;  // RwInt32
inline constexpr std::size_t kType = 0x20;    // RwUInt8 cType
inline constexpr std::size_t kExtent = 0x24;
}  // namespace raster

using CameraFn = void*(__cdecl*)(void* camera);
using SyncFn = void*(__cdecl*)(void* object);

}  // namespace uht::rw
