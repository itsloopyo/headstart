// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "discover.h"

// The steps Discover runs, in its order: each reads what the steps before it
// filled, and throws, saying what it did not find, as Discover does.
namespace uht::nd::found {

void FindCopy(const Image& image, Found& f);
void FindUpdate(const Image& image, Found& f);
void FindPreviousCamera(const Image& image, Found& f);
void FindReticle(const Image& image, Found& f);
void FindShotRay(const Image& image, Found& f);
void FindReticleLayer(const Image& image, Found& f);

void FindClock(const Image& image, Found& f);
void FindCameraStack(const Image& image, Found& f);

void FindCastJob(const Image& image, Cast& c);
void ReadOpen(const Image& image, Cast& c);
void FindAimProbe(const Image& image, Cast& c);

void FindPlayer(const Image& image, Found& f);
void FindLookAt(const Image& image, Found& f);
void FindGlance(const Image& image, Found& f);
void FindFlashlights(const Image& image, Found& f);
void FindDrawnLight(const Image& image, Found& f);
void FindJoints(const Image& image, Found& f);
void FindMoveFacing(const Image& image, Found& f);

}  // namespace uht::nd::found
