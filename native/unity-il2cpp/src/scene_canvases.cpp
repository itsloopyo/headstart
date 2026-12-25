// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "scene_canvases.h"

#include <algorithm>
#include <string>
#include <utility>

#include <cameraunlock/logging/file_log.h>

namespace uht::unity {
namespace {

namespace log = ::cameraunlock::logging;

// UnityEngine.RenderMode.
constexpr int kCamera = 1, kWorld = 2;
// Each look goes through every object the game has loaded.
constexpr float kLookSeconds = 1;

}  // namespace

SceneCanvases::SceneCanvases(Runtime& rt, const Engine& engine, const StereoEngine& calls, const char* who) : rt_(rt), engine_(engine), calls_(calls) {
    canvas_ = rt.Require("UnityEngine.UIModule.dll", "UnityEngine", "Canvas");
    il::Class* resources = rt.Require(kCoreModule, "UnityEngine", "Resources");
    std::string missing;
    const auto has = [&missing](const auto& m, const char* name) {
        if (!m) missing += (missing.empty() ? "" : ", ") + std::string(name);
    };
    findAll_ = StaticMember::Find(rt, resources, "FindObjectsOfTypeAll", {"System.Type"}, "UnityEngine.ResourcesAPIInternal::FindObjectsOfTypeAll");
    if (!findAll_) findAll_ = StaticMember::Find(rt, resources, "FindObjectsOfTypeAll", {"System.Type"}, "UnityEngine.Resources::FindObjectsOfTypeAll");
    has(findAll_, "Resources.FindObjectsOfTypeAll");
    now_ = StaticMember::Find(rt, rt.Require(kCoreModule, "UnityEngine", "Time"), "get_unscaledTime", {}, "UnityEngine.Time::get_unscaledTime");
    has(now_, "Time.unscaledTime");
    worldCamera_ = rt.MethodOf(canvas_, "get_worldCamera", 0, false);
    has(worldCamera_ && worldCamera_->pointer, "Canvas.worldCamera");
    const auto find = [&](EngineMember& to, il::Class* c, const char* name, const std::vector<std::string>& params = {}) {
        to = EngineMember::Find(rt, c, name, params);
        has(to, name);
    };
    find(mode_, canvas_, "get_renderMode");
    find(modeSet_, canvas_, "set_renderMode", {"UnityEngine.RenderMode"});
    find(root_, canvas_, "get_isRootCanvas");
    find(reach_, canvas_, "get_planeDistance");
    find(scale_, engine.TransformClass(), "get_localScale");
    find(scaleSet_, engine.TransformClass(), "set_localScale", {"UnityEngine.Vector3"});
    finds_ = missing.empty();
    if (!finds_) log::Line("%s: this game's build has no %s, so a part of its HUD that the scene's camera draws has no depth", who, missing.c_str());
}

void SceneCanvases::Find(const std::vector<il::Object*>& cams) {
    on_.clear();
    holds_.clear();
    if (!finds_) return;
    if (const float now = now_.Call<float>(); now >= nextLook_) {
        nextLook_ = now + kLookSeconds;
        auto* array = findAll_.Call<il::Array*>(engine_.TypeObject(canvas_));
        loadedHold_ = GcHold(rt_.Api(), reinterpret_cast<il::Object*>(array));
        auto** items = static_cast<il::Object**>(il::Elements(array));
        loaded_.assign(items, items + il::Length(array));
    }
    for (il::Object* c : loaded_) {
        if (rt_.Destroyed(c) || mode_.On<int>(c) != kCamera || !calls_.ActiveAndEnabled(c) || !root_.On<bool>(c)) continue;
        il::Object* cam = Call<il::Object*>(worldCamera_, c);
        const float reach = reach_.On<float>(c);
        if (reach <= 0 || !cam || std::find(cams.begin(), cams.end(), cam) == cams.end()) continue;
        il::Object* transform = engine_.TransformOf(c);
        holds_.emplace_back(rt_.Api(), transform);
        holds_.emplace_back(rt_.Api(), cam);
        on_.push_back({.canvas = c, .transform = transform, .cam = cam, .reach = reach, .across = calls_.Projection(cam).At(0, 0)});
    }
}

void SceneCanvases::Drawing(il::Object* cam) {
    for (One& o : on_) {
        if (o.cam != cam) continue;
        const Matrix4x4 view = calls_.View(cam);
        o.right = {view.At(0, 0), view.At(0, 1), view.At(0, 2)};
        o.across = calls_.Projection(cam).At(0, 0);
    }
}

const std::vector<SceneCanvases::One>& SceneCanvases::Lift() {
    std::erase_if(on_, [this](const One& o) { return rt_.Destroyed(o.canvas) || rt_.Destroyed(o.cam); });
    lifted_ = true;
    for (One& o : on_) {
        o.localPosition = calls_.LocalPosition(o.transform);
        o.localRotation = engine_.LocalRotation(o.transform);
        o.localScale = scale_.On<Vector3>(o.transform);
        modeSet_.On<void>(o.canvas, kWorld);
    }
    return on_;
}

void SceneCanvases::GiveBack() {
    if (!std::exchange(lifted_, false)) return;
    for (const One& o : on_) {
        if (rt_.Destroyed(o.canvas)) continue;
        modeSet_.On<void>(o.canvas, kCamera);
        calls_.SetLocalPosition(o.transform, o.localPosition);
        engine_.SetLocalRotation(o.transform, o.localRotation);
        SetScale(o.transform, o.localScale);
    }
}

}  // namespace uht::unity
