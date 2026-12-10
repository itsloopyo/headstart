// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "sights.h"

#include <Windows.h>

#include <cmath>
#include <stdexcept>
#include <string>

#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/memory/safe_memory.h>
#include <cameraunlock/re_engine/app_entries.h>
#include <cameraunlock/re_engine/scene.h>

#include "rt/rt.h"

namespace uht::re {
namespace {

namespace log = cameraunlock::logging;

Sights* g_sights = nullptr;

bool ReadBool(void* object, int offset, bool& out) {
    __try {
        out = CU_SEH_LOAD(static_cast<const std::uint8_t*>(RT_SEH_FIELD(object, offset))) != 0;
        return true;
    } __except (cameraunlock::memory::MemoryFaultFilter(GetExceptionInformation())) {
        return false;
    }
}

}  // namespace

Sights::Sights(const profile::Ads& ads, Player& player, view::PoseApplier& applier)
    : field_(ads.aiming), player_(&player), applier_(&applier) {
    const rt::Tdb& tdb = rt::Tdb::Get();
    const std::string type = tdb.FullName(player.Type());
    std::string says;
    if (ads.check) {
        check_.emplace(std::vector<profile::GateCheck>{*ads.check}, player.Scene(), "[ads]");
        field_ = ads.check->singleton + "." + ads.check->method;
        for (const std::string& step : ads.check->then) field_ += "." + step;
        says = field_;
    } else {
        const rt::Field f = tdb.FindField(player.Type(), ads.aiming);
        if (f.offset < 0) throw std::runtime_error("[ads] aiming names " + type + "." + ads.aiming + ", which the game does not have");
        if (f.integerSize != 1 || f.typeName != "System.Boolean")
            throw std::runtime_error("[ads] aiming: " + type + "." + ads.aiming + " is a " + f.typeName + ", not a System.Boolean");
        offset_ = f.offset;
        says = type + "." + ads.aiming;
    }
    transformType_ = &rt::TypeNamed("ads", "via.Transform");
    getPosition_ = reinterpret_cast<PositionGetter>(rt::MethodCode("via.Transform", "get_Position", 0, "via.vec3"));
    setPosition_ = reinterpret_cast<PositionSetter>(rt::MethodCodeTaking("ads", "via.Transform", "set_Position", "via.vec3"));
    tdb.RequireFloats(*tdb.FindType("via.vec3"), {"x", "y", "z"}, sizeof(float) * 4);
    g_sights = this;
    rt::AppEntries::Get().Hook({{"LateUpdateBehavior", &BeforeLateUpdate, nullptr}, {"EndRendering", nullptr, &AfterRendering}});
    if (ads.forwardStopMetres > 0) applier.SetForwardStop(ads.forwardStopMetres);
    applier.SetAdsRig(true);
    log::Line("ads: %s says the sights are up; while they are, %s's root carries the lean across the view%s", says.c_str(), type.c_str(),
              ads.forwardStopMetres > 0 ? "" : ", and a lean in has no eye relief stop");
    if (ads.forwardStopMetres > 0) log::Line("ads: a lean in stops %.2f m forward with the sights up", ads.forwardStopMetres);
}

bool Sights::Up(void* ctx) {
    if (check_) {
        std::string why;
        const Gate::Answer a = check_->Ask(ctx, why);
        if (a == Gate::Answer::Unread && !saidUnreadable_) {
            saidUnreadable_ = true;
            log::Line("ads: %s could not be read (%s), so the sights read as down while it cannot", field_.c_str(), why.c_str());
        }
        return a == Gate::Answer::Holds;
    }
    void* component = player_->Component(ctx);
    bool up = false;
    if (!component) return false;
    if (!ReadBool(component, offset_, up)) {
        if (!saidUnreadable_) {
            saidUnreadable_ = true;
            log::Line("ads: %s faulted on read, so the sights read as down", field_.c_str());
        }
        return false;
    }
    return up;
}

void Sights::BeforeLateUpdate() {
    void* ctx = rt::Tdb::Get().ThreadContext();
    // An EndRendering that never came leaves the last offset on.
    g_sights->PutBack(ctx);
    g_sights->Carry(ctx);
}

void Sights::AfterRendering() { g_sights->PutBack(rt::Tdb::Get().ThreadContext()); }

bool Sights::Move(void* ctx, void* root, const float by[3]) const {
    if (!rt::Scene::IsA(root, transformType_)) return false;
    alignas(16) float at[4] = {};
    getPosition_(at, ctx, root);
    alignas(16) const float to[4] = {at[0] + by[0], at[1] + by[1], at[2] + by[2], 0.f};
    if (!std::isfinite(to[0]) || !std::isfinite(to[1]) || !std::isfinite(to[2])) return false;
    setPosition_(ctx, root, to);
    return true;
}

void Sights::Carry(void* ctx) {
    const Vec3 o = applier_->RigOffset();
    const bool wanted = o.x != 0 || o.y != 0 || o.z != 0;
    void* root = wanted ? player_->Root(ctx) : nullptr;
    if (root == stuck_) root = nullptr;
    // The shared frame's centimetres as the engine's metres: (y, z, -x) / 100.
    const float by[3] = {static_cast<float>(o.y / 100), static_cast<float>(o.z / 100), static_cast<float>(-o.x / 100)};
    if (root && Move(ctx, root, by)) {
        carrier_ = root;
        for (int i = 0; i < 3; ++i) carried_[i] = by[i];
    }
    const bool carrying = carrier_ != nullptr;
    if (carrying != saidCarrying_ && carryLogsLeft_ > 0) {
        saidCarrying_ = carrying;
        --carryLogsLeft_;
        log::Line("ads: the player root carries %s%s", carrying ? "the lean" : "no lean", carryLogsLeft_ ? "" : " (said for the last time)");
    }
    const bool lost = wanted && !carrying;
    if (lost != saidLost_) {
        saidLost_ = lost;
        if (lost) log::Line("ads: the player root could not be moved, so the lean across the view is lost while it cannot");
    }
}

// The offset comes back off rather than the old position going back on, so
// whatever the game moved the player by in between is kept.
void Sights::PutBack(void* ctx) {
    if (!carrier_) return;
    void* root = carrier_;
    carrier_ = nullptr;
    const float back[3] = {-carried_[0], -carried_[1], -carried_[2]};
    if (root != player_->Root(ctx)) {
        log::Line("ads: the player was rebuilt while its root carried the lean, so there is nothing to put back");
        return;
    }
    if (!Move(ctx, root, back)) {
        stuck_ = root;
        log::Line("ads: the player root could not be moved as the lean came off it (it does not read as a via.Transform, or its position is not "
                  "finite), %.3f %.3f %.3f m are left on it and it is not moved again",
                  carried_[0], carried_[1], carried_[2]);
    }
}

}  // namespace uht::re
