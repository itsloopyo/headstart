// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "follow.h"

#include <cstring>
#include <mutex>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

#include <cameraunlock/hooks/hook_manager.h>
#include <cameraunlock/logging/file_log.h>

#include "live_light.h"
#include "session.h"

namespace uht::ue2::follow {
namespace {

namespace log = cameraunlock::logging;

using ProcessEvent = void(__fastcall*)(std::uintptr_t self, void* edx, std::uintptr_t function, void* parms, void* result);

// Where a follow's rotator is this frame, the actor it is a property of, the
// player's level (a hook object or an actor in another level is left alone),
// and the view's clean and drawn rotations. `at` 0 stops the turn until the
// next frame gives one.
struct Live {
    std::uintptr_t at = 0, owner = 0, ownerClass = 0, level = 0;
    std::int32_t levelOffset = 0;
    FRotator clean, drawn;
};

struct Hooked {
    std::string cls, function;  // the hook
    std::string component;      // the rotator's path, for the log
    std::int32_t classId = -1, functionId = -1;
    Live live;  // under g.lock
    bool logged = false;
    std::string why;  // the last reason the component did not resolve, logged when it changes
};

struct State {
    Layout layout;
    std::vector<Hooked> hooked;
    double loggedMultiplier = 1.5;
    bool installed = false;
    void* original = nullptr;
    std::mutex lock;
};
State g;

constexpr int kMaxSuper = 64;

bool ClassChainHas(std::uintptr_t obj, std::int32_t classId) {
    std::uintptr_t c = Ptr(obj + g.layout.cls);
    for (int depth = 0; c && depth < kMaxSuper; ++depth, c = Ptr(c + g.layout.super))
        if (Or0<std::int32_t>(c + g.layout.name) == classId) return true;
    return false;
}

void __fastcall OnProcessEvent(std::uintptr_t self, void* edx, std::uintptr_t function, void* parms, void* result) {
    const auto original = reinterpret_cast<ProcessEvent>(g.original);
    if (session::Failed()) return original(self, edx, function, parms, result);
    const std::int32_t name = Or0<std::int32_t>(function + g.layout.name);
    for (Hooked& h : g.hooked) {
        if (name != h.functionId || !ClassChainHas(self, h.classId)) continue;
        Live live;
        {
            std::lock_guard<std::mutex> hold(g.lock);
            live = h.live;
        }
        if (!live.at || Ptr(self + live.levelOffset) != live.level) break;
        // A save loaded since the frame that published can put a new level
        // where the old one was; the rotator's actor must still be one of
        // the same class in that level.
        if (Ptr(live.owner + g.layout.cls) != live.ownerClass || Ptr(live.owner + live.levelOffset) != live.level) break;
        FRotator before;
        if (!ReadBytes(live.at, &before, sizeof(before))) break;
        const FRotator turned = Carry(before, live.clean, live.drawn, uht::view::LightMultiplier());
        std::memcpy(reinterpret_cast<void*>(live.at), &turned, sizeof(turned));
        original(self, edx, function, parms, result);
        // A function that sets the rotator itself keeps what it set.
        FRotator after;
        if (ReadBytes(live.at, &after, sizeof(after)) && std::memcmp(&after, &turned, sizeof(after)) == 0)
            std::memcpy(reinterpret_cast<void*>(live.at), &before, sizeof(before));
        if (!h.logged) {
            h.logged = true;
            log::Line("follow: %s.%s runs with %s turned from yaw %.1f pitch %.1f to yaw %.1f pitch %.1f (the head turned the view by yaw %.1f pitch %.1f)",
                      h.cls.c_str(), h.function.c_str(), h.component.c_str(), before.yaw / kUnitsPerDegree, before.pitch / kUnitsPerDegree,
                      turned.yaw / kUnitsPerDegree, turned.pitch / kUnitsPerDegree, (live.drawn.yaw - live.clean.yaw) / kUnitsPerDegree,
                      (live.drawn.pitch - live.clean.pitch) / kUnitsPerDegree);
        }
        return;
    }
    original(self, edx, function, parms, result);
}

void Install(std::uintptr_t processEvent) {
    const Reflection& r = session::Refl();
    const Profile& profile = session::GameProfile();
    g.layout = r.Offsets();
    for (std::size_t i = 0; i < profile.follows.size(); ++i) {
        Hooked h;
        h.cls = profile.followHooks[i].cls;
        h.function = profile.followHooks[i].function;
        h.component = profile.follows[i].component.text;
        h.classId = r.FindName(h.cls);
        h.functionId = r.FindName(h.function);
        if (h.classId < 0 || h.functionId < 0)
            throw std::runtime_error("[[follow]] hook " + h.cls + "." + h.function + ": the game has no name " + (h.classId < 0 ? h.cls : h.function));
        g.hooked.push_back(std::move(h));
    }
    cameraunlock::hooks::InstallHookOrThrow(processEvent, &OnProcessEvent, &g.original, "ProcessEvent for [[follow]]");
    for (const Hooked& h : g.hooked)
        log::Line("follow: %s turns %.2fx the head while %s.%s runs (ProcessEvent at 0x%x)", h.component.c_str(), g.loggedMultiplier, h.cls.c_str(),
                  h.function.c_str(), static_cast<unsigned>(processEvent));
}

// The address of a [[follow]] component's rotator, and the object it is a
// property of in `owner`; 0 with `why` when a link is None.
std::uintptr_t RotatorAt(const Path& path, std::string& why, std::uintptr_t& owner) {
    const Reflection& r = session::Refl();
    std::uintptr_t obj = session::Root(path.root);
    std::string walked = path.root;
    for (std::size_t i = 0; i < path.segments.size(); ++i) {
        if (!obj) {
            why = walked + " is None";
            return 0;
        }
        const std::string& name = path.segments[i].names[0];
        const std::optional<Property> p = r.FindProperty(r.Class(obj), name);
        if (!p) throw std::runtime_error("[[follow]] " + path.text + ": " + r.ClassName(obj) + " has no " + name);
        walked += "." + name;
        if (i + 1 == path.segments.size()) {
            if (p->type != "StructProperty" || p->elementSize != static_cast<std::int32_t>(sizeof(FRotator)))
                throw std::runtime_error("[[follow]] " + path.text + " is a " + p->type + " of " + std::to_string(p->elementSize) +
                                         " bytes, not a rotator");
            owner = obj;
            return obj + p->offset;
        }
        if (p->type != "ObjectProperty") throw std::runtime_error("[[follow]] " + path.text + ": " + walked + " is a " + p->type + ", not an object");
        obj = Ptr(obj + p->offset);
    }
    throw std::logic_error("a [[follow]] component with no segments got past Parse");
}

}  // namespace

void Start(double lightMultiplier) { g.loggedMultiplier = lightMultiplier; }

void Track(const FRotator& clean, const FRotator& drawn) {
    const Reflection& r = session::Refl();
    const std::uintptr_t level = session::Level();
    const std::optional<Property>& levelProp = session::LevelProperty();
    if (!level || !levelProp) return;
    if (!g.installed) {
        Install(session::ProcessEventOf(level));
        g.installed = true;
    }
    const std::vector<Follow>& follows = session::GameProfile().follows;
    for (std::size_t i = 0; i < follows.size(); ++i) {
        const Path& component = follows[i].component;
        Hooked& h = g.hooked.at(i);
        std::string why;
        std::uintptr_t owner = 0;
        const std::uintptr_t at = RotatorAt(component, why, owner);
        if (why != h.why) {
            h.why = why;
            log::Line("follow: %s %s", component.text.c_str(), why.empty() ? "resolves again" : ("does not resolve: " + why).c_str());
        }
        if (owner) {
            const std::optional<Property> ownerLevel = r.FindProperty(r.Class(owner), "Level");
            if (!ownerLevel || ownerLevel->offset != levelProp->offset)
                throw std::runtime_error("[[follow]] " + component.text + " is a property of " + r.ClassName(owner) + ", not of an actor");
        }
        const std::uintptr_t ownerClass = owner ? Ptr(owner + g.layout.cls) : 0;
        std::lock_guard<std::mutex> hold(g.lock);
        h.live = {at, owner, ownerClass, level, levelProp->offset, clean, drawn};
    }
}

void Rest() {
    if (!g.installed) return;
    std::lock_guard<std::mutex> hold(g.lock);
    for (Hooked& h : g.hooked) h.live = {};
}

}  // namespace uht::ue2::follow
