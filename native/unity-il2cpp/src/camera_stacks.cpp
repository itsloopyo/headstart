// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "camera_stacks.h"

#include <cameraunlock/logging/file_log.h>

namespace uht::unity {
namespace {

// CameraRenderType.Overlay.
constexpr int kOverlay = 1;

template <class T>
T FieldIn(const il::Api& api, il::Object* o, il::Field* f) {
    return *reinterpret_cast<T*>(reinterpret_cast<char*>(o) + api.field_get_offset(f));
}

}  // namespace

CameraStacks::CameraStacks(Runtime& rt, const Engine& engine, const StereoEngine& calls, const char* who) : rt_(rt), engine_(engine), calls_(calls) {
    data_ = rt.Find("UnityEngine.Rendering.Universal.UniversalAdditionalCameraData");
    if (data_) kind_ = rt.FieldOf(data_, "m_CameraType", false);
    if (!kind_) return;
    stack_ = rt.FieldOf(data_, "m_Cameras", false);
    if (stack_)
        emit_ = StaticMember::Find(rt, rt.Find("UnityEngine.Rendering.ScriptableRenderContext"), "EmitGeometryForCamera", {"UnityEngine.Camera"},
                                   "UnityEngine.Rendering.ScriptableRenderContext::EmitGeometryForCamera");
    if (!emit_)
        ::cameraunlock::logging::Line("%s: this Unity cannot give a stacked camera its canvases again, so what they show is in the first picture of a frame alone", who);
}

bool CameraStacks::DrawnWithAnother(il::Object* cam) const {
    il::Object* data = kind_ ? engine_.ComponentOf(cam, data_) : nullptr;
    return data && FieldIn<int>(rt_.Api(), data, kind_) == kOverlay;
}

std::vector<il::Object*> CameraStacks::Over(il::Object* under) const {
    std::vector<il::Object*> over;
    il::Object* data = stack_ ? engine_.ComponentOf(under, data_) : nullptr;
    il::Object* stack = data ? FieldIn<il::Object*>(rt_.Api(), data, stack_) : nullptr;
    if (!stack) return over;
    for (const Value& c : rt_.Items({stack, stack->klass}))
        if (c.object && !rt_.Destroyed(c.object) && calls_.ActiveAndEnabled(c.object) && DrawnWithAnother(c.object)) over.push_back(c.object);
    return over;
}

void CameraStacks::EmitCanvases(il::Object* under) const {
    if (!emit_) return;
    for (il::Object* c : Over(under)) emit_.Call<void>(c);
}

}  // namespace uht::unity
