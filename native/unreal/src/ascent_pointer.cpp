// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "ascent_pointer.h"

#include <stdexcept>
#include <string>
#include <unordered_map>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/unreal/ue_call.h>
#include <cameraunlock/unreal/ue_object_sweep.h>
#include <cameraunlock/unreal/ue_objects.h>

namespace uht::ascent::pointer {
namespace {

namespace log = ::cameraunlock::logging;

constexpr const char* kPointerClass = "WB_Cursor_C";

const ue::Discovery* g_d = nullptr;  // null where Install found something missing
cu::ScriptFunction g_setOpacity;
std::int32_t g_opacity = 0;      // Widget's RenderOpacity
std::int32_t g_interaction = 0;  // the character's InteractionComponent
std::int32_t g_chosen = 0;       // that component's chosen interactable, an object pointer

cu::SweepPace g_pace;
// Whether each class met in this pass is the pointer's.
std::unordered_map<std::uintptr_t, bool> g_classes;
std::uintptr_t g_widget = 0, g_widgetClass = 0;
std::int32_t g_index = -1;
Hidden g_hidden;

template <class T>
T Read(std::uintptr_t at) {
    return *reinterpret_cast<const T*>(at);
}

cu::Field Property(const cu::Reflection& refl, std::uintptr_t cls, const char* path, const char* name, const char* type) {
    if (!cls) throw std::runtime_error(std::string(path) + " is not loaded");
    const auto f = refl.Find(cls, name);
    if (!f || f->type != type) throw std::runtime_error(std::string(path) + "." + name + " is not a reflected " + type);
    return *f;
}

void Look() {
    const cu::Objects& o = g_d->objects;
    const bool ended = g_pace.Step(cu::ObjectCount(*o.mem, o.array), cu::SweepNowUs, [&](std::int32_t from, std::int32_t to) {
        for (std::int32_t i = from; i < to && !g_widget; ++i) {
            const std::uintptr_t object = cu::ObjectAt(*o.mem, o.array, i);
            if (!object) continue;
            const std::uintptr_t cls = o.Class(object);
            const auto [seen, first] = g_classes.try_emplace(cls, false);
            if (first) seen->second = o.Name(cls) == kPointerClass;
            if (!seen->second || o.IsTemplate(object)) continue;
            // A class unloaded during the pass can leave another at its address.
            if (o.Name(cls) != kPointerClass) {
                g_classes.erase(seen);
                continue;
            }
            g_widget = object;
            g_widgetClass = cls;
            g_index = i;
            log::Line("pointer: found %s", o.PathName(object).c_str());
        }
    });
    if (ended) g_classes.clear();
}

bool SomethingToUse(std::uintptr_t pawn) {
    const std::uintptr_t component = Read<std::uintptr_t>(pawn + static_cast<std::uintptr_t>(g_interaction));
    return component && Read<std::uintptr_t>(component + static_cast<std::uintptr_t>(g_chosen)) != 0;
}

void Apply(bool hide) {
    const auto write = Step(g_hidden, hide, Read<float>(g_widget + static_cast<std::uintptr_t>(g_opacity)));
    if (!write) return;
    cu::ScriptFunction::Frame f(g_setOpacity);
    f.Set("InOpacity", *write);
    f.Call(g_widget);
    static bool said = false;
    if (hide && !said) log::Line("pointer: hidden, as the shot is marked without it (its opacity was %.2f)", g_hidden.game);
    said = said || hide;
}

// The pointer found earlier, if the engine still has it.
bool Have() {
    if (g_widget && cu::Live(g_d->objects, g_widget, g_index) && g_d->objects.Class(g_widget) == g_widgetClass) return true;
    if (g_widget) {
        g_widget = 0;
        g_hidden = {};
        g_classes.clear();
        g_pace.Soon();
    }
    return false;
}

}  // namespace

void Install(const ue::Discovery& discovery, const cu::Reflection& refl) {
    const char* paths[] = {
        "/Script/UMG.Widget",
        "/Script/TheAscent.TheAscentPlayerCharacter",
        "/Script/TheAscent.TheAscentPlayerInteractionComponent",
    };
    const auto t = discovery.objects.FindPaths({paths[0], paths[1], paths[2]});
    try {
        g_opacity = Property(refl, t[0], paths[0], "RenderOpacity", "FloatProperty").offset;
        g_interaction = Property(refl, t[1], paths[1], "InteractionComponent", "ObjectProperty").offset;
        const cu::Field chosen = Property(refl, t[2], paths[2], "ChosenInteractableToPlayer", "StructProperty");
        std::optional<std::int32_t> object;
        for (const cu::Field& f : refl.Properties(refl.PropertyStruct(chosen)))
            if (f.type == "InterfaceProperty" || f.type == "ObjectProperty") object = object.value_or(f.offset);
        if (!object) throw std::runtime_error("the chosen interactable holds no object");
        g_chosen = chosen.offset + *object;
        g_setOpacity = cu::ScriptFunction(refl, discovery.processEvent, "/Script/UMG.Widget:SetRenderOpacity");
        g_setOpacity.Param("InOpacity", sizeof(float));
    } catch (const std::exception& e) {
        log::Line("pointer: the game's arrow stays on screen in first person: %s", e.what());
        return;
    }
    g_d = &discovery;
}

void Update(std::uintptr_t pawn, bool inside) {
    if (!g_d) return;
    if (!Have()) Look();
    if (g_widget) Apply(inside || !SomethingToUse(pawn));
}

void Release() {
    if (!g_d) return;
    if (g_hidden.hidden && Have()) {
        Apply(false);
        log::Line("pointer: the game's again");
    }
    // A level may load before the next look, and leave another class at an address seen in this one.
    g_classes.clear();
}

}  // namespace uht::ascent::pointer
