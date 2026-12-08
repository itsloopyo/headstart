// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <string>

// Field offsets read out of the first bytes of e2mfc.dll's exported
// functions, so no build's layout is written down here. Each takes the bytes
// at the function's start and gives the offset, or nothing when the code is
// not the shape it reads.
namespace uht::maxfx::decode {

// P_BaseObject::getPosition (an export of e2mfc.dll), a getter that only
// returns the address of `this` + P. P is where the object's position, the
// last row of its matrix to its parent, is kept. Any getter of that shape
// reads the same way.
std::optional<std::uint32_t> Position(const std::uint8_t* code, std::size_t size);

// X_LevelRuntimeCamera::getCamera: where the level camera keeps its
// P_Camera, the offset from `this` of the address it returns (an export of
// Max Payne 2's X_GameObjectsMFC.dll).
std::optional<std::uint32_t> CameraMember(const std::uint8_t* code, std::size_t size);

// P_BaseObject::calculateObjectToWorldMatrix (an export of e2mfc.dll): the
// parent pointer, the field it loads and tests for null before the parent's
// own matrix is worked out.
std::optional<std::uint32_t> Parent(const std::uint8_t* code, std::size_t size);

// P_BaseObject::calculateObjectToWorldMatrix again: where the object's matrix
// to its parent starts, the one member whose address it takes
// (`lea r, [this+M]`, `this` copied out of ECX first) that holds `position`.
// The matrix is a 4x3 one, three rows of rotation and the position last, so
// the position has to be its fourth row; nothing when it is not, or when the
// code is not that shape.
std::optional<std::uint32_t> Rows(const std::uint8_t* code, std::size_t size, std::uint32_t position);

// P_Camera::setFOV (an export of e2mfc.dll): the field of view, the first
// field of `this` it loads or compares on the x87 stack. It is the horizontal
// angle in radians, the angle the camera's x scale is the tangent of half of,
// and the y scale that times the viewport's height over its width.
std::optional<std::uint32_t> Fov(const std::uint8_t* code, std::size_t size);

// P_Camera::setFrontPlane (an export of e2mfc.dll): the near plane's
// distance, the first field of `this` it loads, onto the x87 stack (Max
// Payne's fld) or into EAX or EDX (Max Payne 2's mov) to compare the new
// value with, and later stores the new value to.
std::optional<std::uint32_t> FrontPlane(const std::uint8_t* code, std::size_t size);

// P_Camera::prepare (an export of e2mfc.dll): the first function it calls,
// P_Camera::validate, which is not exported; nothing when it calls none
// before it returns.
const std::uint8_t* FirstCall(const std::uint8_t* code, std::size_t size);

// P_Camera::validate: where it keeps the tangents of half the view's width and
// height. The width's is the first field of `this` it stores to (fst or fstp)
// after the fptan, and the height's the next one it stores with fstp.
struct Tangents {
    std::uint32_t width = 0, height = 0;
};
std::optional<Tangents> HalfTangents(const std::uint8_t* code, std::size_t size);

// P_Camera::setFOV again: the flag that has the camera worked out again on its
// next prepare, the first `or byte [this+F], M` it does.
struct Flag {
    std::uint32_t offset = 0;
    std::uint8_t mask = 0;
};
std::optional<Flag> RecalculateFlag(const std::uint8_t* code, std::size_t size);

// P_Camera::setViewport(float, float, float, float) (an export of e2mfc.dll):
// the screen its viewport is given in, the two nonzero floats it stores to
// fixed addresses as the largest x and y it takes. The picture's shape is
// worked out on that screen, so it is drawn at that shape on any other.
struct Screen {
    float width = 0, height = 0;
};
std::optional<Screen> ViewportScreen(const std::uint8_t* code, std::size_t size);

// A static exported function the profile reads as a gate: `?name@Class@@SI_NXZ`
// or `@@SA_NXZ`, a static member taking nothing and giving a bool. "" when
// `symbol` is one, else what is wrong.
std::string StaticBoolProblem(const std::string& symbol);

// The class or struct name in an MSVC type descriptor's decorated name
// (".?AVX_Camera@@" is X_Camera, ".?AUtagRECT@@" tagRECT), or "" when it is
// neither.
std::string ClassName(const std::string& decorated);

}  // namespace uht::maxfx::decode
