// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <optional>
#include <string>

#include "code.h"

// The view every Asura game draws a frame from. The engine keeps one view
// struct, behind a pointer in its data, that the active camera is published
// into and that culling, the constant buffers and the HUD's projections read.
// It holds the camera's position (three floats) and its rotation (a 3x3 of
// floats stored by rows whose columns are the camera's right, down and
// forward; the world is Y down), then the angles the rotation splits into and
// the frustum. Aliens vs. Predator (2010) keeps the position at +0x00 and the
// rotation at +0x0C, where sniper-elite-v2-remastered-headtracking
// src/camera_hook.cpp RenderWithView writes Sniper Elite V2 Remastered's.
//
// The view's rotation is only ever written through one function, which takes
// the nine floats, copies them in, works out the angles and the frustum from
// them, and returns. It loads the view pointer and copies the nine floats from
// its argument to nine floats in a row in its first few dozen instructions.
// That shape is found here once in the code; it names the pointer, the
// function and where the rotation is kept together.
//
// The position is where the code that takes a world point into the camera's
// frame subtracts three floats in a row, read through the view pointer, from
// the point (subss, or fsub off the x87, at +p, +4 and +8) before it rotates
// the difference.
namespace uht::asura::view {

struct ViewFound {
    Va pointer = 0;      // the global holding the view struct's address
    Va setRotation = 0;  // the function that sets the view's rotation
    // Where the view keeps the rotation's nine floats.
    std::uint32_t rotation = 0;
    // Where it keeps the position's three, or nothing with `positionWhy` when
    // the code does not say: the head then turns the view and does not move it.
    std::optional<std::uint32_t> position;
    std::string positionWhy;
    // The register the setter reads the nine floats through: on x64 rdx (2),
    // after an unused rcx, or rcx (1); on x86 the one stack argument, which
    // its callers pop (cdecl).
    int rotationArg = 0;
    // The view the frame is drawn from: the one the code selects by storing
    // its address in the pointer, a struct in the game's data. The engine
    // points the pointer at others (a shadow's, a reflection's) and back.
    Va mainView = 0;
};

// Throws when no function, or more than one, has the shape, or the main view
// cannot be told.
ViewFound FindView(const Image& image);

// The main view's address: the constant the code stores in `pointer` most
// often. Throws when none is stored, or two are stored equally often.
Va FindMainView(const Image& image, Va pointer);

// Where the view keeps its position: the one offset every subtraction of three
// floats in a row through `pointer` agrees on. Nothing, with `why`, when none
// is found, they disagree, or it overlaps the rotation at `rotation`.
std::optional<std::uint32_t> FindPosition(const Image& image, Va pointer, std::uint32_t rotation, std::string& why);

}  // namespace uht::asura::view
