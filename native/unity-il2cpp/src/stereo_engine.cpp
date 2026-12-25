// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "stereo_engine.h"

namespace uht::unity {
namespace {

// CameraClearFlags.Nothing.
constexpr int kClearNothing = 4;
// ColorSpace.Linear.
constexpr int kLinear = 1;
// Cameras in a row with one viewport share a buffer that reaches the screen after the last of them
// (seen in Unity 2019.4), so with theirs this one would take the picture before it is there. What is in
// its own viewport is written back once more after that, into the HUD's layer: a corner this many pixels wide.
constexpr float kCorner = 2;

// Unity 6 names every call this way that takes an object of the engine's, and only it does where nothing else goes by pointer.
bool TakesNative(Runtime& rt) {
    static const bool native = rt.Api().resolve_icall("UnityEngine.Behaviour::get_enabled_Injected") != nullptr;
    return native;
}

}  // namespace

StaticMember StaticMember::Find(Runtime& rt, il::Class* c, const char* name, const std::vector<std::string>& params, const std::string& call) {
    StaticMember m;
    m.rt_ = &rt;
    m.method_ = c ? rt.MethodOf(c, name, params, true) : nullptr;
    if (m.method_ && !m.method_->pointer) m.method_ = nullptr;
    void* const plain = m.method_ ? nullptr : rt.Api().resolve_icall(call.c_str());
    void* const injected = m.method_ ? nullptr : rt.Api().resolve_icall((call + "_Injected").c_str());
    m.route_ = RouteOf(m.method_ != nullptr, plain != nullptr, injected != nullptr, TakesNative(rt));
    m.call_ = plain ? plain : injected;
    return m;
}

EngineMember EngineMember::Find(Runtime& rt, il::Class* c, const char* name, const std::vector<std::string>& params) {
    EngineMember m;
    m.rt_ = &rt;
    m.method_ = rt.MethodOf(c, name, params, false);
    if (m.method_ && !m.method_->pointer) m.method_ = nullptr;
    const std::string call = rt.FullName(c) + "::" + name;
    void* const plain = m.method_ ? nullptr : rt.Api().resolve_icall(call.c_str());
    void* const injected = m.method_ ? nullptr : rt.Api().resolve_icall((call + "_Injected").c_str());
    m.route_ = RouteOf(m.method_ != nullptr, plain != nullptr, injected != nullptr, TakesNative(rt));
    m.call_ = plain ? plain : injected;
    return m;
}

StereoEngine::StereoEngine(Runtime& rt, const Engine& engine) : rt_(rt), engine_(engine) {
    il::Class* camera = engine.CameraClass();
    targetTexture_ = Instance(camera, "get_targetTexture");
    targetDisplay_ = Instance(camera, "get_targetDisplay");
    depth_ = Instance(camera, "get_depth");
    depthSet_ = Instance(camera, "set_depth", {"System.Single"});
    rect_ = Instance(camera, "get_rect");
    rectSet_ = Instance(camera, "set_rect", {"UnityEngine.Rect"});
    mask_ = Instance(camera, "get_cullingMask");
    maskSet_ = Instance(camera, "set_cullingMask", {"System.Int32"});
    clearSet_ = Instance(camera, "set_clearFlags", {"UnityEngine.CameraClearFlags"});
    orthographicSet_ = Instance(camera, "set_orthographic", {"System.Boolean"});
    hdr_ = Instance(camera, "get_allowHDR");
    hdrSet_ = Instance(camera, "set_allowHDR", {"System.Boolean"});
    render_ = Instance(camera, "Render");
    path_ = Instance(camera, "get_renderingPath");
    pathSet_ = Instance(camera, "set_renderingPath", {"UnityEngine.RenderingPath"});
    projection_ = Instance(camera, "get_projectionMatrix");
    view_ = Instance(camera, "get_worldToCameraMatrix");
    viewSet_ = Instance(camera, "set_worldToCameraMatrix", {"UnityEngine.Matrix4x4"});
    if (!engine.FindAllCameras()) Lacks("UnityEngine.Camera.allCameras");

    il::Class* behaviour = rt.Require(kCoreModule, "UnityEngine", "Behaviour");
    enabledSet_ = Instance(behaviour, "set_enabled", {"System.Boolean"});
    activeAndEnabled_ = Instance(behaviour, "get_isActiveAndEnabled");

    il::Class* transform = engine.TransformClass();
    engine.LookUpComponentsInChildren();
    childCount_ = Instance(transform, "get_childCount");
    child_ = Managed(transform, "GetChild", {"System.Int32"}, false);
    localPosition_ = Instance(transform, "get_localPosition");
    localPositionSet_ = Instance(transform, "set_localPosition", {"UnityEngine.Vector3"});

    hideFlagsSet_ = Instance(rt.Require(kCoreModule, "UnityEngine", "Object"), "set_hideFlags", {"UnityEngine.HideFlags"});
    gameObject_ = rt.Require(kCoreModule, "UnityEngine", "GameObject");
    newGameObject_ = Managed(gameObject_, ".ctor", {"System.String"}, false);
    addComponent_ = Managed(gameObject_, "AddComponent", {"System.Type"}, false);
    il::Class* screen = rt.Require(kCoreModule, "UnityEngine", "Screen");
    screenWidth_ = Managed(screen, "get_width", {}, true);
    screenHeight_ = Managed(screen, "get_height", {}, true);
    bindTarget_ = Managed(rt.Require(kCoreModule, "UnityEngine", "RenderTexture"), "set_active", {"UnityEngine.RenderTexture"}, true);

    colorSpace_ = rt.MethodOf(rt.Require(kCoreModule, "UnityEngine", "QualitySettings"), "get_activeColorSpace", std::vector<std::string>{}, true);
    if (!colorSpace_ || !colorSpace_->pointer) {
        colorSpace_ = nullptr;
        colorSpaceCall_ = reinterpret_cast<int (*)()>(rt.Api().resolve_icall("UnityEngine.QualitySettings::get_activeColorSpace"));
        if (!colorSpaceCall_) Lacks("UnityEngine.QualitySettings.activeColorSpace");
    }

    // The managed GL.IssuePluginEvent only checks its argument before it makes this call, and is stripped
    // from every game looked at (Sons of the Forest, Gang Beasts, Blue Prince).
    issueEvent_ = reinterpret_cast<void (*)(void*, int)>(rt.Api().resolve_icall("UnityEngine.GL::GLIssuePluginEvent"));
    if (!issueEvent_) Lacks("UnityEngine.GL.IssuePluginEvent");
}

void StereoEngine::Lacks(const std::string& member) { missing_ += (missing_.empty() ? "" : ", ") + member; }

EngineMember StereoEngine::Instance(il::Class* c, const char* name, const std::vector<std::string>& params) {
    const EngineMember m = EngineMember::Find(rt_, c, name, params);
    if (!m) Lacks(rt_.FullName(c) + "." + name);
    return m;
}

const il::Method* StereoEngine::Managed(il::Class* c, const char* name, const std::vector<std::string>& params, bool isStatic) {
    const il::Method* m = rt_.MethodOf(c, name, params, isStatic);
    if (m && m->pointer) return m;
    Lacks(rt_.FullName(c) + "." + name);
    return nullptr;
}

std::vector<il::Object*> StereoEngine::Cameras(GcHold& hold) const {
    il::Array* const array = engine_.AllCameras();
    hold = GcHold(rt_.Api(), reinterpret_cast<il::Object*>(array));
    auto** items = static_cast<il::Object**>(il::Elements(array));
    return {items, items + il::Length(array)};
}

il::Object* StereoEngine::MakeEmptyCamera(il::Class* with) const {
    const il::Api& api = rt_.Api();
    il::Object* go = api.object_new(gameObject_);
    Call<void>(newGameObject_, go, api.string_new("Headstart 3D"));
    Hide(go);
    il::Object* cam = Call<il::Object*>(addComponent_, go, engine_.TypeObject(engine_.CameraClass()));
    SetEnabled(cam, false);
    clearSet_.On<void>(cam, kClearNothing);
    maskSet_.On<void>(cam, 0);
    orthographicSet_.On<void>(cam, true);
    SetRect(cam, {0, 0, kCorner / static_cast<float>(ScreenWidth()), kCorner / static_cast<float>(ScreenHeight())});
    SetHdr(cam, false);
    if (with) Call<il::Object*>(addComponent_, go, engine_.TypeObject(with));
    return cam;
}

bool StereoEngine::Linear() const { return (colorSpace_ ? Call<int>(colorSpace_) : colorSpaceCall_()) == kLinear; }

void StereoEngine::OnRenderThread(void(__stdcall* callback)(int), int id) const {
    issueEvent_(reinterpret_cast<void*>(callback), id);
}

}  // namespace uht::unity
