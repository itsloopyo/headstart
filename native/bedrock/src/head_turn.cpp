// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "head_turn.h"

#include <windows.h>

#include <cstring>

#include "cameraunlock/logging/file_log.h"
#include "cameraunlock/memory/safe_memory.h"
#include "entity_walk.h"
#include "feature_log.h"
#include "memory_probe.h"
#include "session_policy.h"

namespace uht::bedrock::head {
namespace {

// A turn this far off the aim is logged once, as proof the head moves.
constexpr float kLoggedTurnDegrees = 5.0f;

bool g_enabled = false;
discovery::EntityAccess g_access;
// The actor whose entity's owner component was seen to hold the actor itself,
// which is what says the walk's registry and entity are its own.
void* g_checkedActor = nullptr;
bool g_turnLogged = false;
bool g_refusalLogged = false;

void Refuse(const char* why) {
    if (g_refusalLogged) return;
    g_refusalLogged = true;
    cameraunlock::logging::Line("head: %s; the player's head is left alone", why);
}

bool OwnsItself(void* actor) {
    void* const owner =
        ecs::Component(*g_access.Walk, actor, discovery::kActorOwnerComponentHash, g_access.OwnerBytes);
    if (owner == nullptr || !memory::IsReadable(owner, sizeof(void*))) return false;
    return *static_cast<void* const*>(owner) == actor;
}

bool WriteHeadYaw(float* head, const unsigned char* rotation, float yawDegrees, float& written) {
    __try {
        float aim;
        CU_SEH_MEMCPY(&aim, rotation + g_access.AimYawAt, sizeof(aim));
        written = aim + yawDegrees;
        CU_SEH_STORE(&head[0], written);
        return true;
    } __except (cameraunlock::memory::MemoryFaultFilter(GetExceptionInformation())) {
        return false;
    }
}

}  // namespace

void Init(const discovery::EntityAccess& access) {
    g_access = access;
    g_enabled = access.HeadTurn();
    cameraunlock::logging::Line(g_enabled ? "head: the player's head turns with the tracked yaw"
                                          : "head: the head yaw getter's registry walk was not read or disagrees "
                                            "with the camera's, or a component's size was not read (the log above "
                                            "says which); the player's head is left alone");
    if (g_enabled) feature::On("head");
    else feature::Off("head", "the head yaw getter's registry walk or a component's size was not usable");
}

void Turn(void* self, float yawDegrees) {
    if (!g_enabled) return;
    void* const actor = session::LocalPlayer(self);
    if (actor == nullptr) return;
    if (actor != g_checkedActor) {
        if (!OwnsItself(actor)) {
            Refuse("the local player's entity does not lead back to it");
            return;
        }
        g_checkedActor = actor;
    }
    auto* const rotation = static_cast<const unsigned char*>(ecs::Component(
        *g_access.Walk, actor, discovery::kActorRotationComponentHash, g_access.RotationBytes));
    auto* const head = static_cast<float*>(ecs::Component(
        *g_access.Walk, actor, discovery::kActorHeadRotationComponentHash, g_access.HeadRotationBytes));
    if (rotation == nullptr || head == nullptr || !memory::IsWritable(head, g_access.HeadRotationBytes)) {
        Refuse("the local player has no head or aim rotation");
        return;
    }
    float written = 0.0f;
    if (!WriteHeadYaw(head, rotation, yawDegrees, written)) {
        Refuse("the head rotation could not be written");
        return;
    }
    if (!g_turnLogged && (yawDegrees > kLoggedTurnDegrees || yawDegrees < -kLoggedTurnDegrees)) {
        g_turnLogged = true;
        cameraunlock::logging::Line("head: turned %.1f degrees off the aim, head yaw %.1f", yawDegrees, written);
    }
}

}  // namespace uht::bedrock::head
