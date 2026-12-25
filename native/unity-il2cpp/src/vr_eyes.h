// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <functional>
#include <vector>

#include "own_matrices.h"
#include "runtime.h"
#include "stereo_engine.h"
#include "unity_engine.h"
#include "unity_vr.h"
#include "vr_engine.h"

namespace uht::unity {

// One of the game's cameras, for OwnMatrices.
struct CameraMatrices {
    const StereoEngine& calls;
    const VrEngine& vr;
    il::Object* cam;

    Matrix4x4 View() const { return calls.View(cam); }
    void SetView(const Matrix4x4& m) const { calls.SetView(cam, m); }
    void ResetView() const { vr.ResetView(cam); }
    Matrix4x4 Projection() const { return calls.Projection(cam); }
    void SetProjection(const Matrix4x4& m) const { vr.SetProjection(cam, m); }
    void ResetProjection() const { vr.ResetProjection(cam); }
    Matrix4x4 NonJittered() const { return vr.NonJittered(cam); }
    void SetNonJittered(const Matrix4x4& m) const { vr.SetNonJittered(cam, m); }
    Matrix4x4 Culling() const { return vr.Culling(cam); }
    void SetCulling(const Matrix4x4& m) const { vr.SetCulling(cam, m); }
    void ResetCulling() const { vr.ResetCulling(cam); }
};

// The game's cameras at one of the player's eyes and then the other, each through that eye's lens, and as the game
// had them after that.
//
// The transform is what a pipeline lights and fogs from, and HDRP looks from nothing else, so that is what goes to
// the eye. What hangs under a camera (the gun in the player's hands) is held where it was, and the cameras under it
// go along: they draw a part of its picture.
class VrEyes {
public:
    VrEyes(Runtime& rt, const Engine& engine, const StereoEngine& calls, const VrEngine& vr) : rt_(rt), engine_(engine), calls_(calls), vr_(vr) {}

    // How near a camera may cut off what is close to it.
    struct Near {
        // The first camera's own clip distance to start from.
        float first = 0;
        // No camera's is further than this.
        float most = 0;
    };
    // Before the first eye. `follow` go to the eyes as the first of them does, the camera the head moves. `views` draw,
    // those of `toScreen` to the screen.
    void Begin(const std::vector<il::Object*>& follow, const std::vector<il::Object*>& views, const std::vector<bool>& toScreen, const Near& nearest);

    struct Eye {
        Placed at;
        // What it sees between two clip distances.
        std::function<Matrix4x4(float nearPlane, float farPlane)> lens;
        // The vertical field of view that holds all of that, in a picture this much wider than high.
        float field = 0;
        float aspect = 0;
        // What the cameras that draw to the screen draw into meanwhile.
        il::Object* target = nullptr;
    };
    void LookFrom(const Eye& eye);
    void CentreLens(bool centred);
    // Something of the game's may have set the lens back from the field of view before a camera draws.
    void BeforeCamera(il::Object* cam);

    // After the last eye, and wherever it stops part-way.
    void End();
    bool AtEye() const { return atEye_; }

private:
    struct Stood {
        il::Object* transform;
        Vector3 local;
        Quaternion localTurn;
        Placed at;
        bool goes;
        GcHold hold;
    };
    struct Own {
        il::Object* cam;
        GcHold hold;
        // Whether it follows the head and has depth, and so sees through the eye's lens.
        bool sees = false;
        bool toScreen = false;
        Rect part{};
        // The rest is only of those that see through it.
        float nearPlane = 0, field = 0;
        OwnMatrices matrices;
        // At the eyes.
        float eyeNear = 0;
    };

    Own& Remember(il::Object* cam);
    void RememberLens(Own& o) const;
    void Follow(il::Object* cam);
    Matrix4x4 LensOf(const Own& o) const;
    void PutLens(const Own& o, const Matrix4x4& lens) const;
    void PutBack(const Own& o) const;

    Runtime& rt_;
    const Engine& engine_;
    const StereoEngine& calls_;
    const VrEngine& vr_;
    // Each parent ahead of its children, and first the camera the head moves.
    std::vector<Stood> stood_;
    std::vector<Own> own_;
    Eye eye_;
    bool atEye_ = false;
};

}  // namespace uht::unity
