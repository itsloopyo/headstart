// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "vr_engine.h"

#include <algorithm>
#include <iterator>
#include <stdexcept>

namespace uht::unity {
namespace {

// HideFlags.HideAndDontSave.
constexpr int kHideAndDontSave = 61;
// CameraClearFlags.SolidColor.
constexpr int kSolidColor = 2;
// RenderingPath.DeferredLighting and DeferredShading.
constexpr int kDeferred[] = {2, 3};

}  // namespace

VrEngine::VrEngine(Runtime& rt, const Engine& engine, bool builtIn) : rt_(rt) {
    const std::string number = "System.Single", whole = "System.Int32", yes = "System.Boolean", matrix = "UnityEngine.Matrix4x4";
    il::Class* camera = engine.CameraClass();
    targetSet_ = Instance(camera, "set_targetTexture", {"UnityEngine.RenderTexture"});
    fieldSet_ = Instance(camera, "set_fieldOfView", {number});
    far_ = Instance(camera, "get_farClipPlane");
    projectionSet_ = Instance(camera, "set_projectionMatrix", {matrix});
    projectionReset_ = Instance(camera, "ResetProjectionMatrix");
    nonJittered_ = Instance(camera, "get_nonJitteredProjectionMatrix");
    nonJitteredSet_ = Instance(camera, "set_nonJitteredProjectionMatrix", {matrix});
    culling_ = Instance(camera, "get_cullingMatrix");
    cullingSet_ = Instance(camera, "set_cullingMatrix", {matrix});
    cullingReset_ = Instance(camera, "ResetCullingMatrix");
    viewReset_ = Instance(camera, "ResetWorldToCameraMatrix");
    localRotation_ = Instance(engine.TransformClass(), "get_localRotation");
    localRotationSet_ = Instance(engine.TransformClass(), "set_localRotation", {"UnityEngine.Quaternion"});

    renderTexture_ = rt.Require(kCoreModule, "UnityEngine", "RenderTexture");
    newTexture_ = rt.MethodOf(renderTexture_, ".ctor", {whole, whole, whole}, false);
    if (!newTexture_ || !newTexture_->pointer) Lacks("UnityEngine.RenderTexture constructor");
    samplesSet_ = Instance(renderTexture_, "set_antiAliasing", {whole});
    create_ = Instance(renderTexture_, "Create");
    created_ = Instance(renderTexture_, "IsCreated");
    // The managed method, or the engine call under it, which goes by another name.
    resolve_ = EngineMember::Find(rt, renderTexture_, "ResolveAntiAliasedSurface", {"UnityEngine.RenderTexture"});
    if (!resolve_) resolve_ = EngineMember::Find(rt, renderTexture_, "ResolveAATo", {"UnityEngine.RenderTexture"});
    native_ = Instance(rt.Require(kCoreModule, "UnityEngine", "Texture"), "GetNativeTexturePtr");
    il::Class* object = rt.Require(kCoreModule, "UnityEngine", "Object");
    hideFlagsSet_ = Instance(object, "set_hideFlags", {"UnityEngine.HideFlags"});
    gameObject_ = rt.MethodOf(rt.Require(kCoreModule, "UnityEngine", "Component"), "get_gameObject", 0, false);
    if (!gameObject_ || !gameObject_->pointer) Lacks("UnityEngine.Component.get_gameObject");
    destroy_ = Static(object, "Destroy", {"UnityEngine.Object", number}, "UnityEngine.Object::Destroy");

    bind_ = Static(renderTexture_, "set_active", {"UnityEngine.RenderTexture"}, "UnityEngine.RenderTexture::SetActive");
    il::Class* gl = rt.Require(kCoreModule, "UnityEngine", "GL");
    viewport_ = Static(gl, "Viewport", {"UnityEngine.Rect"}, "UnityEngine.GL::Viewport");
    clear_ = Static(gl, "GLClear", {yes, yes, "UnityEngine.Color", number}, "UnityEngine.GL::GLClear");
    il::Class* screen = rt.Require(kCoreModule, "UnityEngine", "Screen");
    screenWidth_ = Static(screen, "get_width", {}, "UnityEngine.Screen::get_width");
    screenHeight_ = Static(screen, "get_height", {}, "UnityEngine.Screen::get_height");

    il::Class* application = rt.Require(kCoreModule, "UnityEngine", "Application");
    frameRate_ = Static(application, "get_targetFrameRate", {}, "UnityEngine.Application::get_targetFrameRate");
    frameRateSet_ = Static(application, "set_targetFrameRate", {whole}, "UnityEngine.Application::set_targetFrameRate");
    clearSet_ = Instance(camera, "set_clearFlags", {"UnityEngine.CameraClearFlags"});
    backgroundSet_ = Instance(camera, "set_backgroundColor", {"UnityEngine.Color"});
    if (!builtIn) return;
    path_ = Instance(camera, "get_actualRenderingPath");
    antiAliasing_ = Static(rt.Require(kCoreModule, "UnityEngine", "QualitySettings"), "get_antiAliasing", {}, "UnityEngine.QualitySettings::get_antiAliasing");
}

void VrEngine::Lacks(const std::string& member) { missing_ += (missing_.empty() ? "" : ", ") + member; }

EngineMember VrEngine::Instance(il::Class* c, const char* name, const std::vector<std::string>& params) {
    const EngineMember m = EngineMember::Find(rt_, c, name, params);
    if (!m) Lacks(rt_.FullName(c) + "." + name);
    return m;
}

StaticMember VrEngine::Static(il::Class* c, const char* name, const std::vector<std::string>& params, const std::string& call) {
    const StaticMember m = StaticMember::Find(rt_, c, name, params, call);
    if (!m) Lacks(rt_.FullName(c) + "." + name);
    return m;
}

il::Object* VrEngine::MakeTexture(int width, int height, int depthBits, int samples) const {
    il::Object* made = rt_.Api().object_new(renderTexture_);
    const GcHold hold(rt_.Api(), made);
    Call<void>(newTexture_, made, width, height, depthBits);
    hideFlagsSet_.On<void>(made, kHideAndDontSave);
    if (samples > 1) samplesSet_.On<void>(made, samples);
    // It has no Direct3D texture until it is created.
    if (!create_.On<bool>(made)) throw std::runtime_error("Unity made no texture of " + std::to_string(width) + " x " + std::to_string(height));
    return made;
}

void VrEngine::ClearsTo(il::Object* cam, const Color& c) const {
    clearSet_.On<void>(cam, kSolidColor);
    backgroundSet_.On<void>(cam, c);
}

bool VrEngine::Deferred(il::Object* cam) const { return std::ranges::find(kDeferred, path_.On<int>(cam)) != std::end(kDeferred); }

void VrEngine::ClearScreen() const {
    Bind(nullptr);
    // It clears no more than the viewport, which is still that of the last camera.
    viewport_.Call<void>(Rect{0, 0, static_cast<float>(screenWidth_.Call<int>()), static_cast<float>(screenHeight_.Call<int>())});
    clear_.Call<void>(true, true, Color{0, 0, 0, 0}, 1.0f);
}

}  // namespace uht::unity
