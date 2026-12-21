// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <cmath>

#include "game_math.h"
#include "rw_entity_cull.h"

namespace uht::rw::entity_cull {

double FullAngleDeg(double halfExtent) { return 2.0 * std::atan(halfExtent) * 180.0 / kPi; }

void MarkNotDrawn(std::uint32_t& flags, std::int32_t& lastDrawn) {
    flags &= ~kDrawnBit;
    --lastDrawn;
}

bool Verdicts::Sphere(std::uintptr_t entity, bool clean, bool drawn) {
    entity_ = entity;
    clean_ = clean;
    drawn_ = drawn;
    return clean || drawn;
}

Verdicts::Box Verdicts::Left(std::uintptr_t entity) const {
    // An object the game draws wherever it is has no sphere test, and its box is tested as the game tests it.
    if (entity != entity_) return {true, false};
    return {clean_, drawn_};
}

bool Verdicts::BoxResult(std::uintptr_t entity, bool clean, bool drawn) {
    if (!clean && drawn) onlyDrawn_.push_back(entity);
    entity_ = 0;
    return clean || drawn;
}

void Verdicts::Clear() {
    entity_ = 0;
    onlyDrawn_.clear();
}

}  // namespace uht::rw::entity_cull
