// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "engine_member.h"
#include "runtime.h"
#include "stereo_layers.h"
#include "unity_engine.h"
#include "unity_math.h"

namespace uht::unity {

// Keeps a managed object from the collector, which does not look in this DLL's memory.
class GcHold {
public:
    GcHold() = default;
    GcHold(const il::Api& api, il::Object* o) : api_(&api), handle_(api.gchandle_new(o, false)) {}
    GcHold(GcHold&& other) noexcept : api_(std::exchange(other.api_, nullptr)), handle_(other.handle_) {}
    GcHold& operator=(GcHold&& other) noexcept {
        std::swap(api_, other.api_);
        std::swap(handle_, other.handle_);
        return *this;
    }
    ~GcHold() {
        if (api_) api_->gchandle_free(handle_);
    }

private:
    const il::Api* api_ = nullptr;
    std::uint32_t handle_ = 0;
};

// One member of the engine's, through whichever of the ways in engine_member.h this build has.
class EngineMember {
public:
    // Of an instance. False when the build has no way to it.
    static EngineMember Find(Runtime& rt, il::Class* c, const char* name, const std::vector<std::string>& params = {});
    explicit operator bool() const { return route_ != Route::None; }

    template <class R, class... A>
    R On(il::Object* self, const A&... args) const {
        if (route_ == Route::Compiled) return Call<R>(method_, self, args...);
        return CallEngine<R>(call_, Given(self), Given(args)...);
    }

private:
    template <class T>
    T Given(const T& v) const {
        return v;
    }
    void* Given(il::Object* o) const { return route_ == Route::InjectedPointer ? rt_->Native(o) : o; }

    Runtime* rt_ = nullptr;
    Route route_ = Route::None;
    const il::Method* method_ = nullptr;
    void* call_ = nullptr;
};

// The same of a static one, which may take the engine's own objects.
class StaticMember {
public:
    // `call` is the engine call under it, which may go by another name. False when the build has no way to it.
    static StaticMember Find(Runtime& rt, il::Class* c, const char* name, const std::vector<std::string>& params, const std::string& call);
    explicit operator bool() const { return route_ != Route::None; }

    template <class R, class... A>
    R Call(const A&... args) const {
        if (route_ == Route::Compiled) return unity::Call<R>(method_, args...);
        return CallEngineStatic<R>(call_, Given(args)...);
    }

private:
    template <class T>
    T Given(const T& v) const {
        return v;
    }
    void* Given(il::Object* o) const { return route_ == Route::InjectedPointer ? rt_->Native(o) : o; }

    Runtime* rt_ = nullptr;
    Route route_ = Route::None;
    const il::Method* method_ = nullptr;
    void* call_ = nullptr;
};

// What 3D asks of the engine and the head pose does not. Everything is looked up when this is made, so
// 3D is known to be possible before a game is told it has it.
class StereoEngine {
public:
    StereoEngine(Runtime& rt, const Engine& engine);

    // The members this build has no way to, for the log; empty when 3D can be drawn.
    const std::string& Missing() const { return missing_; }

    // The enabled cameras, held for as long as `hold` is.
    std::vector<il::Object*> Cameras(GcHold& hold) const;
    // Whether a camera draws into the game's own window.
    bool ToScreen(il::Object* cam) const { return !targetTexture_.On<void*>(cam) && targetDisplay_.On<int>(cam) == 0; }
    bool ToTexture(il::Object* cam) const { return targetTexture_.On<void*>(cam) != nullptr; }
    float Depth(il::Object* cam) const { return depth_.On<float>(cam); }
    void SetDepth(il::Object* cam, float v) const { depthSet_.On<void>(cam, v); }
    unity::Rect Rect(il::Object* cam) const { return rect_.On<unity::Rect>(cam); }
    void SetRect(il::Object* cam, const unity::Rect& r) const { rectSet_.On<void>(cam, r); }
    int CullingMask(il::Object* cam) const { return mask_.On<int>(cam); }
    bool Hdr(il::Object* cam) const { return hdr_.On<bool>(cam); }
    void SetHdr(il::Object* cam, bool v) const { hdrSet_.On<void>(cam, v); }
    void SetEnabled(il::Object* cam, bool v) const { enabledSet_.On<void>(cam, v); }
    bool ActiveAndEnabled(il::Object* cam) const { return activeAndEnabled_.On<bool>(cam); }
    void Render(il::Object* cam) const { render_.On<void>(cam); }
    int RenderingPath(il::Object* cam) const { return path_.On<int>(cam); }
    void SetRenderingPath(il::Object* cam, int v) const { pathSet_.On<void>(cam, v); }
    Matrix4x4 Projection(il::Object* cam) const { return projection_.On<Matrix4x4>(cam); }
    Matrix4x4 View(il::Object* cam) const { return view_.On<Matrix4x4>(cam); }
    void SetView(il::Object* cam, const Matrix4x4& m) const { viewSet_.On<void>(cam, m); }

    int ChildCount(il::Object* transform) const { return childCount_.On<int>(transform); }
    il::Object* Child(il::Object* transform, int i) const { return Call<il::Object*>(child_, transform, i); }
    Vector3 LocalPosition(il::Object* transform) const { return localPosition_.On<Vector3>(transform); }
    void SetLocalPosition(il::Object* transform, const Vector3& p) const { localPositionSet_.On<void>(transform, p); }

    // A camera that draws nothing, in the corner of the screen, not yet enabled. No scene holds it. `with` is a
    // component it is to have beside it.
    il::Object* MakeEmptyCamera(il::Class* with = nullptr) const;

    // No scene holds it, and a scene load leaves it alone.
    void Hide(il::Object* o) const { hideFlagsSet_.On<void>(o, kHideAndDontSave); }

    int ScreenWidth() const { return Call<int>(screenWidth_); }
    int ScreenHeight() const { return Call<int>(screenHeight_); }
    // What is drawn or read next is the screen's.
    void BindScreen() const { Call<void>(bindTarget_, static_cast<il::Object*>(nullptr)); }

    // Whether the game blends in linear light.
    bool Linear() const;

    // Runs `callback` with `id` on the thread that draws, once it has drawn all that is asked for so far.
    void OnRenderThread(void(__stdcall* callback)(int), int id) const;

private:
    // HideFlags.HideAndDontSave.
    static constexpr int kHideAndDontSave = 61;

    EngineMember Instance(il::Class* c, const char* name, const std::vector<std::string>& params = {});
    // A static method of the engine's managed code; null, and among the missing, when the build has none.
    const il::Method* Managed(il::Class* c, const char* name, const std::vector<std::string>& params, bool isStatic);
    void Lacks(const std::string& member);

    Runtime& rt_;
    const Engine& engine_;
    std::string missing_;

    EngineMember targetTexture_, targetDisplay_, depth_, depthSet_, rect_, rectSet_, mask_, maskSet_, clearSet_, orthographicSet_, hdr_, hdrSet_,
        render_, path_, pathSet_, projection_, view_, viewSet_, enabledSet_, activeAndEnabled_, childCount_, localPosition_, localPositionSet_, hideFlagsSet_;
    const il::Method* allCameras_ = nullptr;
    const il::Method* child_ = nullptr;
    il::Class* gameObject_ = nullptr;
    const il::Method* newGameObject_ = nullptr;
    const il::Method* addComponent_ = nullptr;
    const il::Method* screenWidth_ = nullptr;
    const il::Method* screenHeight_ = nullptr;
    const il::Method* bindTarget_ = nullptr;
    const il::Method* colorSpace_ = nullptr;
    int (*colorSpaceCall_)() = nullptr;
    void (*issueEvent_)(void*, int) = nullptr;
};

}  // namespace uht::unity
