// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <Windows.h>

#include <cstdint>
#include <optional>
#include <string>
#include <vector>

#include "decode.h"

// What the backend takes from e2mfc.dll, the MAX-FX engine both games share.
// Everything is found by its exported name, and the fields of a P_BaseObject
// and a P_Camera are read out of the exported functions that use them
// (decode.h), so nothing here is written for one build.
namespace uht::maxfx::game {

struct Engine {
    HMODULE e2mfc = nullptr;
    // P_BaseObject: its matrix to its parent (four rows, the position last),
    // the position, and its parent.
    std::uint32_t rows = 0;
    std::uint32_t position = 0;
    std::uint32_t parent = 0;
    // P_Camera: the horizontal field of view, in radians, and the near plane's distance.
    std::uint32_t fov = 0;
    std::uint32_t frontPlane = 0;
    void* invalidateMatrices = nullptr;  // P_BaseObject::invalidateMatrices, thiscall, no arguments
    void* cameraDestructor = nullptr;    // P_Camera::~P_Camera, thiscall
    void* sceneRender = nullptr;         // P_Scene::render(P_Camera*), thiscall
    void* beginScene = nullptr;          // P_Driver::beginScene(), thiscall
    void* endScene = nullptr;            // P_Driver::endScene(), thiscall
    // P_Driver::swapScreen(const RECT&), thiscall: the frame's end. The other
    // two overloads call it.
    void* swapScreen = nullptr;
};

// What Max Payne 2's X_GameObjectsMFC.dll and X_LevelRuntimeMFC.dll export
// about the level camera. Max Payne keeps X_LevelRuntimeCamera inside its
// exe, which exports none of it, so it has none of this.
struct LevelCamera {
    // Where X_LevelRuntimeCamera keeps its P_Camera: the offset of the address getCamera returns.
    std::uint32_t camera = 0;
    // X_LevelRuntimeObjectBase's own position and 3x3 rotation, the clean
    // view getCamera copies into the P_Camera row for row.
    std::uint32_t position = 0;
    std::uint32_t rotation = 0;
    void* isConstructed = nullptr;     // X_LevelRuntimeCamera::isConstructed() const, thiscall, gives a bool
    void* updateVisibility = nullptr;  // X_LevelRuntimeCamera::updateVisibility(), thiscall: the room and portal walk
};

// What widening a camera's picture to the screen's shape takes from e2mfc.dll.
// The engine works a camera's shape out from its viewport in 640x480 units
// (the largest P_Camera::setViewport takes), not the screen's pixels, so a
// full-screen viewport is drawn at 4:3 and stretched to the screen.
struct Widen {
    void* validate = nullptr;  // P_Camera::validate(), thiscall: works the tangents out from the field of view
    decode::Tangents tangents;
    decode::Flag recalculate;  // set, the camera is worked out again on its next prepare
    decode::Screen screen;
    void* driver = nullptr;     // &P_Driver::m_initializedDriver
    void* getWidth = nullptr;   // P_Driver::getWidth() const, thiscall, pixels
    void* getHeight = nullptr;  // P_Driver::getHeight() const, thiscall, pixels
};

// Finds it all in the loaded e2mfc.dll, or throws saying what is missing.
Engine Find();

// The same for widening, or throws saying what is missing or not the shape it is read from.
Widen FindWiden();

// The level camera's exports where X_GameObjectsMFC.dll is loaded, else
// nothing. Throws when it is loaded and one of them is missing or not the
// shape it is read from.
std::optional<LevelCamera> FindLevelCamera();

// A 4-byte value at `address`, or nothing where it is not committed, readable
// memory (a guard page counts as unreadable, so a stack is never grown by it).
std::optional<std::uint32_t> ReadU32(std::uintptr_t address);

// The classes of the complete object whose vtable is at `object`, from its
// MSVC RTTI: its own first, then its bases. Empty when `object` does not hold
// a vtable with readable RTTI. `offset` is the RTTI's offset of that vtable in
// the complete object (0 for the complete object's own).
std::vector<std::string> Classes(std::uintptr_t object, std::uint32_t* offset = nullptr);

// An exported function, or throws naming it.
void* Export(const wchar_t* module, const char* symbol);

}  // namespace uht::maxfx::game
