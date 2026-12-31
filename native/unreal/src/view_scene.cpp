// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "view_scene.h"

#include <Windows.h>

#include <algorithm>
#include <stdexcept>

#include <cameraunlock/logging/file_log.h>

#include "trackers.h"
#include <cameraunlock/unreal/ue_object_sweep.h>
#include <cameraunlock/unreal/ue_params.h>

namespace uht::view {
namespace {

namespace log = ::cameraunlock::logging;

std::int32_t Offset(const cu::Reflection& refl, std::uintptr_t cls, const char* clsName, const char* name,
                    cu::Field* out = nullptr) {
    const auto f = refl.Find(cls, name);
    if (!f) throw std::runtime_error(std::string(clsName) + "." + name + " is not reflected");
    if (out) *out = *f;
    return f->offset;
}

}  // namespace

ue::PathReader::Invoke ProcessEventOf(const ue::Discovery& discovery) {
    const std::uintptr_t processEvent = discovery.processEvent;
    return [processEvent](std::uintptr_t object, std::uintptr_t fn, std::uint8_t* params) {
        using ProcessEvent = void(__fastcall*)(std::uintptr_t, std::uintptr_t, void*);
        reinterpret_cast<ProcessEvent>(processEvent)(object, fn, params);
    };
}

ControllerFields FindControllerFields(const cu::Reflection& refl) {
    const auto types = refl.Objs().FindPaths({"/Script/Engine.PlayerController", "/Script/Engine.PlayerCameraManager"});
    if (!types[0] || !types[1]) throw std::runtime_error("PlayerController or PlayerCameraManager is not loaded");
    ControllerFields fields;
    fields.pawn = Offset(refl, types[0], "PlayerController", "Pawn");
    fields.cameraManager = Offset(refl, types[0], "PlayerController", "PlayerCameraManager");
    if (const auto cursor = refl.Find(types[0], "bShowMouseCursor")) {
        if (!refl.BoolBit(*cursor, fields.cursorByte, fields.cursorMask))
            throw std::runtime_error("PlayerController.bShowMouseCursor is not a BoolProperty");
    } else {
        // A build that strips bShowMouseCursor from reflection still packs it
        // in the bit before bEnableClickEvents, its neighbour in
        // APlayerController's declaration (outer-worlds-spacers-choice-edition-headtracking
        // its notes, "bShowMouseCursor is not registered").
        cu::Field click;
        Offset(refl, types[0], "PlayerController", "bEnableClickEvents", &click);
        std::uint8_t clickMask = 0;
        if (!refl.BoolBit(click, fields.cursorByte, clickMask) || clickMask == 1)
            throw std::runtime_error("PlayerController.bShowMouseCursor is not reflected, and bEnableClickEvents is not a bitfield bool past the first bit");
        fields.cursorMask = static_cast<std::uint8_t>(clickMask >> 1);
        log::Line("view: bShowMouseCursor is not reflected; reading the bit before bEnableClickEvents, byte +0x%x mask 0x%02x",
                  fields.cursorByte, fields.cursorMask);
    }
    cu::Field viewTarget;
    Offset(refl, types[1], "PlayerCameraManager", "ViewTarget", &viewTarget);
    const std::uintptr_t viewTargetStruct = refl.PropertyStruct(viewTarget);
    fields.viewTarget = viewTarget.offset + Offset(refl, viewTargetStruct, "TViewTarget", "Target");
    return fields;
}

void RootAtWorld(ue::Path& path) {
    const char* via = path.anyRoot                    ? nullptr
                    : path.root == "game_instance" ? "OwningGameInstance"
                    : path.root == "game_mode"     ? "AuthorityGameMode"
                    : path.root == "game_state"    ? "GameState"
                                                   : nullptr;
    if (!via) return;
    path.root = "world";
    path.segments.insert(path.segments.begin(), ue::Path::Segment{ue::Path::Segment::Step::Property, {via}, {}});
}

void RootPathsAtWorld(profile::Profile& profile) {
    for (profile::Gate& gate : profile.gates) {
        RootAtWorld(gate.path);
        for (ue::Path& path : gate.unless) RootAtWorld(path);
        for (ue::Path& path : gate.unlessAny) RootAtWorld(path);
    }
    for (ue::Path& path : profile.cursorUnless) RootAtWorld(path);
    for (ue::Path& path : profile.stereo.flatWhile) RootAtWorld(path);
    for (ue::Path& path : profile.stereo.without) RootAtWorld(path);
    for (ue::Path& path : profile.vr.hands) RootAtWorld(path);
    if (profile.held) RootAtWorld(profile.held->object), RootAtWorld(profile.held->body);
    if (profile.held && profile.held->action) RootAtWorld(*profile.held->action);
    for (ue::Path& path : profile.vr.glass) RootAtWorld(path);
    for (ue::Path& path : profile.vr.flatWhile) RootAtWorld(path);
    if (profile.playerActor) RootAtWorld(*profile.playerActor);
    if (profile.collision.line) RootAtWorld(profile.collision.line->on);
    for (profile::Follow& f : profile.follows) RootAtWorld(f.component);
    for (profile::EyeParameter& e : profile.eyeParameters) RootAtWorld(e.material);
    for (profile::EyeAnchor& e : profile.eyeAnchors) {
        RootAtWorld(e.component);
        if (e.presentWhile) RootAtWorld(*e.presentWhile);
    }
    if (profile.ads)
        for (ue::Path& path : profile.ads->aiming) RootAtWorld(path);
    if (profile.zoom.base) RootAtWorld(*profile.zoom.base);
    if (profile.reticle && profile.reticle->height) RootAtWorld(*profile.reticle->height);
    if (profile.head) RootAtWorld(profile.head->mesh);
    if (profile.head)
        for (ue::Path& path : profile.head->pieces) RootAtWorld(path);
    if (profile.head && profile.head->online) RootAtWorld(*profile.head->online);
    if (profile.firstPerson) {
        RootAtWorld(profile.firstPerson->body);
        for (ue::Path& path : profile.firstPerson->thirdPersonWhile) RootAtWorld(path);
    }
}

Scene::Scene(const ue::Discovery& discovery, const cu::Reflection& refl, const ControllerFields& fields)
    : d_(discovery), refl_(refl), fields_(fields), paths_(refl, ProcessEventOf(discovery), &NowMs) {
    const auto types = discovery.objects.FindPaths(
        {"/Script/Engine.PlayerController", "/Script/Engine.GameInstance", "/Script/Engine.World"});
    const auto offsetOf = [&](std::uintptr_t type, const char* name) {
        const auto f = type ? refl.Find(type, name) : std::nullopt;
        return f ? f->offset : -1;
    };
    player_ = offsetOf(types[0], "Player");
    localPlayers_ = offsetOf(types[1], "LocalPlayers");
    owningGameInstance_ = offsetOf(types[2], "OwningGameInstance");
}

Roots Scene::RootsOf(std::uintptr_t controller) {
    const std::uintptr_t manager = ReadAt<std::uintptr_t>(controller + fields_.cameraManager);
    Roots roots{controller, ReadAt<std::uintptr_t>(controller + fields_.pawn), manager,
                manager ? ReadAt<std::uintptr_t>(manager + fields_.viewTarget) : 0};
    if (!roots.pawn && playerActor_) {
        std::string why;
        const auto v = Read(*playerActor_, roots, why);
        // An actor of the world just left stays live until garbage collection,
        // and the class search would still find it.
        const std::uintptr_t world = WorldOf(controller);
        if (v && v->kind == ue::Value::Kind::Object && v->object && world && WorldOf(v->object) == world) roots.pawn = v->object;
    }
    return roots;
}

std::uintptr_t Scene::WorldOf(std::uintptr_t controller) const {
    const cu::Objects& o = d_.objects;
    const std::uintptr_t world = o.Outer(o.Outer(controller));
    return o.ClassName(world) == "World" ? world : 0;
}

std::uintptr_t Scene::RootOf(const ue::Path& path, const Roots& roots) const {
    const std::string& name = path.root;
    if (path.anyRoot) return 0;
    if (name == "controller") return roots.controller;
    if (name == "pawn") return roots.pawn;
    if (name == "camera_manager") return roots.manager;
    if (name == "view_target") return roots.viewTarget;
    return WorldOf(roots.controller);
}

bool Scene::ClassMatches(std::uintptr_t object, const std::vector<std::string>& patterns) const {
    return cu::ClassMatches(d_.objects, refl_, d_.objects.Class(object), patterns);
}

std::optional<ue::Value> Scene::Read(const ue::Path& path, const Roots& roots, std::string& why, bool* missing) {
    return paths_.Read(path, RootOf(path, roots), why, missing);
}

std::uintptr_t Scene::ObjectOf(const ue::Path& path, const Roots& roots, const std::vector<std::string>& classes) {
    std::string why;
    const auto v = Read(path, roots, why);
    if (!v || v->kind != ue::Value::Kind::Object || !v->object || !ClassMatches(v->object, classes)) return 0;
    return v->object;
}

bool Scene::AllTruthy(const std::vector<ue::Path>& paths, const Roots& roots) {
    for (const ue::Path& path : paths) {
        std::string why;
        const auto v = Read(path, roots, why);
        if (!v || !v->Truthy()) return false;
    }
    return true;
}

bool Scene::AnyTruthy(const std::vector<ue::Path>& paths, const Roots& roots) {
    for (const ue::Path& path : paths) {
        std::string why;
        const auto v = Read(path, roots, why);
        if (v && v->Truthy()) return true;
    }
    return false;
}

cu::FVector Scene::ReturnedVector(const cu::ScriptFunction::Frame& frame) const {
    return cu::GetVector(frame, "ReturnValue", d_.layout.realSize);
}

int Scene::LocalPlayerOf(std::uintptr_t controller) const {
    const std::uintptr_t local = ReadAt<std::uintptr_t>(controller + player_);
    const std::uintptr_t world = WorldOf(controller);
    if (!local || !world) return kPlayerUnread;
    const std::uintptr_t instance = ReadAt<std::uintptr_t>(world + owningGameInstance_);
    if (!instance) return kPlayerUnread;
    const std::uintptr_t data = ReadAt<std::uintptr_t>(instance + localPlayers_);
    const std::int32_t count = ReadAt<std::int32_t>(instance + localPlayers_ + 8);
    return PlayerAmong(local, reinterpret_cast<const std::uintptr_t*>(data), data ? count : 0, Trackers::kMaxPlayers);
}

std::int32_t Scene::LocalPlayerCount(std::uintptr_t controller) const {
    if (!TellsPlayersApart()) return 0;
    const std::uintptr_t world = WorldOf(controller);
    const std::uintptr_t instance = world ? ReadAt<std::uintptr_t>(world + owningGameInstance_) : 0;
    const std::int32_t count = instance ? ReadAt<std::int32_t>(instance + localPlayers_ + 8) : 0;
    return count >= 0 && count <= kMostLocalPlayers ? count : 0;
}

std::string Scene::LocalPlayerName(std::uintptr_t controller) const {
    const std::uintptr_t local = ReadAt<std::uintptr_t>(controller + player_);
    const std::uintptr_t world = WorldOf(controller);
    const std::uintptr_t instance = world ? ReadAt<std::uintptr_t>(world + owningGameInstance_) : 0;
    const std::int32_t count = instance ? ReadAt<std::int32_t>(instance + localPlayers_ + 8) : 0;
    return (local ? d_.objects.ClassName(local) + " " + d_.objects.PathName(local) : std::string("no local player")) +
           ", " + std::to_string(count) + " in the game instance's LocalPlayers";
}

int Scene::PlayerOf(std::uintptr_t controller) const {
    if (!TellsPlayersApart()) return 0;
    const int player = LocalPlayerOf(controller);
    return player == kPlayerUnread ? 0 : player;
}

double NowMs() {
    LARGE_INTEGER now{}, freq{};
    QueryPerformanceCounter(&now);
    QueryPerformanceFrequency(&freq);
    return static_cast<double>(now.QuadPart) * 1000.0 / static_cast<double>(freq.QuadPart);
}

}  // namespace uht::view
