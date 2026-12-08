// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cameraunlock/math/angle_utils.h>

// The constants the backends' own maths share: pi, and the centimetres per metre between a
// game measured in metres and the shared frame (view_types.h).
namespace uht {

using ::cameraunlock::math::kPi;
inline constexpr double kCmPerMetre = 100.0;

}  // namespace uht
