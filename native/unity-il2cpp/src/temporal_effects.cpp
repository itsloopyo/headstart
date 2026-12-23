// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "temporal_effects.h"

#include <Windows.h>

#include <algorithm>
#include <cstring>
#include <stdexcept>
#include <string>

#include <cameraunlock/logging/file_log.h>

namespace uht::unity {
namespace {

namespace log = ::cameraunlock::logging;

// A scene brings volumes of its own.
constexpr unsigned long long kLookEveryMs = 5000;

struct Place {
    const char* type;
    const char* field;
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
};

// Settings in a volume, left out of the blend of volumes while `active` is false.
constexpr const char* kInVolumes[] = {
    "UnityEngine.Rendering.PostProcessing.MotionBlur",
    "UnityEngine.Rendering.Universal.MotionBlur",
    "UnityEngine.Rendering.HighDefinition.MotionBlur",
};

bool Starts(const char* name, const char* with) { return std::strncmp(name, with, std::strlen(with)) == 0; }

}  // namespace

TemporalEffects::TemporalEffects(Runtime& rt, const Engine& engine) : rt_(rt), engine_(engine) {
    for (const Place& p : kOnCamera) Add(cameras_, p.type, p.field);
    for (const char* type : kInVolumes) Add(volumes_, type, "active");
    if (volumes_.empty()) return;
    findAll_ = rt_.MethodOf(rt_.Require(kCoreModule, "UnityEngine", "Resources"), "FindObjectsOfTypeAll", {"System.Type"}, true);
    if (findAll_ && findAll_->pointer) return;
    log::Line("3d: this game's build has no Resources.FindObjectsOfTypeAll, so its motion blur stays on and smears one eye's picture into the other's");
    volumes_.clear();
}

void TemporalEffects::Add(std::vector<Choice>& to, const char* type, const char* field) {
    il::Class* on = rt_.Find(type);
    // An older version of a package without the choice has nothing temporal.
    il::Field* f = on ? rt_.FieldOf(on, field, false) : nullptr;
    if (!f) return;
    const il::Api& api = rt_.Api();
    Choice c;
    c.on = on;
    c.type = api.class_from_type(api.field_get_type(f));
    c.offset = api.field_get_offset(f);
    std::uint32_t align = 0;
    c.size = static_cast<std::size_t>(api.class_value_size(c.type, &align));
    if (!api.class_is_enum(c.type)) {
        if (c.size != 1) throw std::runtime_error(std::string(type) + "." + field + " is neither a switch nor a list of choices");
        c.temporal = {1};
        to.push_back(c);
        return;
    }
    if (c.size > sizeof(std::int32_t)) throw std::runtime_error(std::string(type) + "." + field + " is wider than 32 bits");
    void* iter = nullptr;
    while (il::Field* member = api.class_get_fields(c.type, &iter)) {
        if (!(api.field_get_flags(member) & il::kFieldLiteral)) continue;
        std::int32_t value = 0;
        api.field_static_get_value(member, &value);
        const char* name = api.field_get_name(member);
        if (Starts(name, "Temporal")) c.temporal.push_back(value);
        // SMAA, which the newer packages have beside their FXAA. "None" is 0 in all of them.
        else if (Starts(name, "Subpixel")) c.instead = value;
    }
    if (!c.temporal.empty()) to.push_back(c);
}

std::int32_t TemporalEffects::Read(const Choice& choice, il::Object* on) {
    std::int32_t value = 0;
    std::memcpy(&value, reinterpret_cast<const char*>(on) + choice.offset, choice.size);
    return value;
}

void TemporalEffects::Write(const Choice& choice, il::Object* on, std::int32_t value) {
    std::memcpy(reinterpret_cast<char*>(on) + choice.offset, &value, choice.size);
}

std::string TemporalEffects::Named(const Choice& choice, std::int32_t value) { return rt_.EnumName(rt_.Box(choice.type, &value)); }

void TemporalEffects::FindBlurs() {
    if (volumes_.empty() || GetTickCount64() < lookAgain_) return;
    lookAgain_ = GetTickCount64() + kLookEveryMs;
    blurs_.clear();
    blursHold_.clear();
    for (const Choice& c : volumes_) {
        auto* array = Call<il::Array*>(findAll_, engine_.TypeObject(c.on));
        blursHold_.emplace_back(rt_.Api(), reinterpret_cast<il::Object*>(array));
        auto** items = static_cast<il::Object**>(il::Elements(array));
        for (std::uint32_t i = 0; i < il::Length(array); ++i) blurs_.push_back({&c, items[i]});
    }
}

void TemporalEffects::Hold(const std::vector<il::Object*>& cameras) {
    for (const Choice& c : cameras_)
        for (il::Object* cam : cameras) Hold(c, engine_.ComponentOf(cam, c.on));
    FindBlurs();
    for (const Blur& b : blurs_) Hold(*b.choice, b.component);
}

void TemporalEffects::Hold(const Choice& choice, il::Object* on) {
    if (!on || rt_.Destroyed(on)) return;
    const std::int32_t was = Read(choice, on);
    if (std::find(choice.temporal.begin(), choice.temporal.end(), was) == choice.temporal.end()) return;
    Write(choice, on, choice.instead);
    held_.push_back({&choice, on, was, GcHold(rt_.Api(), on)});
    if (said_ || !rt_.Api().class_is_enum(choice.type)) return;
    said_ = true;
    log::Line("3d: the game's anti-aliasing is %s in place of %s while 3D is drawn", Named(choice, choice.instead).c_str(), Named(choice, was).c_str());
}

void TemporalEffects::Release() {
    for (const Held& h : held_)
        if (!rt_.Destroyed(h.on) && Read(*h.choice, h.on) == h.choice->instead) Write(*h.choice, h.on, h.was);
    held_.clear();
}

}  // namespace uht::unity
