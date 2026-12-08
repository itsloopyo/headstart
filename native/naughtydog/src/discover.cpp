// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "discover.h"

#include <cstdio>
#include <stdexcept>

#include "discover_steps.h"

namespace uht::nd::found {

std::string Hex(std::uint64_t v) {
    char b[32];
    std::snprintf(b, sizeof(b), "0x%llX", static_cast<unsigned long long>(v));
    return b;
}

std::uint64_t NameHash(const char* name) {
    std::uint64_t h = 0xCBF29CE484222325ull;
    for (const char* p = name; *p; ++p) {
        h ^= static_cast<unsigned char>(*p);
        h *= 0x100000001B3ull;
    }
    return h;
}

Found Discover(const Image& image) {
    Found f;
    FindCopy(image, f);
    FindUpdate(image, f);
    FindPreviousCamera(image, f);
    FindReticle(image, f);
    try {
        FindShotRay(image, f);
    } catch (const std::exception& e) {
        f.reticle.shotRayMissing = e.what();
    }
    try {
        FindReticleLayer(image, f);
    } catch (const std::exception& e) {
        f.reticle.layerMissing = e.what();
    }
    FindClock(image, f);
    FindCameraStack(image, f);
    FindCastJob(image, f.cast);
    ReadOpen(image, f.cast);
    FindAimProbe(image, f.cast);
    FindPlayer(image, f);
    FindLookAt(image, f);
    try {
        FindGlance(image, f);
    } catch (const std::exception& e) {
        f.lookAt.glanceMissing = e.what();
    }
    FindFlashlights(image, f);
    try {
        FindDrawnLight(image, f);
    } catch (const std::exception& e) {
        f.flashlights.drawnMissing = e.what();
    }
    FindJoints(image, f);
    FindMoveFacing(image, f);
    return f;
}

}  // namespace uht::nd::found
