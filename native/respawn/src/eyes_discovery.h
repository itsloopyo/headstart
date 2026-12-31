// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <array>
#include <cstddef>
#include <cstdint>
#include <vector>

#include "discovery.h"

// What drawing a frame once for each eye needs of client.dll and materialsystem_dx11.dll, read from their code as
// discovery.h has the rest. Each of these throws with what was not found.
namespace uht::respawn {

struct EyesFound {
    // Render's steps before RenderView, for a view that was built again.
    Va prepare = 0;                         // of one view: the anti-aliasing's shift and the matrix for both
    std::array<std::uint32_t, 3> views{};   // which it is called for, from CViewRender's `this`
    std::uint32_t setUpSlot = 0;            // byte offset in the vtable, of what takes the main view once it is built
    // Where the updater puts the HUD's rectangle once the main view is built: four 32-bit numbers, from `this`.
    std::uint32_t hudRect = 0;
    // Byte offsets in a render context's vtable of what Render tells it before a RenderView: 1 to the first, which picks what
    // is drawn on until the scene is done, and 0 to the second.
    std::uint32_t drawsOn = 0, clears = 0;
    Va beginJobs = 0;                       // opens the job group that RenderView closes
    // RenderView's own steps, all direct calls.
    Va hudElements = 0;                     // HudElements(layer, block); with kHudLayer the scene is done and no HUD is drawn yet
    Va endElements = 0;                     // what the game ends a frame of the HUD's elements with, once RenderView is over
    Va hint = 0;                            // what is drawn right after the crosshair is handed in
    Va antiAliasing = 0;                    // AntiAliasing(rect, colour**, motion**, int*), which answers what it wrote into
    Va exposure = 0;                        // eases the exposure on by the frame's time
    Va particles = 0;                       // Simulate(this, float seconds, bool late), which RenderView calls with `late` set
    // Frame(this, float now, float seconds, int tick) of the client's scripts, run once in RenderView, after the elements in the
    // world and the cockpit are laid out.
    Va scripts = 0;
    std::uint32_t effectsSlot = 0;          // byte offset in the effects list's vtable: Draw(this, view, double seconds)
    Va effects = 0;                         // and what is there, which moves each effect on by that much and then draws it
    Va nearPlane = 0;                       // float(this): the setting r_nearz, which the picture's last effects ask for
    // The render views that are no part of CViewRender: the held gun's, its effects' two and the cockpit's.
    std::vector<Va> ownViews;
    // In the CViewSetup, beside tanFov: the lenses of the gun and the cockpit, and the picture's height by its width.
    std::array<std::uint32_t, 2> ownLenses{};
    std::uint32_t shape = 0;
    Va materialSystem = 0;                  // the global its interface is kept in
    std::uint32_t contextSlot = 0;          // byte offset in that one's vtable, of what answers this thread's render context
};

// Which of HudElements' layers is the HUD over the picture. The ones before it are in the world and on the gun.
inline constexpr std::uint32_t kHudLayer = 4;
// A render view keeps the last frame's view and projection matrices here, one after the other.
inline constexpr std::uint32_t kLastMatrices = 0x100;

EyesFound FindEyes(const Image& client, const RenderFound& render, const CrosshairFound& crosshair);

// How a call gets onto the thread that draws, and where a texture of the engine's has its Direct3D ones.
struct MaterialsFound {
    std::uint32_t queued = 0;        // byte offset in a render context's vtable of a method with no arguments that is queued
    Va queuedMethod = 0;             // the queued context's
    Va queuedContext = 0, directContext = 0;  // the vtables of a context that queues, and of one that does not
    std::uint32_t inner = 0;         // the queued context: the one whose method is called later
    std::uint32_t handleSlot = 0;    // byte offset in a texture's vtable: std::int16_t Handle(this, int frame)
    Va textures = 0;                 // the global that has the blocks of 128 of them, by handle
    Va firstHandle = 0;              // an std::int16_t taken off a handle first
    std::uint32_t textureSize = 0;   // of one of those
};

// A texture's record: its ID3D11ShaderResourceView, and how many there are to a block.
inline constexpr std::size_t kTexturePicture = 0x18, kTexturesInBlock = 128;

MaterialsFound FindMaterials(const Image& materials);

// How engine.dll counts the layers of the HUD's elements. A layer has one buffer that it is built into and drawn from, so a
// build waits until what was queued before the last end of a frame is drawn.
struct ElementsFound {
    Va endFrame = 0;  // void(): ends a frame of them
    Va begun = 0;     // the global with a bit for each layer begun since then
};
// The layers RenderView builds and draws each time it runs: 1 is the display on the held gun, 7 the marks on targets.
inline constexpr std::uint32_t kViewLayers = 1u << 1 | 1u << 2 | 1u << 3 | 1u << kHudLayer | 1u << 7;
// Begun once and drawn by whatever comes in the frame.
inline constexpr std::uint32_t kFrameLayers = 1u << 0;

// What one RenderView began that is in neither. Built twice a frame it would stop the thread that draws within 128 frames.
constexpr std::uint32_t StrayLayers(std::uint32_t before, std::uint32_t after) { return after & ~before & ~kViewLayers & ~kFrameLayers; }

ElementsFound FindElements(const Image& engine);

}  // namespace uht::respawn
