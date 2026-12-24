// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <cmath>

#include "check.h"
#include "frame_settings.h"
#include "vr_lean.h"
#include "vr_lens.h"

namespace {

using namespace uht::unity;

bool Near(float a, float b) { return std::fabs(a - b) < 1e-4f; }

void FrameSettingsBits() {
    Bits128 ours, on;
    for (const int bit : {3, 70}) ours.Set(bit);
    on.Set(70);
    CHECK(ours.Has(3) && ours.Has(70) && !ours.Has(4) && !ours.Has(6));

    // A camera with none of its own takes ours alone, whatever it carries in the mask it does not use.
    CameraFrameSettings none;
    none.mask.Set(5);
    none.bits.Set(3);
    none.bits.Set(5);
    CameraFrameSettings with = WithOurs(none, ours, on);
    CHECK(with.custom);
    CHECK(!with.mask.Has(5) && with.mask.Has(3) && with.mask.Has(70));
    CHECK(!with.bits.Has(3) && with.bits.Has(70) && with.bits.Has(5));

    // One with its own keeps those that are not ours.
    CameraFrameSettings own = none;
    own.custom = true;
    own.mask.Set(3);
    with = WithOurs(own, ours, on);
    CHECK(with.custom && with.mask.Has(5) && with.bits.Has(5));
    CHECK(with.mask.Has(3) && !with.bits.Has(3) && with.mask.Has(70) && with.bits.Has(70));
}

void Walls() {
    // 90 degrees both ways: the corner is the square root of 3 off.
    Matrix4x4 lens{};
    lens.At(0, 0) = lens.At(1, 1) = 1;
    CHECK(Near(CornerOf(lens), std::sqrt(3.0f)));
    // To the left as far again as to the right: the far side is what counts, on either side.
    lens.At(0, 2) = -0.5f;
    CHECK(Near(CornerOf(lens), std::sqrt(1 + 2.25f + 1)));
    lens.At(0, 2) = 0.5f;
    CHECK(Near(CornerOf(lens), std::sqrt(1 + 2.25f + 1)));

    // The near clip's corner, a quarter over, and the eye's own place beside the head fit in the profile's radius.
    Standoff s = StandoffOf(0.15f, 0, 2, 0.036f);
    CHECK(Near(s.radius, 0.15f));
    CHECK(Near(s.nearClip * 2 * 1.25f + 0.036f, 0.15f));
    // A near clip that may not come in that far holds the head further off.
    s = StandoffOf(0.15f, 0.1f, 2, 0.036f);
    CHECK(Near(s.radius, 0.286f) && Near(s.nearClip, 0.1f));
}

void Centred() {
    Matrix4x4 lens{};
    lens.At(0, 0) = 0.9f;
    lens.At(1, 1) = 0.8f;
    lens.At(0, 2) = -0.2f;
    lens.At(1, 2) = 0.1f;
    lens.At(2, 2) = -1.01f;
    lens.At(2, 3) = -0.2f;
    lens.At(3, 2) = -1;
    const Matrix4x4 centred = CentredLens(lens, 90, 1.25f);
    CHECK(Near(centred.At(0, 0), 0.8f) && Near(centred.At(1, 1), 1));
    CHECK(centred.At(0, 2) == 0 && centred.At(1, 2) == 0);
    CHECK(centred.At(2, 2) == lens.At(2, 2) && centred.At(2, 3) == lens.At(2, 3) && centred.At(3, 2) == -1);
}

}  // namespace

void RunVrTests() {
    FrameSettingsBits();
    Walls();
    Centred();
}
