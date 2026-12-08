// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "first_person.h"

#include <Windows.h>

#include <cameraunlock/logging/file_log.h>

#include "vector3.h"

namespace uht::unity {
namespace {

namespace log = ::cameraunlock::logging;

// A character spawned after a load is picked up: a missing body or bone is looked for again this often.
constexpr unsigned long long kLookAgainMs = 1000;

}  // namespace

FirstPerson::FirstPerson(Runtime& rt, Engine& engine, Body& body, const profile::FirstPerson& section, const Runtime::Roots& roots)
    : rt_(rt), engine_(engine), body_(body), section_(section), roots_(roots), on_(section.startOn) {}

bool FirstPerson::TryView(Vector3& eye, Quaternion& rotation) {
    if (!On() || !Find()) return false;
    rotation = Yaw(FacingYaw(engine_.Rotation(bodyTransform_)));
    const auto& o = section_.eyeOffsetM;
    const Vector3 offset = Rotate(rotation, {static_cast<float>(o[0]), static_cast<float>(o[1]), static_cast<float>(o[2])});
    eye = Sum(engine_.Position(bone_), offset);
    return true;
}

// The body and bone once found are kept until destroyed.
bool FirstPerson::Find() {
    if (bone_ && !rt_.Destroyed(bone_) && bodyTransform_ && !rt_.Destroyed(bodyTransform_)) return true;
    bone_ = nullptr;
    if (GetTickCount64() < nextLook_) return false;
    nextLook_ = GetTickCount64() + kLookAgainMs;

    const PathValue v = rt_.Evaluate(section_.body, roots_);
    bodyTransform_ = v.Ok() ? engine_.TransformOfValue(v.value) : nullptr;
    if (!bodyTransform_) {
        once_.Line("body|" + v.detail, "first person: body " + section_.body.text + " unreadable: " +
                                           (v.Ok() ? std::string("not a Transform, Component or GameObject") : v.detail));
        return false;
    }
    animator_ = body_.AnimatorUnder(bodyTransform_);
    if (section_.bonePath) {
        const PathValue b = rt_.Evaluate(*section_.bonePath, roots_);
        bone_ = b.Ok() ? engine_.TransformOfValue(b.value) : nullptr;
        if (!bone_) once_.Line("bone|" + b.detail, "first person: bone " + section_.bonePath->text + " unreadable: " + b.detail);
    } else if (!animator_) {
        once_.Line("animator", "first person: " + engine_.Name(bodyTransform_) + " has no Animator to find its " + section_.bone + " bone on");
    } else {
        bone_ = body_.Bone(animator_, section_.bone);
        if (!bone_) once_.Line("humanoid", "first person: " + engine_.Name(bodyTransform_) + "'s Animator has no humanoid " + section_.bone + " bone");
    }
    if (!bone_) return false;
    log::Line("first person: the eye sits on %s's %s", engine_.Name(bodyTransform_).c_str(), engine_.Name(bone_).c_str());
    return true;
}

}  // namespace uht::unity
