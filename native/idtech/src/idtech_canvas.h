// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstddef>
#include <cstdint>
#include <optional>
#include <vector>

#include <cameraunlock/memory/memory_view.h>

// DOOM: The Dark Ages draws its HUD from idUi canvases, not Flash: an
// idUIWidget's view holds a shape handle, and each canvas keeps its shapes in
// two pools of columns, one value per shape in each (idUiShapePool, the
// template, and idUiShapePerViewDataPool, what one view draws). Neither pool
// is in the type tables; both have RTTI. What was read in the game
// (DOOMTheDarkAges.exe 1.12.62.0, w-doom-darkages-2 run 11, 2026-11-09):
// - a handle is the canvas's tag in its high dword, whose low 16 bits are the
//   canvas id, and the shape's index in its low dword (the reticle screen was
//   0x404000ee_00000044); the dword at +0xC of each pool is its canvas id;
// - the template pool has a column of parent handles, and the reticles of the
//   weapons are children of the reticle screen;
// - the per-view pool has a column of 64-byte matrices, rows of four floats
//   with the translation last, one per shape in the canvas root's space. Each
//   is the shape's whole placement, not relative to its parent, and stays as
//   written until the layout changes it; the column is handed to the GPU each
//   frame. Adding 5 to the x translation of the reticle screen and every shape
//   under it moved the crosshair 338 px right on a 1280 px frame.
// The columns are told apart here by what they hold, not by where they are.
namespace uht::idtech::canvas {

inline std::uint32_t CanvasIdOf(std::uint64_t handle) { return static_cast<std::uint32_t>(handle >> 32) & 0xFFFF; }
inline std::uint32_t IndexOf(std::uint64_t handle) { return static_cast<std::uint32_t>(handle); }

// A column: where in the pool its pointer is, and the data it points at.
struct Column {
    std::int32_t at = 0;
    std::uintptr_t data = 0;
};

// How far apart the objects of an array of `object`'s class are: the
// distance to the nearest object before or after it, up to `most` bytes,
// whose first qword is `vtable` too. The pools of every canvas are kept in
// such an array, and neither pool's size is in the type tables.
std::optional<std::size_t> Stride(const cameraunlock::memory::Memory& mem, std::uintptr_t object, std::uintptr_t vtable, std::size_t most);

// The pool's column pointers: every qword in [pool + from, pool + to) that is
// a readable pointer outside the pool itself.
std::vector<Column> ColumnsOf(const cameraunlock::memory::Memory& mem, std::uintptr_t pool, std::int32_t from, std::int32_t to);

// How many values of `size` bytes fit in `c` before the next column's data
// begins: the columns of a pool are laid out one after another (both pools
// read in the game, run 11). 0 when no column follows it, or when more than
// kMostSlots would fit, which is a pointer into something else following it.
inline constexpr std::size_t kMostSlots = 0x10000;
std::size_t Capacity(const std::vector<Column>& columns, const Column& c, std::size_t size);

// The template pool's column of parent handles: the 8-byte column whose
// entry for each of `children` (at least two) is `parent`.
std::optional<Column> ParentColumn(const cameraunlock::memory::Memory& mem, const std::vector<Column>& columns, std::uint64_t parent,
                                   const std::vector<std::uint32_t>& children);

// A placement read from the matrix column: x and y scale, x and y
// translation, row-major rows of four with the translation last.
struct Placement {
    float sx = 0, sy = 0, tx = 0, ty = 0;
};
inline constexpr std::size_t kMatrixSize = 64;
inline constexpr std::size_t kTxAt = 3 * sizeof(float);
inline constexpr std::size_t kTyAt = 7 * sizeof(float);

// The matrix at `at` when it is one: finite, its last row (0, 0, 0, 1), no
// shear between x and y, and positive x and y scale.
std::optional<Placement> PlacementAt(const cameraunlock::memory::Memory& mem, std::uintptr_t at);

// The canvas root's width and height in the units its shapes are placed in.
// The root is drawn centred, so its translation is half its scaled size,
// left (negative x) and up (positive y).
struct Size {
    float width = 0, height = 0;
};
std::optional<Size> RootSize(const Placement& root);

// The per-view pool's matrix column: the column whose entries for `root`
// and `screen` are placements and whose root entry gives RootSize.
std::optional<Column> MatrixColumn(const cameraunlock::memory::Memory& mem, const std::vector<Column>& columns, std::uint32_t root, std::uint32_t screen);

// The indices, ascending, of `top` and of every shape under it: each slot of the parent
// column, up to `capacity` (nothing past kMostSlots), whose chain of parents
// reaches `top`. A parent handle of another canvas, or an index past
// `capacity`, ends a chain.
std::vector<std::uint32_t> Subtree(const cameraunlock::memory::Memory& mem, const Column& parents, std::size_t capacity, std::uint64_t top);

// Where a value we last wrote `base` plus a shift into stands without our
// shift: `base` while it still holds what we `wrote`, what it holds once the
// game has written it anew. Keeping the base, not taking the shift back out,
// leaves no rounding to build up frame after frame.
inline float Base(float holds, float wrote, float base) { return holds == wrote ? base : holds; }

}  // namespace uht::idtech::canvas
