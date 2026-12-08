// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "ascent_coop.h"

#include <array>
#include <iterator>
#include <stdexcept>
#include <string>
#include <vector>

#include <cameraunlock/logging/file_log.h>

#include <cameraunlock/unreal/ue_call.h>
#include <cameraunlock/unreal/ue_object_sweep.h>
#include <cameraunlock/unreal/ue_objects.h>

namespace uht::ascent::coop {
namespace {

namespace log = ::cameraunlock::logging;

constexpr int kPlayers = 4;
// ECollisionEnabled's NoCollision, read off the enum.
std::uint8_t g_noCollision = 0;
// A local player list longer than this was not read from a game instance.
constexpr std::int32_t kMostLocalPlayers = 8;

const ue::Discovery* g_d = nullptr;
const cu::Reflection* g_refl = nullptr;

struct Fields {
    std::uintptr_t mapsSettings = 0;                // GameMapsSettings' default object
    std::int32_t splitByte = 0;                     // its bUseSplitscreen bit
    std::uint8_t splitMask = 0;
    std::int32_t twoLayout = 0, threeLayout = 0, fourLayout = 0;
    std::uintptr_t world = 0;                       // the World class
    std::int32_t owningGameInstance = 0;            // World's
    std::int32_t localPlayers = 0;                  // GameInstance's
    std::uintptr_t coopCamera = 0;                  // TheAscentCoopCamera
    std::int32_t collisionMesh = 0;                 // its PlayerCollisionMesh
};
Fields g_f;
cu::ScriptFunction g_viewTarget, g_getCollision, g_setCollision;

struct Seen {
    std::uint64_t frame = 0;
    bool drawn = false;
};
std::array<Seen, kPlayers> g_seen{};
std::uint64_t g_frame = 0;
// Whether the co-op camera's capsule was found on something else, said once.
bool g_saidNotCoopCamera = false;

// What the game had bUseSplitscreen at before it was first turned on here.
bool g_splitChanged = false;
bool g_gameSplit = false;

// The co-op camera's capsule switched off here, and the collision the game had on it.
std::uintptr_t g_capsule = 0;
std::int32_t g_capsuleIndex = -1;
std::uint8_t g_gameCollision = 0;

template <class T>
T Read(std::uintptr_t at) {
    return *reinterpret_cast<const T*>(at);
}

std::int32_t Offset(std::uintptr_t cls, const char* path, const char* name, const char* type) {
    const auto f = g_refl->Find(cls, name);
    if (!f) throw std::runtime_error(std::string(path) + "." + name + " is not reflected");
    if (f->type != type) throw std::runtime_error(std::string(path) + "." + name + " is a " + f->type + ", not a " + type);
    return f->offset;
}

std::int32_t ByteOffset(std::uintptr_t cls, const char* path, const char* name) {
    const auto f = g_refl->Find(cls, name);
    if (!f || f->size != 1) throw std::runtime_error(std::string(path) + "." + name + " is not a one-byte property");
    return f->offset;
}

bool SplitOn() { return (Read<std::uint8_t>(g_f.mapsSettings + g_f.splitByte) & g_f.splitMask) != 0; }

void WriteSplit(bool on) {
    auto* const at = reinterpret_cast<std::uint8_t*>(g_f.mapsSettings + g_f.splitByte);
    *at = on ? static_cast<std::uint8_t>(*at | g_f.splitMask) : static_cast<std::uint8_t>(*at & ~g_f.splitMask);
}

}  // namespace

std::int32_t LocalPlayers(std::uintptr_t controller) {
    const cu::Objects& o = g_d->objects;
    const std::uintptr_t world = o.Outer(o.Outer(controller));
    if (o.Class(world) != g_f.world) return 0;
    const std::uintptr_t instance = Read<std::uintptr_t>(world + g_f.owningGameInstance);
    if (!instance) return 0;
    const std::int32_t count = Read<std::int32_t>(instance + g_f.localPlayers + 8);
    return count >= 0 && count <= kMostLocalPlayers ? count : 0;
}

namespace {

void SetSplit(bool wanted) {
    const bool current = SplitOn();
    if (wanted && !g_splitChanged) {
        g_splitChanged = true;
        g_gameSplit = current;
    }
    if (!g_splitChanged) return;
    const bool value = wanted || g_gameSplit;
    if (!wanted) g_splitChanged = false;
    if (value == current) return;
    WriteSplit(value);
    if (wanted)
        log::Line("co-op: the screen is split, one part for each local player's first-person view");
    else
        log::Line("co-op: the screen is the game's again (split %s)", value ? "on" : "off");
}

std::uint8_t Collision(std::uintptr_t component) {
    cu::ScriptFunction::Frame f(g_getCollision);
    f.Call(component);
    return f.Get<std::uint8_t>("ReturnValue");
}

void SetCollision(std::uintptr_t component, std::uint8_t value) {
    cu::ScriptFunction::Frame f(g_setCollision);
    f.Set("NewType", value);
    f.Call(component);
}

// The capsule goes back to what the game had, if it is still the engine's: a
// camera the engine destroyed took its capsule with it, and the next comes up
// with the game's own setting.
void RestoreCapsule() {
    if (!g_capsule) return;
    if (cu::Live(g_d->objects, g_capsule, g_capsuleIndex)) {
        SetCollision(g_capsule, g_gameCollision);
        log::Line("co-op: the shared camera's capsule holds the players in again (collision %u)", g_gameCollision);
    }
    g_capsule = 0;
}

// While the screen is split each player sees from their own eyes, so the
// shared camera's capsule, which keeps everyone inside its one picture, lets
// them walk apart.
void FreeCapsule(std::uintptr_t controller) {
    cu::ScriptFunction::Frame target(g_viewTarget);
    target.Call(controller);
    const std::uintptr_t camera = target.Get<std::uintptr_t>("ReturnValue");
    if (!camera) return;
    if (!g_refl->IsA(g_d->objects.Class(camera), g_f.coopCamera)) {
        if (!g_saidNotCoopCamera)
            log::Line("co-op: the view target is a %s, not the shared co-op camera, so the players are held within its capsule",
                      g_d->objects.ClassName(camera).c_str());
        g_saidNotCoopCamera = true;
        return;
    }
    const std::uintptr_t capsule = Read<std::uintptr_t>(camera + g_f.collisionMesh);
    if (!capsule || (capsule == g_capsule && cu::Live(g_d->objects, g_capsule, g_capsuleIndex))) return;
    RestoreCapsule();
    g_capsule = capsule;
    g_capsuleIndex = Read<std::int32_t>(capsule + cu::kUObjectIndex);
    g_gameCollision = Collision(capsule);
    SetCollision(capsule, g_noCollision);
    log::Line("co-op: the shared camera's capsule lets the players through while the screen is split (the game had collision %u)",
              g_gameCollision);
}

}  // namespace

void Install(const ue::Discovery& discovery, const cu::Reflection& refl) {
    g_d = &discovery;
    g_refl = &refl;
    const char* paths[] = {
        "/Script/EngineSettings.GameMapsSettings",          // 0
        "/Script/EngineSettings.Default__GameMapsSettings", // 1
        "/Script/Engine.World",                             // 2
        "/Script/Engine.GameInstance",                      // 3
        "/Script/TheAscent.TheAscentCoopCamera",            // 4
    };
    const auto t = discovery.objects.FindPaths(std::vector<std::string>(std::begin(paths), std::end(paths)));
    for (std::size_t i = 0; i < t.size(); ++i)
        if (!t[i]) throw std::runtime_error(std::string(paths[i]) + " is not loaded");
    g_f.mapsSettings = t[1];
    const auto split = refl.Find(t[0], "bUseSplitscreen");
    if (!split || split->type != "BoolProperty" || !refl.BoolBit(*split, g_f.splitByte, g_f.splitMask))
        throw std::runtime_error("GameMapsSettings.bUseSplitscreen is not a reflected bool");
    g_f.twoLayout = ByteOffset(t[0], paths[0], "TwoPlayerSplitscreenLayout");
    g_f.threeLayout = ByteOffset(t[0], paths[0], "ThreePlayerSplitscreenLayout");
    g_f.fourLayout = ByteOffset(t[0], paths[0], "FourPlayerSplitscreenLayout");
    g_f.world = t[2];
    g_f.owningGameInstance = Offset(t[2], paths[2], "OwningGameInstance", "ObjectProperty");
    g_f.localPlayers = Offset(t[3], paths[3], "LocalPlayers", "ArrayProperty");
    g_f.coopCamera = t[4];
    g_f.collisionMesh = Offset(t[4], paths[4], "PlayerCollisionMesh", "ObjectProperty");
    const std::uintptr_t pe = discovery.processEvent;
    g_viewTarget = cu::ScriptFunction(refl, pe, "/Script/Engine.Controller:GetViewTarget");
    g_getCollision = cu::ScriptFunction(refl, pe, "/Script/Engine.PrimitiveComponent:GetCollisionEnabled");
    g_setCollision = cu::ScriptFunction(refl, pe, "/Script/Engine.PrimitiveComponent:SetCollisionEnabled");
    g_viewTarget.Param("ReturnValue", sizeof(std::uintptr_t));
    g_getCollision.Param("ReturnValue", sizeof(std::uint8_t));
    g_setCollision.Param("NewType", sizeof(std::uint8_t));
    g_noCollision = cu::EnumByte(discovery.objects, "/Script/Engine.ECollisionEnabled", "NoCollision");
    log::Line("co-op: the game's split screen is %s; it is split while a player is in first person with two or more local players",
              SplitOn() ? "on" : "off");
}

void Settled(int player, std::uintptr_t controller, bool drawn) {
    if (player == 0) ++g_frame;
    g_seen[static_cast<std::size_t>(player)] = {g_frame, drawn};
    bool anyDrawn = false;
    for (const Seen& s : g_seen) anyDrawn = anyDrawn || (s.drawn && s.frame + kGoneFrames >= g_frame);
    const bool split = anyDrawn && LocalPlayers(controller) >= 2;
    SetSplit(split);
    if (split)
        FreeCapsule(controller);
    else
        RestoreCapsule();
}

std::uint64_t PlayerOneFrames() { return g_frame; }

std::optional<cu::split::Part> PartOf(int player, std::uintptr_t controller) {
    if (!SplitOn()) return cu::split::Part{};
    return cu::split::PartOf(player, LocalPlayers(controller), static_cast<cu::split::Two>(Read<std::uint8_t>(g_f.mapsSettings + g_f.twoLayout)),
                             static_cast<cu::split::Three>(Read<std::uint8_t>(g_f.mapsSettings + g_f.threeLayout)),
                             static_cast<cu::split::Four>(Read<std::uint8_t>(g_f.mapsSettings + g_f.fourLayout)));
}

}  // namespace uht::ascent::coop
