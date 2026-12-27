// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "light.h"

#include <Windows.h>

#include <stdexcept>
#include <string>

#include <cameraunlock/effects/follow_turn.h>
#include <cameraunlock/logging/file_log.h>
#include <cameraunlock/memory/safe_memory.h>
#include <cameraunlock/re_engine/tdb.h>

#include "live_light.h"
#include "rt/rt.h"

namespace uht::re::light {
namespace {

namespace log = cameraunlock::logging;

}  // namespace

Carrier::Carrier(const profile::Light& light, double multiplier, rt::Scene& scene)
    : scene_(&scene), multiplier_(static_cast<float>(multiplier)) {
    const rt::Tdb& tdb = rt::Tdb::Get();
    controllerType_ = tdb.FindTypeByShortName(light.component);
    if (!controllerType_) throw std::runtime_error("light: the type database has no type named " + light.component);
    std::vector<std::string> steps{light.field};
    steps.insert(steps.end(), light.then.begin(), light.then.end());
    carried_.push_back({FieldChain(*controllerType_, steps, "light", scene)});
    for (const std::vector<std::string>& path : light.also) carried_.push_back({FieldChain(*controllerType_, path, "light", scene)});
    gameObjectType_ = tdb.FindType("via.GameObject");
    componentType_ = tdb.FindType("via.Component");
    if (!gameObjectType_ || !componentType_) throw std::runtime_error("light: the type database has no via.GameObject or via.Component");
    log::Line("light: %s carries the beam, led by %.2f", carried_[0].chain.Path().c_str(), multiplier_);
    for (std::size_t i = 1; i < carried_.size(); ++i) log::Line("light: %s turns with the beam", carried_[i].chain.Path().c_str());
}

void Carrier::Apply(void* ctx, const Mat4& clean, const Mat4& drawn, double multiplier) {
    if (!written_.empty()) return;
    // Loading a save tears the player down and builds a new one, so the component
    // is looked for again on a cadence even while one is held.
    if (!controller_ || --framesToSearch_ <= 0) {
        framesToSearch_ = rt::kSearchEveryFrames;
        void* found = scene_->FirstComponent(ctx, *controllerType_);
        if (found != controller_) {
            controller_ = found;
            for (Carried& c : carried_) {
                c.object = nullptr;
                c.saidStray = false;
                c.saidFault = false;
            }
            log::Line("light: component %s", found ? "found" : "gone");
        }
        if (!controller_) return;
    }
    // A component freed under us, or its memory handed to something else, no
    // longer reads as its type.
    if (!rt::Scene::Is(controller_, controllerType_)) {
        controller_ = nullptr;
        return;
    }
    for (Carried& c : carried_) c.chain.Prepare(ctx);
    bool beamWritten = false;
    for (std::size_t i = 0; i < carried_.size(); ++i) {
        // What turns with the beam turns only while the beam does.
        if (i > 0 && !beamWritten) break;
        Carried& c = carried_[i];
        void* object = nullptr;
        void* transform = nullptr;
        const rt::Type* stray = nullptr;
        int strayStep = -1;
        const bool read = Find(ctx, c, object, transform, stray, strayStep);
        if (stray && !c.saidStray) {
            c.saidStray = true;
            log::Line("light: %s is a %s, which has no %s, so %s", c.chain.At(strayStep).c_str(), rt::Tdb::Get().FullName(*stray).c_str(),
                      c.chain.Name(strayStep).c_str(), i == 0 ? "there is no beam" : "nothing turns with the beam there");
        }
        Mat4* world = read && transform ? static_cast<Mat4*>(scene_->WorldMatrix(ctx, transform)) : nullptr;
        // Two paths to one transform turn it once.
        for (const Written& w : written_)
            if (w.world == world) world = nullptr, transform = nullptr;
        Mat4 own{};
        if (!read || (transform && (!world || !Lead(world, clean, drawn, multiplier, own)))) {
            // What was turned before is put back by Restore as usual.
            if (i == 0) {
                log::Line("light: the component or its transform did not read; looking for it again");
                controller_ = nullptr;
                return;
            }
            if (!c.saidFault) log::Line("light: %s did not read, so it does not turn with the beam this frame", c.chain.Path().c_str());
            c.saidFault = true;
            continue;
        }
        if (object && object != c.object) {
            if (i == 0)
                log::Line("light: the beam is %p", object);
            else
                log::Line("light: %s is %p", c.chain.Path().c_str(), object);
        }
        c.object = object;
        if (!world) continue;
        written_.push_back({world, own});
        if (i == 0) beamWritten = true;
    }
    if (beamWritten && turnLogsLeft_ > 0 && ::cameraunlock::effects::BasisTurnDegrees(clean.m, drawn.m) > 5.0) {
        --turnLogsLeft_;
        log::Line("light: view turned %.1f, beam turned %.1f", ::cameraunlock::effects::BasisTurnDegrees(clean.m, drawn.m),
                  ::cameraunlock::effects::BasisTurnDegrees(written_[0].own.m, written_[0].world->m));
    }
}

bool Carrier::Find(void* ctx, const Carried& carried, void*& object, void*& transform, const rt::Type*& stray, int& strayStep) {
    if (!carried.chain.Follow(ctx, controller_, object, stray, strayStep)) return false;
    // The last step holds the light's GameObject (Requiem) or the light
    // component itself (Resident Evil 4's via.render.Light, Resident Evil 7's
    // via.render.IESLight, Resident Evil 2's via.render.IESLight on its
    // app.ropeway.FlashLight).
    if (object && !Placed(object)) object = nullptr;
    if (object) transform = scene_->TransformOf(ctx, object);
    return true;
}

bool Carrier::Placed(void* object) const { return rt::Scene::Is(object, gameObjectType_) || rt::Scene::IsA(object, componentType_); }

bool Carrier::Lead(Mat4* world, const Mat4& clean, const Mat4& drawn, double multiplier, Mat4& own) {
    __try {
        own = CU_SEH_LOAD(world);
        Mat4 led = own;
        ::cameraunlock::effects::CarryTurn(led.m, clean.m, drawn.m, multiplier);
        CU_SEH_STORE(world, led);
        return true;
    } __except (cameraunlock::memory::MemoryFaultFilter(GetExceptionInformation())) {
        return false;
    }
}

void Carrier::Restore() {
    for (const Written& w : written_) *w.world = w.own;
    written_.clear();
}

}  // namespace uht::re::light
