// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "temporal_effects.h"

#include <Windows.h>

#include <algorithm>
#include <cstring>
#include <sstream>
#include <stdexcept>
#include <string>
#include <string_view>

#include <cameraunlock/logging/file_log.h>

#include "stereo_layers.h"

namespace uht::unity {
namespace {

namespace log = ::cameraunlock::logging;

// A scene brings volumes of its own.
constexpr unsigned long long kLookEveryMs = 5000;

struct Place {
    const char* type;
    const char* path;
};

// On a camera: a kind of anti-aliasing, or a switch for one that is always temporal.
constexpr Place kOnCamera[] = {
    {"UnityEngine.Rendering.PostProcessing.PostProcessLayer", "antialiasingMode"},
    {"UnityEngine.Rendering.Universal.UniversalAdditionalCameraData", "m_Antialiasing"},
    {"UnityEngine.Rendering.HighDefinition.HDAdditionalCameraData", "antialiasing"},
    {"UnityEngine.Rendering.HighDefinition.HDAdditionalCameraData", "allowDeepLearningSuperSampling"},
    // Its upscaler can be the temporal one, which puts TAA back whatever `antialiasing` says.
    {"UnityEngine.Rendering.HighDefinition.HDAdditionalCameraData", "allowDynamicResolution"},
    {"CTAA_PC", "CTAA_Enabled"},
    // The first post-processing stack; its profile is an asset of the game's, which cameras may share.
    {"UnityEngine.PostProcessing.PostProcessingBehaviour", "profile.antialiasing.m_Settings.method"},
    {"UnityEngine.PostProcessing.PostProcessingBehaviour", "profile.motionBlur.m_Enabled"},
};

// The upscaler every camera of URP's is drawn with. Unity 6's STP has URP draw them with TAA whatever they say.
constexpr Place kOnPipeline = {"UnityEngine.Rendering.Universal.UniversalRenderPipelineAsset", "m_UpscalingFilter"};

// Settings in a volume, left out of the blend of volumes while `active` is false.
constexpr const char* kInVolumes[] = {
    "UnityEngine.Rendering.PostProcessing.MotionBlur",
    "UnityEngine.Rendering.Universal.MotionBlur",
    "UnityEngine.Rendering.HighDefinition.MotionBlur",
};

// What the settings in a volume derive from: URP's and HDRP's, and those of the second post-processing stack.
constexpr const char* kVolumeBases[] = {
    "UnityEngine.Rendering.VolumeComponent",
    "UnityEngine.Rendering.PostProcessing.PostProcessEffectSettings",
};

// What a lens does, there. The grain of a film is another one for each picture that is drawn.
constexpr const char* kLensInVolumes[] = {
    "UnityEngine.Rendering.PostProcessing.LensDistortion",      "UnityEngine.Rendering.PostProcessing.ChromaticAberration",
    "UnityEngine.Rendering.PostProcessing.Vignette",            "UnityEngine.Rendering.PostProcessing.DepthOfField",
    "UnityEngine.Rendering.PostProcessing.Grain",               "UnityEngine.Rendering.Universal.LensDistortion",
    "UnityEngine.Rendering.Universal.PaniniProjection",         "UnityEngine.Rendering.Universal.ChromaticAberration",
    "UnityEngine.Rendering.Universal.Vignette",                 "UnityEngine.Rendering.Universal.DepthOfField",
    "UnityEngine.Rendering.Universal.FilmGrain",
};

// The same in the first post-processing stack's profile, on a camera.
constexpr Place kLensOnCamera[] = {
    {"UnityEngine.PostProcessing.PostProcessingBehaviour", "profile.chromaticAberration.m_Enabled"},
    {"UnityEngine.PostProcessing.PostProcessingBehaviour", "profile.vignette.m_Enabled"},
    {"UnityEngine.PostProcessing.PostProcessingBehaviour", "profile.depthOfField.m_Enabled"},
    {"UnityEngine.PostProcessing.PostProcessingBehaviour", "profile.grain.m_Enabled"},
};

}  // namespace

TemporalEffects::TemporalEffects(Runtime& rt, const Engine& engine, For what)
    : rt_(rt), engine_(engine), who_(what == For::Headset ? "vr" : "3d"), what_(what == For::Headset ? "a VR headset has the picture" : "3D is drawn") {
    for (const Place& p : kOnCamera) Add(cameras_, p.type, p.path);
    Add(pipeline_, kOnPipeline.type, kOnPipeline.path);
    for (const char* type : kInVolumes) Add(volumes_, type, "active");
    if (what == For::Headset) {
        for (const Place& p : kLensOnCamera) Add(cameras_, p.type, p.path);
        for (const char* type : kLensInVolumes) Add(volumes_, type, "active");
    }
    if (volumes_.empty()) return;
    for (const char* name : kVolumeBases) {
        il::Class* const base = rt_.Find(name);
        if (base && std::any_of(volumes_.begin(), volumes_.end(), [&](const Choice& c) { return rt_.Api().class_is_subclass_of(c.on, base, false); }))
            volumeBases_.push_back(base);
    }
    findAll_ = rt_.MethodOf(rt_.Require(kCoreModule, "UnityEngine", "Resources"), "FindObjectsOfTypeAll", {"System.Type"}, true);
    if (findAll_ && findAll_->pointer) return;
    log::Line("%s: this game's build has no Resources.FindObjectsOfTypeAll, so %s where its volumes have them", who_,
              what == For::Headset ? "motion blur, vignette, colour fringes, lens distortion, depth of field and film grain stay on"
                                   : "the smears of motion blur from one eye's picture stay in the other's");
    volumes_.clear();
}

void TemporalEffects::Add(std::vector<Choice>& to, const char* type, const std::string& path) {
    const il::Api& api = rt_.Api();
    Choice c;
    c.on = rt_.Find(type);
    c.type = c.on;
    std::istringstream names(path);
    for (std::string name; std::getline(names, name, '.');) {
        // An older version of a package without the choice has nothing temporal.
        il::Field* f = c.type ? rt_.FieldOf(c.type, name, false) : nullptr;
        if (!f) return;
        if (api.class_is_valuetype(c.type)) c.way.IntoStruct(api.field_get_offset(f), il::ObjectHeader());
        else c.way.IntoObject(api.field_get_offset(f));
        c.type = api.class_from_type(api.field_get_type(f));
    }
    std::uint32_t align = 0;
    c.size = static_cast<std::size_t>(api.class_value_size(c.type, &align));
    if (!api.class_is_enum(c.type)) {
        if (c.size != 1) throw std::runtime_error(std::string(type) + "." + path + " is neither a switch nor a list of choices");
        c.temporal = {1};
        to.push_back(c);
        return;
    }
    if (c.size > sizeof(std::int32_t)) throw std::runtime_error(std::string(type) + "." + path + " is wider than 32 bits");
    void* iter = nullptr;
    while (il::Field* member = api.class_get_fields(c.type, &iter)) {
        if (!(api.field_get_flags(member) & il::kFieldLiteral)) continue;
        std::int32_t value = 0;
        api.field_static_get_value(member, &value);
        const char* name = api.field_get_name(member);
        if (IsTemporal(name)) c.temporal.push_back(value);
        // SMAA, which the newer packages have beside their FXAA. 0 is "None" in those that may have neither, FXAA in
        // the first stack, and "Auto" among the upscalers.
        else if (std::string_view(name).starts_with("Subpixel")) c.instead = value;
    }
    if (!c.temporal.empty()) to.push_back(c);
}

std::int32_t TemporalEffects::Read(const Choice& choice, il::Object* on) {
    std::int32_t value = 0;
    std::memcpy(&value, reinterpret_cast<const char*>(on) + choice.way.offset, choice.size);
    return value;
}

void TemporalEffects::Write(const Choice& choice, il::Object* on, std::int32_t value) {
    std::memcpy(reinterpret_cast<char*>(on) + choice.way.offset, &value, choice.size);
}

std::string TemporalEffects::Named(const Choice& choice, std::int32_t value) { return rt_.EnumName(rt_.Box(choice.type, &value)); }

void TemporalEffects::FindInVolumes() {
    if (volumes_.empty() || GetTickCount64() < lookAgain_) return;
    lookAgain_ = GetTickCount64() + kLookEveryMs;
    inVolumes_.clear();
    inVolumesHold_.clear();
    // Once for all that share a base: each search goes through every object the game has loaded.
    for (il::Class* base : volumeBases_) {
        auto* array = Call<il::Array*>(findAll_, engine_.TypeObject(base));
        inVolumesHold_.emplace_back(rt_.Api(), reinterpret_cast<il::Object*>(array));
        auto** items = static_cast<il::Object**>(il::Elements(array));
        for (std::uint32_t i = 0; i < il::Length(array); ++i)
            for (const Choice& c : volumes_)
                if (items[i]->klass == c.on) inVolumes_.push_back({&c, items[i]});
    }
}

void TemporalEffects::Hold(const std::vector<il::Object*>& cameras) {
    for (const Choice& c : cameras_)
        for (il::Object* cam : cameras) Hold(c, engine_.ComponentOf(cam, c.on));
    for (const Choice& c : pipeline_) {
        il::Object* asset = engine_.PipelineAsset();
        if (asset && (asset->klass == c.on || rt_.Api().class_is_subclass_of(asset->klass, c.on, false))) Hold(c, asset);
    }
    FindInVolumes();
    for (const InVolume& b : inVolumes_) Hold(*b.choice, b.component);
}

void TemporalEffects::Hold(const Choice& choice, il::Object* on) {
    for (const std::size_t offset : choice.way.through) {
        if (!on || rt_.Destroyed(on)) return;
        on = *reinterpret_cast<il::Object**>(reinterpret_cast<char*>(on) + offset);
    }
    if (!on || rt_.Destroyed(on)) return;
    const std::int32_t was = Read(choice, on);
    if (std::find(choice.temporal.begin(), choice.temporal.end(), was) == choice.temporal.end()) return;
    Write(choice, on, choice.instead);
    held_.push_back({&choice, on, was, GcHold(rt_.Api(), on)});
    if (!rt_.Api().class_is_enum(choice.type) || !said_.insert(&choice).second) return;
    log::Line("%s: the game draws with %s in place of %s while %s", who_, Named(choice, choice.instead).c_str(), Named(choice, was).c_str(), what_);
}

void TemporalEffects::Release() {
    for (const Held& h : held_)
        if (!rt_.Destroyed(h.on) && Read(*h.choice, h.on) == h.choice->instead) Write(*h.choice, h.on, h.was);
    held_.clear();
}

}  // namespace uht::unity
