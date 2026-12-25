// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "hdrp_settings.h"

#include <algorithm>
#include <sstream>
#include <stdexcept>
#include <utility>

namespace uht::unity {
namespace {

constexpr const char* kOff[] = {
    "MotionBlur", "DepthOfField", "LensDistortion", "ChromaticAberration", "Vignette", "FilmGrain", "PaniniProjection",
    // Fog mixed with that of the frame before, which is the other eye's.
    "ReprojectionForVolumetrics",
};

}  // namespace

HdrpSettings::HdrpSettings(Runtime& rt, const Engine& engine) : rt_(rt), engine_(engine) {
    data_ = rt.Find("UnityEngine.Rendering.HighDefinition.HDAdditionalCameraData");
    il::Class* fields = rt.Find("UnityEngine.Rendering.HighDefinition.FrameSettingsField");
    if (!data_ || !fields) {
        missing_ = "HDAdditionalCameraData and FrameSettingsField";
        return;
    }
    custom_ = Offset("customRenderingSettings");
    history_ = Offset("hasPersistentHistory");
    mask_[0] = Offset("renderingPathCustomFrameSettingsOverrideMask.mask.data1");
    mask_[1] = Offset("renderingPathCustomFrameSettingsOverrideMask.mask.data2");
    bits_[0] = Offset("m_RenderingPathCustomFrameSettings.bitDatas.data1");
    bits_[1] = Offset("m_RenderingPathCustomFrameSettings.bitDatas.data2");
    // HDRP takes a lens to look straight ahead unless it is told that it is lopsided, as an eye's is. An older one sees
    // that for itself.
    if (const int lopsided = Bit(fields, "AsymmetricProjection"); lopsided >= 0) {
        ours_.Set(lopsided);
        on_.Set(lopsided);
    } else if (il::Class* utils = rt.Find("UnityEngine.Rendering.HighDefinition.HDUtils"); !utils || !rt.MethodOf(utils, "IsProjectionMatrixAsymmetric", 1, true)) {
        Lacks(rt.FullName(fields) + ".AsymmetricProjection");
    }
    for (const char* name : kOff) {
        if (const int bit = Bit(fields, name); bit >= 0) ours_.Set(bit);
        else Lacks(rt.FullName(fields) + "." + name);
    }
}

std::size_t HdrpSettings::Offset(const char* path) {
    const il::Api& api = rt_.Api();
    std::istringstream names(path);
    std::size_t offset = 0;
    il::Class* in = data_;
    for (std::string name; std::getline(names, name, '.');) {
        il::Field* f = rt_.FieldOf(in, name, false);
        if (!f) {
            Lacks(rt_.FullName(in) + "." + name);
            return 0;
        }
        // A struct's own are counted from the header it would have as an object.
        offset += api.field_get_offset(f) - (in == data_ ? 0 : il::ObjectHeader());
        in = api.class_from_type(api.field_get_type(f));
    }
    return offset;
}

int HdrpSettings::Bit(il::Class* fields, const char* name) {
    const il::Api& api = rt_.Api();
    void* iter = nullptr;
    while (il::Field* member = api.class_get_fields(fields, &iter)) {
        if (!(api.field_get_flags(member) & il::kFieldLiteral) || std::string(api.field_get_name(member)) != name) continue;
        std::int32_t value = -1;
        api.field_static_get_value(member, &value);
        if (value < 0 || value >= 128) throw std::runtime_error(std::string("HDRP's FrameSettingsField.") + name + " is " + std::to_string(value) + ", and no bit of 128");
        return value;
    }
    return -1;
}

void HdrpSettings::Lacks(const std::string& name) { missing_ += (missing_.empty() ? "" : ", ") + name; }

CameraFrameSettings HdrpSettings::Read(il::Object* data) const {
    CameraFrameSettings s;
    s.custom = At<bool>(data, custom_);
    for (int i = 0; i < 2; ++i) {
        s.mask.part[i] = At<std::uint64_t>(data, mask_[i]);
        s.bits.part[i] = At<std::uint64_t>(data, bits_[i]);
    }
    return s;
}

void HdrpSettings::Write(il::Object* data, const CameraFrameSettings& s) const {
    At<bool>(data, custom_) = s.custom;
    for (int i = 0; i < 2; ++i) {
        At<std::uint64_t>(data, mask_[i]) = s.mask.part[i];
        At<std::uint64_t>(data, bits_[i]) = s.bits.part[i];
    }
}

HdrpSettings::Held& HdrpSettings::Hold(il::Object* cam) {
    il::Object* data = engine_.ComponentOf(cam, data_);
    if (!data) throw std::runtime_error("camera " + engine_.Name(cam) + " has no settings of HDRP's own, which an eye's lens needs");
    const auto at = std::find_if(held_.begin(), held_.end(), [data](const Held& h) { return h.data == data; });
    if (at != held_.end()) return *at;
    held_.push_back({data, {}, false, false, GcHold(rt_.Api(), data)});
    return held_.back();
}

void HdrpSettings::KeepHistory(il::Object* cam) {
    Held& h = Hold(cam);
    if (At<bool>(h.data, history_)) return;
    At<bool>(h.data, history_) = true;
    h.history = true;
}

void HdrpSettings::LikeAnEye(il::Object* cam) {
    Held& h = Hold(cam);
    if (h.eye) return;
    h.was = Read(h.data);
    h.eye = true;
    Write(h.data, WithOurs(h.was, ours_, on_));
}

void HdrpSettings::Release() {
    for (const Held& h : held_) {
        if (rt_.Destroyed(h.data)) continue;
        if (h.eye) Write(h.data, h.was);
        if (h.history) At<bool>(h.data, history_) = false;
    }
    held_.clear();
}

}  // namespace uht::unity
