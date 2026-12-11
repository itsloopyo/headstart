// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "session.h"

#include <atomic>
#include <memory>
#include <stdexcept>
#include <utility>

#include <cameraunlock/logging/file_log.h>

#include "follow.h"
#include "path_reader.h"
#include "reticle.h"

namespace uht::ue2::session {
namespace {

namespace log = cameraunlock::logging;

using ProcessEvent = void(__fastcall*)(std::uintptr_t self, void* edx, std::uintptr_t function, void* parms, void* result);

struct State {
    const Reflection* refl = nullptr;
    std::unique_ptr<PathReader> reader;
    Profile profile;
    std::uint32_t slot = 0;
    std::atomic<bool> failed = false;

    // The controller last drawn for, and its level. When the controller's
    // class or the level changes, the classes read before may be gone, so
    // every cached lookup is dropped.
    std::uintptr_t controller = 0, level = 0;
    std::uintptr_t controllerClass = 0;
    std::optional<Property> pawn, levelProp, viewTarget, hud;
    bool isPlayer = false;
    bool controllerIsPawn = false;
    std::uintptr_t levelClass = 0;
    std::optional<Property> pauser, game;
    // The class of the actor a view is drawn for, and when it is a pawn, its Controller.
    std::uintptr_t actorClass = 0;
    bool actorIsPawn = false;
    std::optional<Property> pawnController;
};
State g;

void ForgetClasses() {
    g.refl->Forget();
    g.reader->Forget();
}

void LearnLevel(std::uintptr_t level) {
    const std::uintptr_t cls = level ? g.refl->Class(level) : 0;
    if (cls == g.levelClass) return;
    g.levelClass = cls;
    g.pauser = cls ? g.refl->FindProperty(cls, "Pauser") : std::nullopt;
    g.game = cls ? g.refl->FindProperty(cls, "Game") : std::nullopt;
    if (cls && g.profile.pausedGate && !g.pauser)
        log::Line("gates: paused off: %s declares no Pauser; the profile can say [gates] paused = false and gate the pause another way",
                  g.refl->Name(cls).c_str());
}

}  // namespace

void Start(const Reflection& refl, Profile profile, std::uint32_t processEventSlot) {
    g.refl = &refl;
    g.slot = processEventSlot;
    g.reader = std::make_unique<PathReader>(refl, &Invoke);
    g.profile = std::move(profile);
}

const Reflection& Refl() { return *g.refl; }
const Profile& GameProfile() { return g.profile; }

void Invoke(std::uintptr_t object, std::uintptr_t function, std::uint8_t* params) {
    const auto pe = reinterpret_cast<ProcessEvent>(Ptr(Ptr(object) + g.slot));
    pe(object, nullptr, function, params, nullptr);
}

std::uintptr_t ProcessEventOf(std::uintptr_t object) { return Body(Ptr(Ptr(object) + g.slot)); }

void Fail(const char* part, const char* why) {
    g.failed = true;
    log::Line("%s: %s; the pose is off for this session", part, why);
    follow::Rest();
    // Called from a detour's catch: nothing may be thrown on into the game from here.
    try {
        reticle::LetGo();
    } catch (const std::exception& e) {
        log::Line("reticle: the crosshair was not put back: %s", e.what());
    }
}

bool Failed() { return g.failed; }

std::uintptr_t ObjectAt(std::uintptr_t obj, const std::optional<Property>& p) { return obj && p ? Ptr(obj + p->offset) : 0; }

std::uintptr_t ControllerOf(std::uintptr_t actor) {
    const Reflection& r = *g.refl;
    const std::uintptr_t cls = r.Class(actor);
    if (cls != g.actorClass) {
        g.actorClass = cls;
        g.pawnController = r.IsA(actor, "Pawn") ? r.FindProperty(cls, "Controller") : std::nullopt;
        g.actorIsPawn = g.pawnController.has_value();
        if (g.actorIsPawn)
            log::Line("view: drawn from the pawn %s (%s); posed for its controller", r.PathName(actor).c_str(), r.ClassName(actor).c_str());
    }
    if (!g.actorIsPawn) return actor;
    return ObjectAt(actor, g.pawnController);
}

bool TakeController(std::uintptr_t controller, bool& forgot) {
    const Reflection& r = *g.refl;
    const std::uintptr_t cls = r.Class(controller);
    forgot = cls != g.controllerClass;
    if (forgot) {
        ForgetClasses();
        g.controllerClass = cls;
        g.isPlayer = r.IsA(controller, "PlayerController") || r.IsA(controller, "PlayerPawn");
        g.pawn = r.FindProperty(cls, "Pawn");
        g.controllerIsPawn = !g.pawn && r.IsA(controller, "Pawn");
        g.levelProp = r.FindProperty(cls, "Level");
        g.viewTarget = r.FindProperty(cls, "ViewTarget");
        g.hud = r.FindProperty(cls, "myHUD");
        g.levelClass = 0;
        log::Line("view: drawn for %s (%s)%s", r.PathName(controller).c_str(), r.ClassName(controller).c_str(),
                  g.isPlayer ? "" : ", not a PlayerController or PlayerPawn, so the pose stays off it");
    }
    if (g.isPlayer) g.controller = controller;
    return g.isPlayer;
}

bool TakeLevel() {
    const std::uintptr_t level = LevelOf(g.controller);
    const bool changed = level != g.level;
    if (changed) {
        g.level = level;
        ForgetClasses();
    }
    LearnLevel(level);
    return changed;
}

std::uintptr_t Controller() { return g.controller; }
std::uintptr_t Level() { return g.level; }
const std::optional<Property>& LevelProperty() { return g.levelProp; }
std::uintptr_t LevelOf(std::uintptr_t controller) { return ObjectAt(controller, g.levelProp); }
std::uintptr_t PawnOf(std::uintptr_t controller) { return g.controllerIsPawn ? controller : ObjectAt(controller, g.pawn); }
std::uintptr_t Pauser() { return ObjectAt(g.level, g.pauser); }

std::uintptr_t Root(const std::string& root) {
    const std::uintptr_t c = g.controller;
    if (root == "controller") return c;
    if (root == "pawn") return PawnOf(c);
    if (root == "level") return g.level;
    if (root == "game") return ObjectAt(g.level, g.game);
    if (root == "hud") return ObjectAt(c, g.hud);
    if (root == "view_target") return ObjectAt(c, g.viewTarget);
    throw std::logic_error("root " + root + " got past ParsePath");
}

std::optional<Value> Read(const Path& path, std::string& why, bool* missing) {
    const std::uintptr_t root = Root(path.root);
    if (!root) {
        why = path.root + " is None";
        return std::nullopt;
    }
    if (path.segments.empty()) {
        Value v;
        v.kind = Value::Kind::Object;
        v.object = root;
        return v;
    }
    return g.reader->Read(path, root, why, missing);
}

std::uintptr_t ReadObject(const Path& path, const char* what, std::string& why) {
    const std::optional<Value> v = Read(path, why);
    if (!v) return 0;
    if (v->kind != Value::Kind::Object) throw std::runtime_error(std::string(what) + " " + path.text + " is not an object");
    if (!v->object) why = path.text + " is None";
    return v->object;
}

bool AnyTruthy(const std::vector<Path>& paths) {
    for (const Path& p : paths) {
        std::string why;
        if (const std::optional<Value> v = Read(p, why); v && v->Truthy()) return true;
    }
    return false;
}

bool SightsUp(const Profile& profile) {
    for (const Path& p : profile.ads->aiming) {
        std::string why;
        if (const std::optional<Value> v = Read(p, why); v && ue2::SightsUp(*v, profile.adsAbove)) return true;
    }
    return false;
}

}  // namespace uht::ue2::session
