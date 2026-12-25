// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <string>
#include <vector>

#include "il2cpp_api.h"
#include "runtime.h"
#include "unity_math.h"

// The UnityEngine calls the backend makes, through the compiled code of the
// engine's own managed methods. Each is looked up once, at startup or on first
// use, and a build that stripped one the backend cannot do without throws there,
// naming it.
namespace uht::unity {

template <class R, class... A>
R Call(const il::Method* m, A... args) {
    using Fn = R (*)(A..., const il::Method*);
    return reinterpret_cast<Fn>(m->pointer)(args..., m);
}

struct Scene {
    int handle;
};

class Engine {
public:
    explicit Engine(Runtime& rt);

    il::Class* CameraClass() const { return camera_; }
    il::Class* TransformClass() const { return transform_; }

    il::Object* MainCamera() const { return Call<il::Object*>(cameraMain_); }
    il::Object* TransformOf(il::Object* component) const { return Call<il::Object*>(componentTransform_, component); }
    // A Camera from a Camera, another Component or a GameObject; null for anything else.
    il::Object* CameraOf(const Value& v) const;
    // A Transform from a Transform, a Component or a GameObject; null for anything else.
    il::Object* TransformOfValue(const Value& v) const;

    Vector3 Position(il::Object* transform) const { return Call<Vector3>(getPosition_, transform); }
    Quaternion Rotation(il::Object* transform) const { return Call<Quaternion>(getRotation_, transform); }
    void SetPosition(il::Object* transform, Vector3 p) const { Call<void>(setPosition_, transform, p); }
    void SetRotation(il::Object* transform, Quaternion q) const { Call<void>(setRotation_, transform, q); }
    // These and the setters below are looked up the first time a feature calls them, so a
    // build that stripped one refuses that feature and not the whole backend.
    Quaternion LocalRotation(il::Object* transform) const;
    void SetLocalRotation(il::Object* transform, Quaternion q) const;
    il::Object* Parent(il::Object* transform) const;
    bool IsChildOf(il::Object* transform, il::Object* parent) const;
    // The component of `type` on a component's GameObject, or null.
    il::Object* ComponentOf(il::Object* component, il::Class* type) const;
    // Every component of `type` on a component's GameObject and under it, on inactive ones too if asked.
    std::vector<il::Object*> ComponentsInChildren(il::Object* component, il::Class* type, bool inactive = false) const;
    // Finds this build's way to that; throws when it has none.
    void LookUpComponentsInChildren() const;
    // The array Camera.allCameras answers. False from the first where this build has no way to it.
    bool FindAllCameras() const;
    il::Array* AllCameras() const;

    float FieldOfView(il::Object* cam) const { return Call<float>(fov_, cam); }
    void SetFieldOfView(il::Object* cam, float v) const;
    // Camera.ResetProjectionMatrix, so a projection the game set before the render (temporal
    // antialiasing's jitter) is built again from the FOV; false where the build strips it.
    bool ResetProjectionMatrix(il::Object* cam) const;
    float NearClip(il::Object* cam) const { return Call<float>(nearGet_, cam); }
    void SetNearClip(il::Object* cam, float v) const { Call<void>(nearSet_, cam, v); }
    // Looked up on first use: an HDRP build (Sons of the Forest) can strip them, and only
    // view_matrix mode, the reticle and [weapon] need them.
    Matrix4x4 WorldToCameraMatrix(il::Object* cam) const;
    void SetWorldToCameraMatrix(il::Object* cam, Matrix4x4 m) const;
    void ResetWorldToCameraMatrix(il::Object* cam) const;
    Matrix4x4 ProjectionMatrix(il::Object* cam) const;
    bool Orthographic(il::Object* cam) const { return Call<bool>(orthographic_, cam); }
    void SetOrthographic(il::Object* cam, bool v) const;
    bool Enabled(il::Object* behaviour) const { return Call<bool>(enabled_, behaviour); }
    // And its GameObject active.
    bool ActiveAndEnabled(il::Object* behaviour) const;
    std::string Name(il::Object* object) const { return il::Utf8(Call<il::String*>(name_, object)); }

    float TimeScale() const { return Call<float>(timeScale_); }
    int FrameCount() const { return Call<int>(frameCount_); }
    // Cursor.visible, or Windows' own cursor where the build stripped Cursor.visible.
    bool CursorVisible() const;
    // CursorLockMode: 0 none, 1 locked, 2 confined; 0 where the build stripped Cursor.lockState.
    int CursorLockState() const { return cursorLock_ ? Call<int>(cursorLock_) : 0; }
    // What the two above read, for the log.
    std::string CursorSource() const;
    // Whether this build can name the active scene: through SceneManager.GetActiveScene() and
    // Scene.name, or where the build stripped those (Shadows of Doubt), through the engine
    // calls they wrap, which UnityPlayer registers whatever the managed code keeps.
    bool CanReadScene() const { return (activeScene_ || activeSceneCall_) && (sceneName_ || sceneNameCall_); }
    // What ActiveSceneName reads, or what is missing, for the log.
    std::string SceneSource() const;
    // Throws where CanReadScene() is false.
    std::string ActiveSceneName() const;

    // Whether the URP or HDRP or no scriptable pipeline renders, by its asset's class name.
    std::string RenderPipeline() const;
    // The asset it is set up by; null for the built-in one.
    il::Object* PipelineAsset() const;

    il::Object* FindObject(il::Class* type) const;
    // The System.Type object of a class, as GetComponent and FindObjectOfType take it.
    il::Object* TypeObject(il::Class* c) const;

private:
    // An instance method looked up the first time it is called; throws where the build stripped it.
    const il::Method* Lazy(const il::Method*& slot, il::Class* c, const char* name, const std::vector<std::string>& params) const;
    // `o`, or null when Unity has destroyed it.
    il::Object* Live(il::Object* o) const;

    Runtime& rt_;
    il::Class* camera_;
    il::Class* transform_;
    il::Class* component_;
    il::Class* gameObject_;

    // Looked up at startup: a build without one throws there.
    const il::Method* cameraMain_;
    const il::Method* componentTransform_;
    const il::Method* componentGetComponent_;
    const il::Method* gameObjectTransform_;
    const il::Method* gameObjectGetComponent_;
    const il::Method* getPosition_;
    const il::Method* getRotation_;
    const il::Method* setPosition_;
    const il::Method* setRotation_;
    const il::Method* fov_;
    const il::Method* nearGet_;
    const il::Method* nearSet_;
    const il::Method* orthographic_;
    il::Class* behaviour_;
    const il::Method* enabled_;
    mutable const il::Method* activeAndEnabled_ = nullptr;
    const il::Method* name_;
    const il::Method* timeScale_;
    const il::Method* frameCount_;
    const il::Method* currentPipeline_;

    // Looked up at startup: null in a build without one.
    const il::Method* cursorVisible_;
    const il::Method* cursorLock_;
    const il::Method* activeScene_;
    const il::Method* sceneName_;
    const il::Method* findObject_;
    // SceneManager::GetActiveScene_Injected(out Scene) and Scene::GetNameInternal(int).
    using ActiveSceneCall = void (*)(Scene*);
    using SceneNameCall = il::String* (*)(int);
    ActiveSceneCall activeSceneCall_ = nullptr;
    SceneNameCall sceneNameCall_ = nullptr;

    // Looked up on first use.
    mutable const il::Method* getLocalRotation_ = nullptr;
    mutable const il::Method* setLocalRotation_ = nullptr;
    mutable const il::Method* parent_ = nullptr;
    mutable const il::Method* isChildOf_ = nullptr;
    mutable const il::Method* allCameras_ = nullptr;
    mutable const il::Method* allCamerasCount_ = nullptr;
    mutable const il::Method* getAllCameras_ = nullptr;
    mutable const il::Method* componentsInChildren_ = nullptr;
    mutable const il::Method* componentsInternal_ = nullptr;
    mutable const il::Method* componentGameObject_ = nullptr;
    mutable const il::Method* fovSet_ = nullptr;
    mutable const il::Method* projectionReset_ = nullptr;
    mutable bool projectionResetLooked_ = false;
    mutable const il::Method* orthographicSet_ = nullptr;
    mutable const il::Method* viewGet_ = nullptr;
    mutable const il::Method* viewSet_ = nullptr;
    mutable const il::Method* viewReset_ = nullptr;
    mutable const il::Method* projectionGet_ = nullptr;
};

}  // namespace uht::unity
