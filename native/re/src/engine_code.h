// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <vector>

// Reading the running game's own code for the functions no type database names.
namespace uht::re::code {

// Where the function that `at` is in begins, by the game's unwind data; `at` itself where it has none (a leaf).
std::uintptr_t FunctionAt(std::uintptr_t at);
// What the function at `function` calls or leaves for by a relative call or jump, in order.
std::vector<std::uintptr_t> CallsOf(std::uintptr_t function);
// The same with what those call, and so on, `deep` calls down.
std::vector<std::uintptr_t> CallsUnder(std::uintptr_t function, int deep);

// The engine's class of render textures: what makes one, and its loader, which reads a .rtex file from a stream. Found
// by the file's magic number in the loader's code and by the class's table of functions. Throws naming what is missing.
struct RenderTextures {
    void* type = nullptr;
    int loadSlot = 0;
};
RenderTextures FindRenderTextures();

// The engine's function that answers the nearest layer of `type` above a render layer, null where there is none. `type`
// is what the layer's own table of functions answers. Throws where not exactly one is found.
std::uintptr_t FindLayerAbove(const void* type);

// The engine's function that draws a mesh for a render layer, which looks for the layer of `type` above that by itself and
// takes it that there is one.
std::uintptr_t FindMeshDraw(const void* type);

// The engine's function that makes the targets an overlay layer's meshes are drawn into, from the scene that `above` (what
// FindLayerAbove found) answers: (layer, unsigned which). Throws where not exactly one is found.
std::uintptr_t FindMeshTargets(std::uintptr_t above);

// The engine's function that settles which layers the meshes of the HUD are drawn into, just before they are:
// (their list). Throws where not exactly one is found.
std::uintptr_t FindMeshLayers();

// The engine's function that lists an output's layers in the order they draw in: (renderer, output's layer, int* count).
// They have been made and resized by then, and none has drawn. Throws where not exactly one is found.
std::uintptr_t FindLayerList();

// The engine's function that corrects the colours of the scene under an overlay layer and smooths it:
// (layer, list, scene). Throws where not exactly one is found.
std::uintptr_t FindOverScene();

// The engine's function that writes the clearing of a whole colour target to one colour into its list of commands:
// (list, target, float[4] colour, bool). Throws where not exactly one is found.
std::uintptr_t FindClear();

// The engine's function that measures how bright a scene layer's picture is, for the automatic exposure of its tone
// mapping: (tone mapping, list, scene layer, frame, int mode, bool resized). Throws where not exactly one is found.
std::uintptr_t FindMetering();

// The function under `update`, a scene layer's own, that fills in the layer's matrices: the one that calls both `view` and
// `projection`, which answer its camera's. Throws where not exactly one is found.
std::uintptr_t FindMatrices(std::uintptr_t update, std::uintptr_t view, std::uintptr_t projection);

}  // namespace uht::re::code
