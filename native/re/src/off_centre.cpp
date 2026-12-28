// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "off_centre.h"

#include <algorithm>
#include <cmath>

#include "eyes_math.h"

namespace uht::re {
namespace {

// Matrices lie at whole registers.
constexpr std::size_t kStep = 4, kCells = 16;

// Its depth column is left out: a layer keeps sets for other near and far planes too.
bool Same(const float* at, const Mat4& m) {
    for (int row = 0; row < 4; ++row)
        for (const int column : {0, 1, 3})
            if (!(std::fabs(at[row * 4 + column] - m.m[row][column]) <= 1e-3f + 1e-4f * std::fabs(m.m[row][column]))) return false;
    return true;
}

}  // namespace

void OffCentre::Look(std::span<const float> layer, const Mat4& withView, const std::optional<Mat4>& before, const Mat4& projection) {
    for (std::size_t at = 0; at + kCells <= layer.size(); at += kStep) {
        const float* const cells = &layer[at];
        const bool seen = Same(cells, withView) || (before && Same(cells, *before));
        if (!seen && !Same(cells, projection)) continue;
        if (std::ranges::none_of(places_, [&](const Place& p) { return p.at == at; })) places_.push_back({at, seen});
    }
}

int OffCentre::Give(std::span<float> layer, int eye, const Mat4& view, const Mat4& projection) {
    const float right = projection.m[2][0], up = projection.m[2][1];
    if (right == 0 && up == 0) {
        before_[eye].reset();
        return 0;
    }
    Mat4 centred = projection;
    centred.m[2][0] = centred.m[2][1] = 0;
    const Mat4 withView = eyes::Times(view, centred);
    if (!Looked()) {
        ++calls_;
        Look(layer, withView, before_[eye], centred);
    }
    before_[eye] = withView;
    int given = 0;
    for (const Place& p : places_) {
        if (p.at + kCells > layer.size()) continue;
        float* const cells = &layer[p.at];
        if (p.withView) {
            // Clip w is -z, which the third row of the projection multiplies.
            for (int row = 0; row < 4; ++row) {
                cells[row * 4] -= right * cells[row * 4 + 3];
                cells[row * 4 + 1] -= up * cells[row * 4 + 3];
            }
        } else {
            cells[8] = right;
            cells[9] = up;
        }
        ++given;
    }
    return given;
}

}  // namespace uht::re
