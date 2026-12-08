// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <string>

#include "dti.h"
#include "image.h"

// Dev builds only (UHT_DEV_INPUT): with watch.txt beside the DLL naming
// classes one a line, logs every number field of each one's object (the one
// its static pointer holds) and then each change, four times a second. For
// finding the fields a profile's gates read.
namespace uht::mtf::dev {

void StartWatch(const std::wstring& dir, const image::Image& img, const dti::Registry& reg);

// registry.txt beside the DLL (dev builds only): the classes our registry walk
// found, with each one's parent, size and vtables, for choosing a profile's paths.
void WriteClasses(const std::wstring& dir, const image::Image& img, const dti::Registry& reg);

}  // namespace uht::mtf::dev
