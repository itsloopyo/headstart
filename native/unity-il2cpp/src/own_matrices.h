// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstring>

#include "unity_math.h"

namespace uht::unity {

inline bool SameMatrix(const Matrix4x4& a, const Matrix4x4& b) { return std::memcmp(&a, &b, sizeof(a)) == 0; }

// What a camera sees through, as the game has it. Each matrix follows from the camera's place and field of view until
// something sets it, and one that did so far is given back doing so: set to what it was, it would stay at that for good.
//
// `cam` has View, SetView and ResetView, and the same three of Projection and Culling; and NonJittered, which follows
// from the projection, and SetNonJittered, after which it no longer does whatever is reset.
struct OwnMatrices {
    Matrix4x4 view{}, projection{}, nonJittered{}, culling{};
    // Set by the game.
    bool looks = false, projects = false, culls = false;

    // Leaves the culling matrix following from the rest, whoever set it.
    template <class Camera>
    void Remember(const Camera& cam) {
        view = cam.View();
        projection = cam.Projection();
        nonJittered = cam.NonJittered();
        culling = cam.Culling();
        cam.ResetView();
        looks = !SameMatrix(cam.View(), view);
        if (looks) cam.SetView(view);
        cam.ResetProjection();
        projects = !SameMatrix(cam.Projection(), projection);
        if (projects) cam.SetProjection(projection);
        cam.ResetCulling();
        culls = !SameMatrix(cam.Culling(), culling);
    }

    // While the camera is at an eye.
    template <class Camera>
    static void LookThrough(const Camera& cam, const Matrix4x4& lens) {
        cam.SetProjection(lens);
        if (!SameMatrix(cam.NonJittered(), lens)) cam.SetNonJittered(lens);
    }

    // Once the camera's place and field of view are the game's again.
    template <class Camera>
    void PutBack(const Camera& cam) const {
        cam.ResetView();
        if (looks) cam.SetView(view);
        cam.ResetProjection();
        if (projects) cam.SetProjection(projection);
        if (!SameMatrix(cam.NonJittered(), nonJittered)) cam.SetNonJittered(nonJittered);
        cam.ResetCulling();
        if (culls) cam.SetCulling(culling);
    }
};

}  // namespace uht::unity
