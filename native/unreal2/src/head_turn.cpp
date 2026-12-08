// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "head_turn.h"

#include <cstring>
#include <exception>
#include <initializer_list>
#include <string>
#include <vector>

#include <cameraunlock/camera/head_bones.h>
#include <cameraunlock/logging/file_log.h>

#include "feature_log.h"
#include "session.h"

namespace uht::ue2::head_turn {

namespace head_bones = ::cameraunlock::camera::head_bones;
namespace {

namespace log = cameraunlock::logging;

// The pawn's SetBoneRotation and where its parameters sit, or the head
// actor's RelativeRotation.
struct State {
    std::uintptr_t cls = 0, function = 0;
    std::uintptr_t turned = 0;  // the pawn whose bones, or the head actor that, is turned now
    std::uintptr_t turnedLevel = 0, turnedController = 0;  // where it was turned: nothing is written back outside them
    // [head] actor: its RelativeRotation, the game's own and the one put there.
    std::optional<Property> relative;
    FRotator base{}, put{};
    bool placed = false;
    std::string why;
    std::int32_t boneName = -1, boneTurn = -1, space = -1, alpha = -1, result = -1;
    std::int32_t bone = -1, neck = -1;  // name indices
    std::int32_t parmsSize = 0;
    std::vector<std::uint8_t> params;  // SetBoneRotation's block, kept between calls
    int spaceValue = 0;
    bool off = false, answered = false;
#ifdef UHT_DEV_INPUT
    std::optional<FRotator> devTurn;
#endif
};
State g;

const Head& Wanted() { return *session::GameProfile().head; }

bool IsRotator(const std::optional<Property>& p) {
    return p && p->type == "StructProperty" && p->elementSize == static_cast<std::int32_t>(sizeof(FRotator));
}

void SwitchOff(const std::string& why) {
    g.off = true;
    feature::Off("head", why);
}

// One SetBoneRotation(bone, turn, space, alpha) on the pawn; what it answers.
// Alpha 0 hands the bone back to the game's animation.
bool SetBone(std::uintptr_t pawn, std::int32_t bone, const FRotator& turn, float alpha) {
    std::vector<std::uint8_t>& params = g.params;
    ZeroParms(params, g.parmsSize);
    std::memcpy(params.data() + g.boneName, &bone, sizeof(bone));
    std::memcpy(params.data() + g.boneTurn, &turn, sizeof(turn));
    if (g.space >= 0) std::memcpy(params.data() + g.space, &g.spaceValue, sizeof(g.spaceValue));
    if (g.alpha >= 0) std::memcpy(params.data() + g.alpha, &alpha, sizeof(alpha));
    session::Invoke(pawn, g.function, params.data());
    std::uint32_t answer = 0;
    if (g.result >= 0) std::memcpy(&answer, params.data() + g.result, sizeof(answer));
    return g.result < 0 || answer != 0;
}

// [head] actor: the head actor the profile's path names now, 0 when it names none.
std::uintptr_t HeadActor(std::string& why) { return session::ReadObject(*Wanted().actor, "[head] actor", why); }

// The head handed back to the game. Bones get alpha 0 on the pawn last
// turned, while that pawn is still the player's; an attached head actor gets
// back the RelativeRotation the game gave it, while the profile's path still
// names that actor. Called when a frame is not posed, the pawn or the head
// actor changes, or the view is not turned off the clean one.
void Release(std::uintptr_t liveController) {
    const std::uintptr_t turned = g.turned;
    g.turned = 0;
    if (!turned) return;
    // `liveController` is the controller of the frame being drawn now (0 when
    // it has none), so it is not freed. Another controller or another level
    // (the old one's objects freed): the head is left as it is, never written.
    if (!liveController || liveController != g.turnedController || session::LevelOf(liveController) != g.turnedLevel) {
        g.placed = false;
        return;
    }
    if (Wanted().actor) {
        std::string why;
        if (g.placed && g.relative && HeadActor(why) == turned) {
            // Only a rotation still the one put there is given back: one the game wrote since stays.
            void* at = reinterpret_cast<void*>(turned + g.relative->offset);
            FRotator now;
            std::memcpy(&now, at, sizeof(now));
            if (now == g.put) std::memcpy(at, &g.base, sizeof(FRotator));
        }
        g.placed = false;
        return;
    }
    if (!g.function || session::PawnOf(liveController) != turned) return;
    SetBone(turned, g.bone, FRotator{}, 0.0f);
    if (g.neck >= 0) SetBone(turned, g.neck, FRotator{}, 0.0f);
}

bool TypeIs(const std::string& type, std::initializer_list<const char*> want) {
    for (const char* w : want)
        if (type == w) return true;
    return false;
}

// [head] actor: the head actor's RelativeRotation (its turn off the bone it
// is attached to) set to the game's own plus the head's turn. The game's is
// taken again whenever it writes one of its own.
void TurnActor(const FRotator& turn) {
    const Reflection& r = session::Refl();
    const std::string& text = Wanted().actor->text;
    std::string why;
    const std::uintptr_t actor = HeadActor(why);
    if (why != g.why) {
        g.why = why;
        log::Line("head: %s", why.empty() ? (text + " is there").c_str() : ("no " + text + ": " + why).c_str());
    }
    if (actor != g.turned) Release(session::Controller());
    if (!actor) return;
    if (const std::uintptr_t cls = r.Class(actor); cls != g.cls) {
        g.cls = cls;
        g.relative = r.FindProperty(cls, "RelativeRotation");
        if (!IsRotator(g.relative)) {
            const std::string off = text + " is a " + r.ClassName(actor) + ", which has no RelativeRotation rotator";
            log::Line("head: %s; the head is not turned", off.c_str());
            SwitchOff(off);
            return;
        }
        log::Line("head: %s (%s) is turned through its RelativeRotation", text.c_str(), r.PathName(actor).c_str());
    }
    if (turn == FRotator{}) {
        Release(session::Controller());
        return;
    }
    void* at = reinterpret_cast<void*>(actor + g.relative->offset);
    FRotator now;
    std::memcpy(&now, at, sizeof(now));
    if (!g.placed || now != g.put) g.base = now;
    const FRotator add = OnAxes(turn, Wanted().axes);
    g.put = FRotator{Wrapped(g.base.pitch + add.pitch), Wrapped(g.base.yaw + add.yaw), Wrapped(g.base.roll + add.roll)};
    std::memcpy(at, &g.put, sizeof(g.put));
    g.placed = true;
    g.turned = actor;
    g.turnedLevel = session::Level();
    g.turnedController = session::Controller();
    if (!g.answered) {
        g.answered = true;
        log::Line("head: the first turn (pitch %d, yaw %d, roll %d units) put %s's RelativeRotation at %d, %d, %d from %d, %d, %d", turn.pitch,
                  turn.yaw, turn.roll, text.c_str(), g.put.pitch, g.put.yaw, g.put.roll, g.base.pitch, g.base.yaw, g.base.roll);
    }
}

// The pawn's class has changed: its SetBoneRotation and the head's names are
// read again. False, with the head off, when this class cannot turn them.
bool LearnBones(std::uintptr_t pawn, std::uintptr_t cls) {
    const Reflection& r = session::Refl();
    const Head& head = Wanted();
    const int keepSpace = g.cls ? g.spaceValue : head.space;
#ifdef UHT_DEV_INPUT
    const std::optional<FRotator> keepTurn = g.devTurn;
#endif
    g = {};
    g.cls = cls;
    g.spaceValue = keepSpace;
#ifdef UHT_DEV_INPUT
    g.devTurn = keepTurn;
#endif
    g.function = r.FindFunction(cls, "SetBoneRotation");
    if (!g.function) {
        const std::string why = r.ClassName(pawn) + " has no SetBoneRotation";
        log::Line("head: %s, so its head is not turned", why.c_str());
        SwitchOff(why);
        return false;
    }
    g.parmsSize = r.ParmsSize(g.function);
    // BoneName must be a name, BoneTurn a rotator, Space an int and Alpha a float.
    std::string names, badType;
    for (const auto& [name, p] : r.Parameters(g.function)) {
        names += (names.empty() ? "" : ", ") + p.type + " " + name;
        const auto take = [&](std::int32_t& at, std::initializer_list<const char*> want) {
            if (TypeIs(p.type, want)) at = p.offset;
            else badType += "; " + name + " is a " + p.type;
        };
        if (p.flags & CPF_ReturnParm) g.result = p.offset;
        else if (_stricmp(name.c_str(), "BoneName") == 0) take(g.boneName, {"NameProperty"});
        else if (_stricmp(name.c_str(), "BoneTurn") == 0) take(g.boneTurn, {"StructProperty"});
        else if (_stricmp(name.c_str(), "Space") == 0) take(g.space, {"IntProperty"});
        else if (_stricmp(name.c_str(), "Alpha") == 0) take(g.alpha, {"FloatProperty"});
    }
    g.bone = r.FindName(head.bone);
    g.neck = head.neck.empty() ? -1 : r.FindName(head.neck);
    if (g.boneName < 0 || g.boneTurn < 0 || g.bone < 0 || (!head.neck.empty() && g.neck < 0) || !badType.empty()) {
        const std::string why = r.ClassName(pawn) + ".SetBoneRotation(" + names + ") lacks a BoneName name or a BoneTurn rotator" + badType +
                                ", or the game has no name " + head.bone + (head.neck.empty() ? "" : " or " + head.neck);
        log::Line("head: %s; the head is not turned", why.c_str());
        SwitchOff(why);
        return false;
    }
    log::Line("head: %s.SetBoneRotation(%s) turns %s%s%s, space %d", r.ClassName(pawn).c_str(), names.c_str(), head.bone.c_str(),
              g.neck >= 0 ? " and " : "", head.neck.c_str(), g.spaceValue);
    return true;
}

// The pawn's head bone, and its neck's share, turned by `turn`; with no turn
// the bones go back to the game.
void TurnBones(std::uintptr_t controller, const FRotator& turn) {
    const std::uintptr_t pawn = session::PawnOf(controller);
    if (pawn != g.turned) Release(controller);
    if (!pawn) return;
    if (const std::uintptr_t cls = session::Refl().Class(pawn); cls != g.cls && !LearnBones(pawn, cls)) return;
    if (turn == FRotator{}) {
        Release(session::Controller());
        return;
    }
    const FRotator onBone = OnAxes(turn, Wanted().axes);
    const double headShare = g.neck >= 0 ? 1.0 - head_bones::kNeckShare : 1.0;
    const auto share = [](const FRotator& t, double s) {
        return FRotator{static_cast<std::int32_t>(t.pitch * s), static_cast<std::int32_t>(t.yaw * s), static_cast<std::int32_t>(t.roll * s)};
    };
    bool found = SetBone(pawn, g.bone, share(onBone, headShare), 1.0f);
    if (g.neck >= 0) found = SetBone(pawn, g.neck, share(onBone, head_bones::kNeckShare), 1.0f) && found;
    g.turned = pawn;
    g.turnedLevel = session::Level();
    g.turnedController = controller;
    if (!g.answered) {
        g.answered = true;
        log::Line("head: the first turn (pitch %d, yaw %d, roll %d units) %s", turn.pitch, turn.yaw, turn.roll,
                  found ? "was taken by the mesh" : "was refused: the pawn's mesh has no such bone");
        if (!found) {
            g.turned = 0;
            SwitchOff("the player's mesh has no bone " + Wanted().bone);
        }
    }
}

}  // namespace

bool Turn(std::uintptr_t controller, const FRotator& clean, const FRotator& drawn) {
    if (!session::GameProfile().head || g.off) return false;
    try {
        FRotator turn = TurnFrom(clean, drawn);
#ifdef UHT_DEV_INPUT
        if (g.devTurn) turn = *g.devTurn;
#endif
        if (Wanted().actor) TurnActor(turn);
        else TurnBones(controller, turn);
    } catch (const std::exception& e) {
        log::Line("head: %s; the head is not turned again in this level", e.what());
        g.turned = 0;
        SwitchOff(e.what());
    }
    return true;
}

void HandBack(std::uintptr_t actor) {
    if (!g.turned) return;
    try {
        Release(session::Failed() || !actor ? 0 : session::ControllerOf(actor));
    } catch (const std::exception& e) {
        log::Line("head: handing the bones back failed: %s", e.what());
        g.off = true;
    }
}

void LevelChanged() {
    const std::optional<Head>& head = session::GameProfile().head;
    const int space = g.cls ? g.spaceValue : (head ? head->space : 0);
    g = {};
    g.spaceValue = space;
}

#ifdef UHT_DEV_INPUT
void DevTurn(const std::optional<FRotator>& turn) { g.devTurn = turn; }
void DevSpace(int space) { g.spaceValue = space; }
#endif

}  // namespace uht::ue2::head_turn
