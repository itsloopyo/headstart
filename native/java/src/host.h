// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <jni.h>

#include <filesystem>

// The profile path: picks the profile by the main class, loads the host jars from `dir`\host
// beside the game's classes, patches the game and feeds the host's frames through the shared
// pose pipeline.
namespace uht::java::host {

void Run(JNIEnv* env, JavaVM* vm, const std::filesystem::path& dir);

}  // namespace uht::java::host
