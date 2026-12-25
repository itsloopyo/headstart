// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <string>
#include <vector>

#include "runtime.h"
#include "stereo_engine.h"
#include "unity_engine.h"
#include "unity_math.h"

namespace uht::unity {

struct Color {
    float r, g, b, a;
};

// What drawing the game for a headset asks of the engine and 3D does not. Everything is looked up when this is made.
class VrEngine {
public:
    // `builtIn` is Unity's own pipeline, which is asked for more.
    VrEngine(Runtime& rt, const Engine& engine, bool builtIn);

    // The members this build has no way to, for the log; empty when the game can be drawn for a headset.
    const std::string& Missing() const { return missing_; }

    // Null draws to the screen.
    void SetTarget(il::Object* cam, il::Object* texture) const { targetSet_.On<void>(cam, texture); }
    void SetField(il::Object* cam, float degrees) const { fieldSet_.On<void>(cam, degrees); }
    float Far(il::Object* cam) const { return far_.On<float>(cam); }
    void SetProjection(il::Object* cam, const Matrix4x4& m) const { projectionSet_.On<void>(cam, m); }
    void ResetProjection(il::Object* cam) const { projectionReset_.On<void>(cam); }
    Matrix4x4 NonJittered(il::Object* cam) const { return nonJittered_.On<Matrix4x4>(cam); }
    void SetNonJittered(il::Object* cam, const Matrix4x4& m) const { nonJitteredSet_.On<void>(cam, m); }
    Matrix4x4 Culling(il::Object* cam) const { return culling_.On<Matrix4x4>(cam); }
    void SetCulling(il::Object* cam, const Matrix4x4& m) const { cullingSet_.On<void>(cam, m); }
    void ResetCulling(il::Object* cam) const { cullingReset_.On<void>(cam); }
    void ResetView(il::Object* cam) const { viewReset_.On<void>(cam); }
    // Clears its part of the picture to a color, where it otherwise draws a sky.
    void ClearsTo(il::Object* cam, const Color& c) const;
    // Whether it lights what the camera draws once that is drawn, which it does with one sample to a pixel. The
    // built-in pipeline's only, as is the next.
    bool Deferred(il::Object* cam) const;
    // The samples to a pixel of the game's own screen.
    int AntiAliasing() const { return antiAliasing_.Call<int>(); }
    Quaternion LocalRotation(il::Object* transform) const { return localRotation_.On<Quaternion>(transform); }
    void SetLocalRotation(il::Object* transform, const Quaternion& q) const { localRotationSet_.On<void>(transform, q); }

    // A texture of the engine's to draw into, holding what would go to a monitor. No scene holds it.
    il::Object* MakeTexture(int width, int height, int depthBits, int samples) const;
    // What was drawn into `from` with several samples to a pixel, into `to`, which has one. A build may have no way to it.
    bool Resolves() const { return static_cast<bool>(resolve_); }
    void Resolve(il::Object* from, il::Object* to) const { resolve_.On<void>(from, to); }
    // Whether its Direct3D texture is there still.
    bool Created(il::Object* texture) const { return created_.On<bool>(texture); }
    // That one. Waits for the render thread.
    void* Native(il::Object* texture) const { return native_.On<void*>(texture); }
    void Destroy(il::Object* o) const { destroy_.Call<void>(o, 0.0f); }
    // With all that is on the same GameObject.
    void DestroyWhole(il::Object* component) const { Destroy(Call<il::Object*>(gameObject_, component)); }

    // Has it bound, as a camera that draws into it does. Null is the screen.
    void Bind(il::Object* texture) const { bind_.Call<void>(texture); }
    // The screen is drawn to next, and holds nothing.
    void ClearScreen() const;

    int FrameRate() const { return frameRate_.Call<int>(); }
    void SetFrameRate(int v) const { frameRateSet_.Call<void>(v); }

private:
    EngineMember Instance(il::Class* c, const char* name, const std::vector<std::string>& params = {});
    // `call` is the engine call under it.
    StaticMember Static(il::Class* c, const char* name, const std::vector<std::string>& params, const std::string& call);
    void Lacks(const std::string& member);

    Runtime& rt_;
    std::string missing_;
    il::Class* renderTexture_ = nullptr;
    EngineMember targetSet_, fieldSet_, far_, projectionSet_, projectionReset_, nonJittered_, nonJitteredSet_, culling_, cullingSet_, cullingReset_,
        viewReset_, clearSet_, backgroundSet_, path_, localRotation_, localRotationSet_, samplesSet_, create_, created_, resolve_, native_, hideFlagsSet_;
    StaticMember destroy_, antiAliasing_, frameRate_, frameRateSet_, bind_, viewport_, clear_, screenWidth_, screenHeight_;
    const il::Method* newTexture_ = nullptr;
    const il::Method* gameObject_ = nullptr;
};

}  // namespace uht::unity
