// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <jni.h>
#include <jvmti.h>

#include <vector>

// Rewrites the game's classes through JVMTI retransformation: the class file hook hands each
// target's bytes to the host's transform(String, byte[]) and takes back what it returns.
namespace uht::java::class_patch {

// The VM's JVMTI environment, with can_retransform_classes and the class file hook set up.
jvmtiEnv* TakeJvmti(JavaVM* vm);

// Retransforms `targets` through `transform`, a static method of `host` taking
// (String internalName, byte[] bytes) and returning the new bytes or null. When any class's
// patch fails, every target is retransformed again unpatched and this throws.
void Apply(jvmtiEnv* jvmti, jclass host, jmethodID transform, const std::vector<jclass>& targets);

}  // namespace uht::java::class_patch
