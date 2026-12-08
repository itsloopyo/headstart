// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <string>

#include "dti.h"
#include "image.h"

// Dev builds only (UHT_DEV_INPUT): counts the calls into the vtables of the
// camera classes (everything under uCamera) and of the systems named in
// `systems`, logs the counts every 10 s, and with census.go beside the DLL
// logs three frames' calls in order (Direct3D 9 Present between frames) and
// logs the words of each object they were called on. For mapping a new MT Framework game.
namespace uht::mtf::dev {

void StartCensus(const std::wstring& dir, const image::Image& img, const dti::Registry& reg);

}  // namespace uht::mtf::dev
