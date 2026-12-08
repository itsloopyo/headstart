// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <functional>
#include <string>
#include <vector>

// Finds the game's scene RwCamera with no game data: the camera objects that
// pointers in the executable's writable sections reach (GTA keeps its scene
// camera in a global), else the camera objects on the heap, of which the one
// whose frame buffer is a camera raster the size of the game's window is the
// scene camera. Mirror, shadow and reflection cameras draw into camera
// texture rasters and are left alone.
namespace uht::rw::discovery {

struct Camera {
    std::uintptr_t object = 0;
    std::vector<std::uintptr_t> globals;  // where the image keeps a pointer to it
    int width = 0, height = 0;            // its frame buffer raster
    std::uint8_t rasterType = 0;
};

using IsReadable = std::function<bool(std::uintptr_t address, std::size_t size)>;
using IsCode = std::function<bool(std::uintptr_t address)>;

// `object` is an RwCamera: type 4, a frame of type 0, its update and sync
// callbacks in the game's code, a perspective or parallel projection and a
// raster to draw into. `out` gets its raster.
bool LooksLikeCamera(std::uintptr_t object, const IsReadable& readable, const IsCode& code, Camera& out);

// How far the type-4 objects in `spans` got through the checks above, with
// the bytes of the ones that got furthest: what to read when a game's
// cameras are not found.
std::string Census(const std::vector<std::pair<std::uintptr_t, std::size_t>>& spans, const IsReadable& readable, const IsCode& code);

// The cameras the pointers in `spans` reach, each with every place it was reached from.
std::vector<Camera> FromPointers(const std::vector<std::pair<std::uintptr_t, std::size_t>>& spans, const IsReadable& readable,
                                 const IsCode& code);

// The camera objects lying in `spans` themselves.
std::vector<Camera> FromObjects(const std::vector<std::pair<std::uintptr_t, std::size_t>>& spans, const IsReadable& readable,
                                const IsCode& code);

// The scene camera among `found`: drawing into a camera raster as large as
// the window's client area, or the largest camera raster when none matches
// the window. Zero, with `why`, when there is none or two tie.
std::uintptr_t ChooseScene(const std::vector<Camera>& found, int clientWidth, int clientHeight, std::string& why);

}  // namespace uht::rw::discovery
