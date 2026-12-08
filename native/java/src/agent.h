// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#pragma once

#include <jni.h>

#include <filesystem>
#include <optional>

#include "order.h"

// A package's agent, loaded as -javaagent would load it, but late.
namespace uht::java::agent {

// The order Headstart left for this process, read and deleted; none when it left none, or left
// it for an earlier process that had this one's id.
std::optional<order::Order> TakeOrder(const std::filesystem::path& dir);

// Sets the order's system properties and starts its jar through instrument.dll's Agent_OnAttach.
void Run(JNIEnv* env, JavaVM* vm, const order::Order& o);

}  // namespace uht::java::agent
