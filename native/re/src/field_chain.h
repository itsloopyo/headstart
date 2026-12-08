// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <string>
#include <vector>

#include <cameraunlock/re_engine/scene.h>
#include <cameraunlock/re_engine/tdb.h>

#include "rt/rt.h"

// Objects a profile reaches from a component by naming fields in turn. Each
// step is a field of the object the step before holds, or "@Type", the
// component of that type on the GameObject the step before holds (Resident
// Evil 2's PlayerCondition keeps the flashlight's GameObject, and the beam is
// a field of the app.ropeway.FlashLight on it).
namespace uht::re {

class FieldChain {
public:
    // `from` is the type the first step is read from; `where` starts every
    // message. Throws naming a field or type that is missing, a field that
    // holds a struct, or an "@Type" step after a field that holds no
    // via.GameObject.
    FieldChain(const rt::Type& from, const std::vector<std::string>& steps, const std::string& where, rt::Scene& scene);

    // Game thread, outside any __try: the System.Type objects the "@Type"
    // steps hand to getComponent. Throws when the engine gives none.
    void Prepare(void* ctx);

    // Reads the chain from `object`, which reads as the `from` type. `out` is
    // what the last step holds, null when a step on the way holds null. When an
    // object on the way is not the type its step reads from, `out` is null,
    // `stray` is that object's type and `strayStep` the step. False when an
    // object on the way does not read as a live object or a field does not read. Game thread, after Prepare.
    bool Follow(void* ctx, void* object, void*& out, const rt::Type*& stray, int& strayStep) const;

    // "Type.field.@Other.field" up to the object step `step` reads from, for
    // the log, and the step's name.
    const std::string& At(int step) const { return steps_[static_cast<std::size_t>(step)].at; }
    const std::string& Name(int step) const { return steps_[static_cast<std::size_t>(step)].name; }
    // The whole path, for the log.
    const std::string& Path() const { return path_; }

private:
    using Find = void* (*)(void* ctx, void* self, void* type);

    struct Step {
        // The type the step is read from: an object deriving from it.
        const rt::Type* from;
        // A field's offset, or -1 for an "@Type" step.
        int offset;
        // For an "@Type" step, the component's type and its System.Type.
        const rt::Type* component;
        void* runtimeType;
        std::string name;
        std::string at;
    };

    rt::Scene* scene_;
    Find getComponent_ = nullptr;
    std::vector<Step> steps_;
    std::string path_;
};

}  // namespace uht::re
