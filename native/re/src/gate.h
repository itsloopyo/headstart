// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include <cameraunlock/re_engine/scene.h>
#include <cameraunlock/re_engine/tdb.h>

#include "profile.h"
#include "rt/rt.h"

// Whether a frame is gameplay: the engine's own clock (time stopped is a pause or
// a menu in every RE Engine game) and the profile's [[gate]] checks on the
// game's managers. Read on every frame: a cut scene starts on a frame of its own,
// and a gate read 100 ms apart let the head pose onto Requiem's first 80 ms of
// one (the cut scene camera and the player's own head turned with it).
namespace uht::re {

class Gate {
public:
    // Finds every method the checks call and every field they read. Throws naming what the profile asks
    // for and the game does not have.
    // `section` names the profile section the checks came from, for the log
    // and for refusals. `scene` finds a singleton that is a component with no
    // static get_Instance (Village's app.SingletonBehavior`1 declares it as an
    // instance method); it outlives the gate.
    Gate(const std::vector<profile::GateCheck>& checks, rt::Scene& scene, const std::string& section = "[[gate]]");

    // Why the pose is held this frame, or empty while it is gameplay: the
    // engine's clock stopped, a check that holds, or one that cannot be read.
    // Called on the thread running the frame.
    std::string HeldBy(void* ctx);

    // The checks alone, without the clock: Holds with `why` the first check
    // that holds, Unread with `why` what faulted, Clear when none holds. A
    // null part way along a then chain is no answer from that check. Called on
    // the thread running the frame.
    enum class Answer { Clear, Holds, Unread };
    Answer Ask(void* ctx, std::string& why) const;

    // The object the first check's getter chain answers (a check made with
    // holds_when "null"), or null where the chain stops at a null, at an answer
    // of another type than a step names, or faults. Game thread.
    void* Object(void* ctx) const;
    // The object the first check's getter is called on (its singleton), or
    // null where there is none this frame. Game thread, after Object.
    void* Instance(void* ctx) const;
    // The type the first check's getter chain answers, or null where the
    // type database does not give it.
    const rt::Type* Answers() const { return checks_.empty() ? nullptr : checks_.front().answer; }

private:
    // How a check finds the object its getter or field is read on.
    enum class From {
        GetInstance,  // the singleton's static get_Instance
        Component,    // the singleton is a component in the scene
        None,         // the getter is static, on a static class: no object
    };
    struct Check {
        profile::GateCheck spec;
        void* instance = nullptr;  // the singleton's get_Instance
        void* getter = nullptr;
        From from = From::GetInstance;
        const rt::Type* type = nullptr;  // the singleton's, for From::Component
        const rt::Type* answer = nullptr;  // what the getter chain answers
        std::vector<void*> then;  // the profile's then getters, in turn
        // The type a then step names ("app.Sub.get_X"), the answer is checked
        // against before it is called; null for a step that names none.
        std::vector<const rt::Type*> thenAs;
        // The type each then getter is declared on, which the object it is
        // called on must be; null where that is an interface.
        std::vector<const rt::Type*> thenOn;
        int fieldOffset = -1;
        std::uint32_t fieldSize = 0;
        // holds_when "other_than": the enum constants' values and the enum's size in bytes.
        std::vector<std::int64_t> constants;
        std::uint32_t constantSize = 0;
        // arg: the enum constants' values the last getter is asked with.
        std::vector<std::int64_t> args;
    };
    // Finds what one profile check calls or reads. Throws naming what the
    // profile asks for and the game does not have. `component` is via.Component.
    Check Resolve(const profile::GateCheck& spec, const rt::Type& component) const;
    // Finds each `then` getter of `spec` into `check`, from what `getter`
    // answers, adding each step to `chain` for the log. The type the last
    // getter answers, or null when the type database does not give it.
    const rt::Type* ResolveThen(const profile::GateCheck& spec, const rt::Method& getter, Check& check, std::string& chain) const;
    // The check's getter chain run to its end: Unread when a call faulted or
    // there is no instance, Holds when a step was not reached (`value` 0).
    Answer Run(const Check& c, void* ctx, std::uintptr_t& value, std::string& why) const;
    // The object a check reads, or null with `why` set.
    void* Self(const Check& c, void* ctx, std::string& why) const;
    rt::Scene* scene_;
    std::string section_;
    void* globalSpeed_ = nullptr;
    std::vector<Check> checks_;
    // The component each From::Component check found last, by index in
    // checks_, and the frames since it was looked for.
    struct Found {
        void* component = nullptr;
        int frames = 1 << 20;  // looked for on the first frame
    };
    mutable std::vector<Found> components_;
};

}  // namespace uht::re
