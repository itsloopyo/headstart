// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "arm.h"

#include <stdexcept>
#include <string>
#include <utility>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/re_engine/app_entries.h>
#include <cameraunlock/re_engine/tdb.h>

#include "rt/rt.h"

namespace uht::re::arm {
namespace {

namespace log = cameraunlock::logging;

Arm* g_arm = nullptr;

struct alignas(16) EngineQuat {
    float x, y, z, w;
};

Quat FromEngine(const EngineQuat& q) { return {q.x, q.y, q.z, q.w}; }
EngineQuat ToEngine(const Quat& q) {
    return {static_cast<float>(q.X), static_cast<float>(q.Y), static_cast<float>(q.Z), static_cast<float>(q.W)};
}

std::wstring Wide(const std::string& s) { return std::wstring(s.begin(), s.end()); }

}  // namespace

Arm::Arm(Player& player, const profile::Arm& arm, Sights& sights)
    : profile_(arm), player_(&player), sights_(&sights), shares_(arm.joints.size(), 1.0 / arm.joints.size()) {
    getJoints_ = reinterpret_cast<Getter>(rt::MethodCode("via.Transform", "get_Joints", 0));
    jointName_ = reinterpret_cast<Getter>(rt::MethodCode("via.Joint", "get_Name", 0, "System.String"));
    jointParent_ = reinterpret_cast<Getter>(rt::MethodCode("via.Joint", "get_Parent", 0));
    jointRotation_ = reinterpret_cast<QuatGetter>(rt::MethodCode("via.Joint", "get_Rotation", 0, "via.Quaternion"));
    jointLocalRotation_ = reinterpret_cast<QuatGetter>(rt::MethodCode("via.Joint", "get_LocalRotation", 0, "via.Quaternion"));
    const rt::Tdb& tdb = rt::Tdb::Get();
    jointType_ = tdb.FindType("via.Joint");
    if (!jointType_) throw std::runtime_error("arm: the type database has no via.Joint");
    const rt::Method setLocal = tdb.FindMethodTaking(*jointType_, "set_LocalRotation", "via.Quaternion");
    if (!setLocal.fn) throw std::runtime_error("arm: via.Joint has no set_LocalRotation(via.Quaternion) with code");
    setJointLocalRotation_ = reinterpret_cast<QuatSetter>(setLocal.fn);
    tdb.RequireFloats(*tdb.FindType("via.Quaternion"), {"x", "y", "z", "w"}, sizeof(EngineQuat));
    if (arm.held) {
        held_.emplace(std::vector<profile::GateCheck>{*arm.held}, player.Scene(), "[light.arm.held]");
        heldBy_ = arm.held->singleton + "." + (arm.held->field.empty() ? arm.held->method : arm.held->field);
        for (const std::string& step : arm.held->then) heldBy_ += "." + step;
    }
    g_arm = this;
    rt::AppEntries::Get().Hook({{profile_.after, nullptr, &AfterAnimation}, {"EndRendering", nullptr, &AfterRendering}});
    std::string names;
    for (const std::string& j : profile_.joints) names += (names.empty() ? "" : ", ") + j;
    log::Line("arm: %s turn with the beam after %s while the sights are down%s%s", names.c_str(), profile_.after.c_str(),
              held_ ? " and " : "", held_ ? (heldBy_ + " says the light is in the hand").c_str() : "");
}

void Arm::AfterAnimation() {
    // EndRendering did not come since the last turn.
    g_arm->Restore();
    g_arm->Turn();
}

void Arm::AfterRendering() { g_arm->Restore(); }

void Arm::Follow(const Mat4& clean, const Mat4& drawn, double multiplier) {
    want_ = ViewTurn(clean, drawn, multiplier);
    wanted_ = true;
}

bool Arm::Gave(Quat& turn) const {
    if (turned_.empty()) return false;
    turn = given_;
    return true;
}

bool Arm::Find(void* ctx, void* root) {
    // The root is kept when a joint is missing, so it is not looked through
    // again each frame; no joint is, so none turns.
    own_ = {};
    own_.transform = root;
    std::vector<void*> joints, parents;
    const rt::Scene& scene = player_->Scene();
    std::vector<void*> found(profile_.joints.size(), nullptr);
    for (void* joint : scene.Elements(ctx, getJoints_(ctx, root))) {
        if (!joint) continue;
        const std::wstring name = scene.Text(jointName_(ctx, joint));
        for (std::size_t i = 0; i < found.size(); ++i)
            if (name == Wide(profile_.joints[i])) found[i] = joint;
    }
    for (std::size_t i = 0; i < found.size(); ++i) {
        void* parent = found[i] ? jointParent_(ctx, found[i]) : nullptr;
        if (!parent) {
            if (!saidMissing_)
                log::Line("arm: the player's skeleton has no %s under a parent, so the arm is not turned", profile_.joints[i].c_str());
            saidMissing_ = true;
            return false;
        }
        joints.push_back(found[i]);
        parents.push_back(parent);
    }
    own_.joints = std::move(joints);
    own_.parents = std::move(parents);
    saidMissing_ = false;
    return true;
}

void Arm::Turn() {
    if (!wanted_ || off_) return;
    void* ctx = rt::Tdb::Get().ThreadContext();
    if (sights_->Up(ctx)) {
        if (!saidSights_) log::Line("arm: the sights are up, so the arm is left on the gun");
        saidSights_ = true;
        return;
    }
    saidSights_ = false;
    if (held_) {
        std::string why;
        const Gate::Answer a = held_->Ask(ctx, why);
        if (a == Gate::Answer::Unread) {
            if (!saidHeldUnread_)
                log::Line("arm: %s could not be read (%s), so the hand is left to the animation while it cannot", heldBy_.c_str(), why.c_str());
            saidHeldUnread_ = true;
            return;
        }
        saidHeldUnread_ = false;
        const bool empty = a == Gate::Answer::Clear;
        if (empty != saidEmpty_)
            log::Line(empty ? "arm: %s says the light is not in the hand, so the arm is left to the animation"
                            : "arm: %s says the light is in the hand again",
                      heldBy_.c_str());
        saidEmpty_ = empty;
        if (empty) return;
    }
    void* root = player_->Root(ctx);
    if (!root) return;
    if (own_.transform != root && !Find(ctx, root)) return;
    if (own_.joints.empty()) return;
    // A joint freed under us mostly no longer reads as a joint; the skeleton
    // is looked for again then.
    for (std::size_t i = 0; i < own_.joints.size(); ++i)
        if (!rt::Scene::Is(own_.joints[i], jointType_) || !rt::Scene::Is(own_.parents[i], jointType_)) {
            own_ = {};
            return;
        }
    std::vector<Quat> parents, locals, out;
    for (std::size_t i = 0; i < own_.joints.size(); ++i) {
        EngineQuat parent{}, local{};
        jointRotation_(&parent, ctx, own_.parents[i]);
        jointLocalRotation_(&local, ctx, own_.joints[i]);
        parents.push_back(FromEngine(parent));
        locals.push_back(FromEngine(local));
    }
    TurnChain(parents, locals, shares_, want_, out);
    for (std::size_t i = 0; i < out.size(); ++i) {
        turned_.push_back({own_.joints[i], locals[i]});
        const EngineQuat q = ToEngine(out[i]);
        setJointLocalRotation_(ctx, own_.joints[i], &q);
    }
    given_ = want_;
}

void Arm::Restore() {
    if (turned_.empty()) return;
    void* ctx = rt::Tdb::Get().ThreadContext();
    for (const Turned& t : turned_) {
        const EngineQuat q = ToEngine(t.local);
        setJointLocalRotation_(ctx, t.joint, &q);
    }
    turned_.clear();
}

}  // namespace uht::re::arm
