// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "pipeline_ui.h"

#include <utility>

#include "unity_engine.h"

namespace uht::unity {

PipelineUi::PipelineUi(Runtime& rt) : rt_(rt) {
    il::Class* features = rt.Find("UnityEngine.Rendering.SupportedRenderingFeatures");
    if (!features) return;
    draws_ = rt.FieldOf(features, "<rendersUIOverlay>k__BackingField", false);
    if (draws_) active_ = rt.RequireMethod(features, "get_active", {}, true);
}

bool& PipelineUi::Draws() const {
    return *reinterpret_cast<bool*>(reinterpret_cast<char*>(Call<il::Object*>(active_)) + rt_.Api().field_get_offset(draws_));
}

void PipelineUi::Take() {
    if (!draws_ || !Draws()) return;
    Draws() = false;
    took_ = true;
}

void PipelineUi::GiveBack() {
    if (std::exchange(took_, false)) Draws() = true;
}

}  // namespace uht::unity
