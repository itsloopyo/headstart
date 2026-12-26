// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <d3d9.h>

#include <optional>
#include <span>

namespace uht::stereo {

// A step an engine draws over one view of a picture that has room for two, as a rectangle of four corners in what Direct3D
// is to draw into. Its shader may take a corner for the place in the view, to know which way a pixel looks (the sun's haze
// in Mirror's Edge), and is wrong for both views then. A game with one view in a picture of its size has it right.

// Whether it hands the position it is given straight on and multiplies it by a matrix as well.
bool LooksByPosition(std::span<const DWORD> vertexShader);

// Where in `viewport` such a rectangle is drawn, or nothing where it is all of it, or no rectangle on whole pixels.
std::optional<D3DVIEWPORT9> ViewOfQuad(const void* vertices, UINT stride, const D3DVIEWPORT9& viewport);

// From here on every such step is drawn with its view for the viewport and that view's own corners: the same pixels, by
// the right place in the view. It stays on for good, as an engine keeps the larger picture once it has made one. Throws
// std::runtime_error.
void DrawQuadsByTheirViews(IDirect3DDevice9* device);

}  // namespace uht::stereo
