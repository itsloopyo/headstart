// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <optional>
#include <string>

#include <cameraunlock/memory/msvc_rtti.h>

// What the backend needs from the Asobo engine, found in the game's own code:
// the functions by the code that calls them and fields by the instructions
// that read them, each matched by its decoded instructions' shape. Nothing
// is a fixed address or offset; all of it is RVAs and offsets read from the
// image, so the game and the offline scan (tools/asobo_scan.cpp) find the
// same.
namespace uht::asobo::found {

// Camera_Z, the camera a viewport draws from.
struct Camera {
    // Its world matrix (row-major: right, up, forward, eye) and the view
    // matrix the renderer draws with, worked out from it.
    std::uint32_t world = 0, view = 0;
    // The FOV in radians, and the near and far planes in metres.
    std::uint32_t fov = 0, nearPlane = 0, farPlane = 0;
};

struct View {
    // The renderer's primary vtable (D3DRenderer_Z), and in the renderer
    // the array of its viewports and one viewport's size. The viewport the
    // world is drawn through is the first: a viewport is it when the
    // renderer's vtable sits `viewports` bytes before it.
    std::uint32_t renderer = 0, viewports = 0, viewportSize = 0;
    // The viewport's draw setup: (Viewport_Z*, bool, bool). Once a frame per
    // viewport it works the camera's view matrix out from its world matrix,
    // then the frustum, the projection and the copies the renderer culls and
    // draws with, all from the camera.
    std::uint32_t setup = 0;
    // The one call it makes to work the view matrix out:
    // (Camera_Z*, Node_Z*), a jump to the matrix inverse with the camera's
    // world and view matrices.
    std::uint32_t viewFromWorld = 0;
    // That inverse: (const float* world, float* view).
    std::uint32_t inverse = 0;
    Camera camera;
    // In the camera's node: the camera (a Camera_Z*), and the node's world
    // matrix (a pointer to a row-major matrix).
    std::uint32_t cameraInNode = 0, nodeMatrix = 0;
    // In the viewport: the draw context the setup fills, and in it the eye
    // the renderer shades and sorts from, copied from the node's matrix.
    std::uint32_t context = 0, contextEye = 0;
    // In the viewport: its width and height in pixels (ints), whose ratio
    // the setup takes as the aspect.
    std::uint32_t width = 0, height = 0;
};

// The game's GUI windows (CWindow@GUI), as far as moving the HUD's reticle
// needs them: where a window keeps its position, the game's own setters for
// it, and the links of the window tree. The position's x and y are fractions
// of the parent's size, y down: their property classes derive from
// CZeroOneValueProperty, and in a rig run (2026-11-17, buildid 4336652) the
// HUD dialog and its CPLGReticle_G each read position (0, 0) and size (1, 1),
// the reticle's two diamonds (0.5, 0.5) inside it, and the HUD's prompts near
// the bottom of the picture y 0.75 to 0.905. Each is read from the
// code of the GUI's own property classes: CPropertyWindow2DRectPosX and PosY
// read the window's position with a getter and write it with the setter, and
// CPropertyWindow2DRectWidth's setter walks the window's children.
struct Gui {
    // The window's x and y, and its first child and the next sibling.
    std::uint32_t posX = 0, posY = 0, firstChild = 0, nextSibling = 0;
    // The setters: (CWindow*, float), each storing the value and jumping to a
    // handler of the window's own for the change.
    std::uint32_t setPosX = 0, setPosY = 0;
    // The vtables of the HUD dialog and of its reticle.
    std::uint32_t hud = 0, reticle = 0;
};

// A character's skeleton, as far as an eye at its head needs it, read from the
// game's own bone lookup (Steam buildid 4336652: exe+0xB41230 by slot, which
// takes the skeleton from the node through exe+0x68CC20 and the bone from it
// through exe+0x664470), the code that works a bone's world place out
// (exe+0xB3DBA3) and the code that names a bone (exe+0x664FB3).
struct Skeleton {
    // In a Node_Z: the flags dword and the bit set when it is drawn through a
    // level of detail; that Lod_Z, and the word in it that says its kind; the
    // LodData_Z, and in it the count of its handles and their array. The
    // first handle leads to the skeleton: handle +0 is the object, which
    // holds the Skel_Z when its serial equals the handle's, as the getter's
    // own bytes check.
    std::uint32_t nodeFlags = 0, lodBit = 0, lod = 0, lodKind = 0, lodKindSkinned = 0, lodData = 0, handleCount = 0, handles = 0;
    // The serial in the handle and in the object that must match, and the
    // object's Skel_Z.
    std::uint32_t handleSerial = 0, objectSerial = 0, objectSkeleton = 0;
    // In the Skel_Z: the bone slot count and the slots, each a bone or null.
    std::uint32_t boneCount = 0, bones = 0;
    // In a bone: its 64-bit name key, its model-space matrix (a pointer to
    // rows right, up, forward and its place) and its parent bone.
    std::uint32_t boneKey = 0, boneModel = 0, boneParent = 0;
    // In the Node_Z: its world matrix (a pointer to rows right, up, forward and its place).
    std::uint32_t nodeWorld = 0;
    // Node_Z's own vtable, for finding the character's node (player::Player).
    std::uint32_t nodeVtable = 0;
};

// The skin matrices the GPU draws a skeleton's meshes with, as the skeleton
// fills them once a frame (Steam buildid 4336652: exe+0x8B10E0, called from
// Skel_Z's update) and the GPU buffer that holds them. One frame's set is a
// structured buffer of 144-byte elements, each the bone's current skin matrix
// (three float4 rows, the place in each row's w), a 3x3 for the normals in
// three float4s and the previous frame's skin matrix, as read in rig runs
// (2026-11-24). Every pass that draws the skeleton's meshes (its shadows as
// well as the view) reads the one buffer of the frame.
struct Palette {
    // The game's frame counter (an RVA), and in the Skel_Z the three frame
    // buffers (`bufferCount` of them), `bufferStride` apart, each starting
    // with a pointer to a D3D11Buffer_Z: a frame fills the one the counter
    // picks, mod the count. Then the
    // array of `listCount` lists that say which element each bone fills.
    std::uint32_t counter = 0, buffers = 0, bufferStride = 0, bufferCount = 0, lists = 0, listCount = 0;
    // In a list entry: the element it fills, the slot of its bone in the
    // skeleton (discover.h Skeleton bones) and the next entry. All ints but next.
    std::uint32_t entryElement = 0, entryBone = 0, entryNext = 0;
    // The size of an element, and in it the current and the previous frame's
    // skin matrices, three float4 rows each with the place in the rows' w.
    std::uint32_t elementSize = 0, current = 0, previous = 0;
    // In the D3D11Buffer_Z: the CPU copy, its size in bytes and the
    // ID3D11Buffer it is uploaded to.
    std::uint32_t cpu = 0, cpuSize = 0, gpu = 0;
};

struct Found {
    View view;
    // Empty, with `skeletonMissing` saying why, when bones are not read as
    // the backend expects; then there is no first person.
    std::optional<Skeleton> skeleton;
    std::string skeletonMissing;
    // Empty, with `paletteMissing` saying why, when the skin matrices are not
    // read as the backend expects; then first person cannot hide the head.
    std::optional<Palette> palette;
    std::string paletteMissing;
    // Empty, with `guiMissing` saying why, when the GUI is not read as the
    // backend expects; the view is posed without it.
    std::optional<Gui> gui;
    std::string guiMissing;
};

// Throws when the view is not found: without it nothing can be posed.
Found Discover(const cameraunlock::memory::pe::Image& image, const cameraunlock::memory::pe::Rtti& rtti);

// The GUI, or throws saying what was not found.
Gui DiscoverGui(const cameraunlock::memory::pe::Image& image, const cameraunlock::memory::pe::Rtti& rtti);

// The skeleton's layout, or throws saying what was not found. `inverse` is
// the matrix inverse (View inverse).
Skeleton DiscoverSkeleton(const cameraunlock::memory::pe::Image& image, std::uint32_t inverse);

// The skin matrices' layout for the skeleton `skeleton` reads, or throws
// saying what was not found.
Palette DiscoverPalette(const cameraunlock::memory::pe::Image& image, const Skeleton& skeleton);

}  // namespace uht::asobo::found
