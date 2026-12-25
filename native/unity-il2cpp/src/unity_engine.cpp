// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "unity_engine.h"

#include <Windows.h>

#include <stdexcept>

namespace uht::unity {
namespace {

const il::Method* Compiled(const il::Method* m) { return m && m->pointer ? m : nullptr; }

}  // namespace

Engine::Engine(Runtime& rt) : rt_(rt) {
    camera_ = rt.Require(kCoreModule, "UnityEngine", "Camera");
    transform_ = rt.Require(kCoreModule, "UnityEngine", "Transform");
    component_ = rt.Require(kCoreModule, "UnityEngine", "Component");
    gameObject_ = rt.Require(kCoreModule, "UnityEngine", "GameObject");
    il::Class* object = rt.Require(kCoreModule, "UnityEngine", "Object");
    behaviour_ = rt.Require(kCoreModule, "UnityEngine", "Behaviour");
    il::Class* time = rt.Require(kCoreModule, "UnityEngine", "Time");
    il::Class* cursor = rt.Require(kCoreModule, "UnityEngine", "Cursor");
    il::Class* sceneManager = rt.Require(kCoreModule, "UnityEngine.SceneManagement", "SceneManager");
    il::Class* scene = rt.Require(kCoreModule, "UnityEngine.SceneManagement", "Scene");
    il::Class* graphics = rt.Require(kCoreModule, "UnityEngine.Rendering", "GraphicsSettings");

    cameraMain_ = rt.RequireMethod(camera_, "get_main", {}, true);
    componentTransform_ = rt.RequireMethod(component_, "get_transform", {}, false);
    componentGetComponent_ = rt.RequireMethod(component_, "GetComponent", {"System.Type"}, false);
    gameObjectTransform_ = rt.RequireMethod(gameObject_, "get_transform", {}, false);
    gameObjectGetComponent_ = rt.RequireMethod(gameObject_, "GetComponent", {"System.Type"}, false);
    getPosition_ = rt.RequireMethod(transform_, "get_position", {}, false);
    getRotation_ = rt.RequireMethod(transform_, "get_rotation", {}, false);
    setPosition_ = rt.RequireMethod(transform_, "set_position", {"UnityEngine.Vector3"}, false);
    setRotation_ = rt.RequireMethod(transform_, "set_rotation", {"UnityEngine.Quaternion"}, false);
    fov_ = rt.RequireMethod(camera_, "get_fieldOfView", {}, false);
    nearGet_ = rt.RequireMethod(camera_, "get_nearClipPlane", {}, false);
    nearSet_ = rt.RequireMethod(camera_, "set_nearClipPlane", {"System.Single"}, false);
    orthographic_ = rt.RequireMethod(camera_, "get_orthographic", {}, false);
    enabled_ = rt.RequireMethod(behaviour_, "get_enabled", {}, false);
    name_ = rt.RequireMethod(object, "get_name", {}, false);
    timeScale_ = rt.RequireMethod(time, "get_timeScale", {}, true);
    frameCount_ = rt.RequireMethod(time, "get_frameCount", {}, true);
    // A build can strip either (Gang Beasts has no Cursor.get_visible); the cursor gate says which source it reads.
    cursorVisible_ = Compiled(rt.MethodOf(cursor, "get_visible", std::vector<std::string>{}, true));
    cursorLock_ = Compiled(rt.MethodOf(cursor, "get_lockState", std::vector<std::string>{}, true));
    // A build can strip SceneManager.GetActiveScene() (Shadows of Doubt); only a scene gate
    // reads it, and the backend decides at load what a profile without it gets.
    activeScene_ = Compiled(rt.MethodOf(sceneManager, "GetActiveScene", std::vector<std::string>{}, true));
    sceneName_ = Compiled(rt.MethodOf(scene, "get_name", std::vector<std::string>{}, false));
    if (!activeScene_)
        activeSceneCall_ = reinterpret_cast<ActiveSceneCall>(rt.Api().resolve_icall("UnityEngine.SceneManagement.SceneManager::GetActiveScene_Injected"));
    if (!sceneName_)
        sceneNameCall_ = reinterpret_cast<SceneNameCall>(rt.Api().resolve_icall("UnityEngine.SceneManagement.Scene::GetNameInternal"));
    currentPipeline_ = rt.RequireMethod(graphics, "get_currentRenderPipeline", {}, true);
    // Unity 2023.1 added FindFirstObjectByType and deprecated FindObjectOfType; a
    // build keeps whichever its game calls.
    findObject_ = rt.MethodOf(object, "FindObjectOfType", std::vector<std::string>{"System.Type"}, true);
    if (!findObject_) findObject_ = rt.MethodOf(object, "FindFirstObjectByType", std::vector<std::string>{"System.Type"}, true);
    // Some builds keep only the overloads with an inactive-objects argument (Trailmakers, Unity 6000.3).
    if (!findObject_)
        findObject_ = rt.MethodOf(object, "FindObjectOfType", std::vector<std::string>{"System.Type", "System.Boolean"}, true);
    if (!findObject_)
        findObject_ = rt.MethodOf(object, "FindFirstObjectByType", std::vector<std::string>{"System.Type", "UnityEngine.FindObjectsInactive"}, true);
}

bool Engine::CursorVisible() const {
    if (cursorVisible_) return Call<bool>(cursorVisible_);
    CURSORINFO info{sizeof(info)};
    if (!GetCursorInfo(&info)) throw std::runtime_error("GetCursorInfo failed: error " + std::to_string(GetLastError()));
    return (info.flags & CURSOR_SHOWING) != 0;
}

std::string Engine::CursorSource() const {
    const std::string lock = cursorLock_ ? "Cursor.lockState" : "no lock state, as this build has no Cursor.lockState, so a shown cursor alone holds the pose";
    if (cursorVisible_) return "Cursor.visible and " + lock;
    return "Windows' cursor (GetCursorInfo), as this build has no Cursor.visible, and " + lock;
}

il::Object* Engine::CameraOf(const Value& v) const {
    if (v.Null()) return nullptr;
    const il::Api& api = rt_.Api();
    if (v.klass == camera_ || api.class_is_subclass_of(v.klass, camera_, false)) return v.object;
    il::Object* type = TypeObject(camera_);
    il::Object* found = nullptr;
    if (api.class_is_subclass_of(v.klass, component_, false)) found = Call<il::Object*>(componentGetComponent_, v.object, type);
    else if (v.klass == gameObject_) found = Call<il::Object*>(gameObjectGetComponent_, v.object, type);
    return Live(found);
}

il::Object* Engine::TransformOfValue(const Value& v) const {
    if (v.Null()) return nullptr;
    const il::Api& api = rt_.Api();
    if (v.klass == transform_ || api.class_is_subclass_of(v.klass, transform_, false)) return v.object;
    if (api.class_is_subclass_of(v.klass, component_, false)) return Call<il::Object*>(componentTransform_, v.object);
    if (v.klass == gameObject_) return Call<il::Object*>(gameObjectTransform_, v.object);
    return nullptr;
}

il::Object* Engine::TypeObject(il::Class* c) const {
    const il::Api& api = rt_.Api();
    return api.type_get_object(api.class_get_type(c));
}

il::Object* Engine::Live(il::Object* o) const { return o && !rt_.Destroyed(o) ? o : nullptr; }

const il::Method* Engine::Lazy(const il::Method*& slot, il::Class* c, const char* name, const std::vector<std::string>& params) const {
    if (!slot) slot = rt_.RequireMethod(c, name, params, false);
    return slot;
}

Quaternion Engine::LocalRotation(il::Object* transform) const {
    return Call<Quaternion>(Lazy(getLocalRotation_, transform_, "get_localRotation", {}), transform);
}

void Engine::SetLocalRotation(il::Object* transform, Quaternion q) const {
    Call<void>(Lazy(setLocalRotation_, transform_, "set_localRotation", {"UnityEngine.Quaternion"}), transform, q);
}

bool Engine::IsChildOf(il::Object* transform, il::Object* parent) const {
    return Call<bool>(Lazy(isChildOf_, transform_, "IsChildOf", {"UnityEngine.Transform"}), transform, parent);
}

bool Engine::ActiveAndEnabled(il::Object* behaviour) const {
    return Call<bool>(Lazy(activeAndEnabled_, behaviour_, "get_isActiveAndEnabled", {}), behaviour);
}

Matrix4x4 Engine::WorldToCameraMatrix(il::Object* cam) const {
    return Call<Matrix4x4>(Lazy(viewGet_, camera_, "get_worldToCameraMatrix", {}), cam);
}

void Engine::SetWorldToCameraMatrix(il::Object* cam, Matrix4x4 m) const {
    Call<void>(Lazy(viewSet_, camera_, "set_worldToCameraMatrix", {"UnityEngine.Matrix4x4"}), cam, m);
}

void Engine::ResetWorldToCameraMatrix(il::Object* cam) const {
    Call<void>(Lazy(viewReset_, camera_, "ResetWorldToCameraMatrix", {}), cam);
}

Matrix4x4 Engine::ProjectionMatrix(il::Object* cam) const {
    return Call<Matrix4x4>(Lazy(projectionGet_, camera_, "get_projectionMatrix", {}), cam);
}

void Engine::SetFieldOfView(il::Object* cam, float v) const {
    Call<void>(Lazy(fovSet_, camera_, "set_fieldOfView", {"System.Single"}), cam, v);
}

bool Engine::ResetProjectionMatrix(il::Object* cam) const {
    if (!projectionResetLooked_) {
        projectionResetLooked_ = true;
        projectionReset_ = rt_.MethodOf(camera_, "ResetProjectionMatrix", std::vector<std::string>{}, false);
    }
    if (!projectionReset_) return false;
    Call<void>(projectionReset_, cam);
    return true;
}

void Engine::SetOrthographic(il::Object* cam, bool v) const {
    Call<void>(Lazy(orthographicSet_, camera_, "set_orthographic", {"System.Boolean"}), cam, v);
}

il::Object* Engine::Parent(il::Object* transform) const {
    return Live(Call<il::Object*>(Lazy(parent_, transform_, "get_parent", {}), transform));
}

il::Object* Engine::ComponentOf(il::Object* component, il::Class* type) const {
    return Live(Call<il::Object*>(componentGetComponent_, component, TypeObject(type)));
}

void Engine::LookUpComponentsInChildren() const {
    componentsInChildren_ = rt_.MethodOf(component_, "GetComponentsInChildren", std::vector<std::string>{"System.Type", "System.Boolean"}, false);
    if (componentsInChildren_) return;
    // Builds that strip the wrapper (Viewfinder) keep the internal call every GetComponents* goes through.
    componentsInternal_ = rt_.RequireMethod(gameObject_, "GetComponentsInternal",
                                            {"System.Type", "System.Boolean", "System.Boolean", "System.Boolean", "System.Boolean", "System.Object"}, false);
    componentGameObject_ = rt_.RequireMethod(component_, "get_gameObject", {}, false);
}

std::vector<il::Object*> Engine::ComponentsInChildren(il::Object* component, il::Class* type, bool inactive) const {
    il::Object* typeObject = TypeObject(type);
    if (!componentsInChildren_ && !componentsInternal_) LookUpComponentsInChildren();
    il::Array* array = nullptr;
    if (componentsInChildren_) {
        array = Call<il::Array*>(componentsInChildren_, component, typeObject, inactive);
    } else {
        // type, an array of `type`, recursive, inactive ones too, not reversed, no list to fill.
        il::Object* go = Call<il::Object*>(componentGameObject_, component);
        array = Call<il::Array*>(componentsInternal_, go, typeObject, true, true, inactive, false, static_cast<il::Object*>(nullptr));
    }
    std::vector<il::Object*> out;
    if (!array) return out;
    auto** items = static_cast<il::Object**>(il::Elements(array));
    const std::uint32_t length = il::Length(array);
    for (std::uint32_t i = 0; i < length; ++i)
        if (Live(items[i])) out.push_back(items[i]);
    return out;
}

bool Engine::FindAllCameras() const {
    allCameras_ = Compiled(rt_.MethodOf(camera_, "get_allCameras", std::vector<std::string>{}, true));
    if (allCameras_) return true;
    // One build looked at has these two and not that.
    allCamerasCount_ = Compiled(rt_.MethodOf(camera_, "get_allCamerasCount", std::vector<std::string>{}, true));
    getAllCameras_ = Compiled(rt_.MethodOf(camera_, "GetAllCameras", std::vector<std::string>{"UnityEngine.Camera[]"}, true));
    return allCamerasCount_ && getAllCameras_ && rt_.Api().array_new;
}

il::Array* Engine::AllCameras() const {
    if (allCameras_) return Call<il::Array*>(allCameras_);
    il::Array* const all = rt_.Api().array_new(camera_, static_cast<std::uintptr_t>(Call<int>(allCamerasCount_)));
    Call<int>(getAllCameras_, all);
    return all;
}

std::string Engine::SceneSource() const {
    std::string scene = activeScene_ ? "SceneManager.GetActiveScene()"
                        : activeSceneCall_ ? "the engine call SceneManager::GetActiveScene_Injected, as this build stripped SceneManager.GetActiveScene()"
                                           : "nothing: this build stripped SceneManager.GetActiveScene() and has no engine call SceneManager::GetActiveScene_Injected";
    std::string name = sceneName_ ? "Scene.name"
                       : sceneNameCall_ ? "the engine call Scene::GetNameInternal, as this build stripped Scene.name"
                                        : "nothing: this build stripped Scene.name and has no engine call Scene::GetNameInternal";
    return "the active scene from " + scene + ", its name from " + name;
}

std::string Engine::ActiveSceneName() const {
    if (!CanReadScene()) throw std::runtime_error("the active scene cannot be read: " + SceneSource());
    Scene s{};
    if (activeScene_) s = Call<Scene>(activeScene_);
    else activeSceneCall_(&s);
    il::String* name = sceneName_ ? Call<il::String*>(sceneName_, &s) : sceneNameCall_(s.handle);
    return il::Utf8(name);
}

il::Object* Engine::PipelineAsset() const { return Live(Call<il::Object*>(currentPipeline_)); }

std::string Engine::RenderPipeline() const {
    il::Object* asset = PipelineAsset();
    return asset ? rt_.ClassName(asset->klass) : std::string{};
}

il::Object* Engine::FindObject(il::Class* type) const {
    if (!findObject_) throw std::runtime_error("find() needs Object.FindObjectOfType or FindFirstObjectByType, and this build has neither");
    const il::Api& api = rt_.Api();
    // The second argument, for the two-argument overloads (a one-argument call reads only the first):
    // false and FindObjectsInactive.Exclude are both 0, active objects only.
    std::int32_t inactive = 0;
    void* args[] = {TypeObject(type), &inactive};
    il::Object* exception = nullptr;
    il::Object* found = api.runtime_invoke(findObject_, nullptr, args, &exception);
    if (exception) throw std::runtime_error(std::string("UnityEngine.Object.") + api.method_get_name(findObject_) + " threw " + rt_.FullName(exception->klass));
    return Live(found);
}

}  // namespace uht::unity
