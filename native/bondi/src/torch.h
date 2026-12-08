// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include "bondi_math.h"
#include "scan.h"

// Cole's torch turns with the player's head, by the LightMultiplier times the
// head's turn. The game's TorchSystem aims the torch, its beam joint and the
// hand holding it at a world point each update; for the player's, that point
// is carried round the torch hand by the scaled turn for the update, and the
// game's own put back after it.
namespace uht::bondi::torch {

// Finds the player list and the torch's aim, and hooks the aim. Throws when
// either is missing.
void Start(const scan::Image& image);

// Each render frame: the clean and the drawn camera of a frame drawn with the
// head on, or nulls for one drawn without it.
void Frame(const Transform* clean, const Transform* drawn);

}  // namespace uht::bondi::torch
