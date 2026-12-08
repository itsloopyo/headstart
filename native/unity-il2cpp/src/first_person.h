// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <atomic>
#include <string>

#include "body.h"
#include "once_log.h"
#include "profile.h"
#include "runtime.h"
#include "unity_engine.h"
#include "unity_math.h"

// [first_person]: the eye for a game that has no first-person view; the Mono
// host's Runtime/FirstPerson.cs. It sits on the character's head bone, offset to
// the eyes, and faces where the body faces with the horizon level; the head pose
// goes on top. The bone's position is read and never its rotation, so a head
// bone turned with the player's head ([head]) does not feed back.
namespace uht::unity {

class FirstPerson {
public:
    FirstPerson(Runtime& rt, Engine& engine, Body& body, const profile::FirstPerson& section, const Runtime::Roots& roots);

    const profile::FirstPerson& Section() const { return section_; }

    // Flipped by the [hotkeys] first_person key, from the hotkey thread.
    void Toggle() {
        bool was = on_.load();
        while (!on_.compare_exchange_weak(was, !was)) {
        }
    }
    // As the player left it with the game's own camera key.
    void Set(bool on) { on_.store(on); }
    bool On() const { return on_.load(); }

    bool TryView(Vector3& eye, Quaternion& rotation);
    // The character's Animator while one is found, for [head] to turn its head bone by.
    il::Object* Animator() { return Find() ? animator_ : nullptr; }

private:
    bool Find();

    Runtime& rt_;
    Engine& engine_;
    Body& body_;
    const profile::FirstPerson& section_;
    const Runtime::Roots& roots_;
    std::atomic<bool> on_;
    il::Object* bodyTransform_ = nullptr;
    il::Object* bone_ = nullptr;
    il::Object* animator_ = nullptr;
    unsigned long long nextLook_ = 0;
    OnceLog once_;
};

}  // namespace uht::unity
