// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <cmath>
#include <optional>

#include "check.h"
#include "frame_settings.h"
#include "glass_cameras.h"
#include "inside.h"
#include "own_matrices.h"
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

// A camera of Unity's, told by one number where it stands and by another how wide it sees.
struct Camera {
    float at = 0, field = 60;
    mutable std::optional<Matrix4x4> view, projection, nonJittered, culling;

    static Matrix4x4 Of(float a, float b = 0) {
        Matrix4x4 m{};
        m.m[0] = a;
        m.m[1] = b;
        return m;
    }
    Matrix4x4 View() const { return view.value_or(Of(at)); }
    void SetView(const Matrix4x4& m) const { view = m; }
    void ResetView() const { view.reset(); }
    Matrix4x4 Projection() const { return projection.value_or(Of(field)); }
    void SetProjection(const Matrix4x4& m) const { projection = m; }
    void ResetProjection() const { projection.reset(); }
    Matrix4x4 NonJittered() const { return nonJittered.value_or(Projection()); }
    void SetNonJittered(const Matrix4x4& m) const { nonJittered = m; }
    Matrix4x4 Culling() const { return culling.value_or(Of(Projection().m[0], View().m[0])); }
    void SetCulling(const Matrix4x4& m) const { culling = m; }
    void ResetCulling() const { culling.reset(); }
};

// The camera at an eye, through its lens, through one that is centred and through its own again, and given back.
void ThereAndBack(Camera& cam) {
    const Camera was = cam;
    OwnMatrices own;
    own.Remember(cam);
    // The eye's view follows from its place, but for a camera whose game sets it.
    cam.at = 7;
    cam.field = 95;
    if (own.looks) cam.SetView(Camera::Of(8));
    for (const float lens : {100.0f, 101.0f, 100.0f}) {
        OwnMatrices::LookThrough(cam, Camera::Of(lens));
        CHECK(SameMatrix(cam.Projection(), Camera::Of(lens)) && SameMatrix(cam.NonJittered(), Camera::Of(lens)));
        CHECK(SameMatrix(cam.Culling(), Camera::Of(lens, cam.View().m[0])));
    }
    cam.at = was.at;
    cam.field = was.field;
    own.PutBack(cam);
    CHECK(SameMatrix(cam.View(), was.View()) && SameMatrix(cam.Projection(), was.Projection()));
    CHECK(SameMatrix(cam.NonJittered(), was.NonJittered()) && SameMatrix(cam.Culling(), was.Culling()));
}

// What the game has not set goes on following from where its camera is and how far it zooms; what it has set stays.
void MatricesGivenBack() {
    Camera cam;
    ThereAndBack(cam);
    CHECK(!cam.view && !cam.projection && !cam.nonJittered && !cam.culling);

    cam = {};
    cam.view = Camera::Of(3);
    ThereAndBack(cam);
    CHECK(cam.view && !cam.projection && !cam.nonJittered && !cam.culling);

    // Temporal anti-aliasing's: jittered, and the same without.
    cam = {};
    cam.projection = Camera::Of(61);
    cam.nonJittered = Camera::Of(60);
    ThereAndBack(cam);
    CHECK(!cam.view && cam.projection && cam.nonJittered && !cam.culling);
    cam = {};
    cam.projection = Camera::Of(61);
    ThereAndBack(cam);
    CHECK(cam.projection && !cam.nonJittered);

    cam = {};
    cam.culling = Camera::Of(170);
    ThereAndBack(cam);
    CHECK(!cam.view && !cam.projection && !cam.nonJittered && cam.culling);
}

// Shadows of Doubt's marks are placed in Update, before the frame knows whether the player is inside.
void InsideForScripts() {
    InsideAnswer inside;
    CHECK(!inside.Now() && !inside.ForScripts());
    inside.Say(true);
    inside.Drawn();
    CHECK(!inside.Now() && inside.ForScripts());
    inside.Say(false);
    CHECK(!inside.ForScripts());
}

void SeenInGlass() {
    CHECK(DrawsInGlass(false, true, true, 0, 0));    // the world
    CHECK(DrawsInGlass(false, true, false, -5, 0));  // the sky behind it
    CHECK(!DrawsInGlass(false, false, false, -5, 0));
    CHECK(!DrawsInGlass(false, true, false, 3, 0));  // what is laid over the picture
    CHECK(!DrawsInGlass(true, true, false, -5, 0));  // the gun in the player's hands
    CHECK(DrawsInGlass(false, true, false, 5, 10) && !DrawsInGlass(false, true, false, 10, 10));
}

}  // namespace

void RunVrTests() {
    SeenInGlass();
    InsideForScripts();
    MatricesGivenBack();
    FrameSettingsBits();
    Walls();
    Centred();
}
