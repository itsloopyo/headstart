// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "backend.h"

#include <Windows.h>

#include <jni.h>

#include <optional>
#include <stdexcept>
#include <string>

#include "agent.h"
#include "host.h"
#include "order.h"

namespace uht::java {
namespace {

JavaVM* FindVm() {
    HMODULE jvm = GetModuleHandleW(L"jvm.dll");
    if (!jvm) throw std::runtime_error("no Java VM in this process (jvm.dll is not loaded)");
    using GetCreated = jint(JNICALL*)(JavaVM**, jsize, jsize*);
    const auto getCreated = reinterpret_cast<GetCreated>(GetProcAddress(jvm, "JNI_GetCreatedJavaVMs"));
    if (!getCreated) throw std::runtime_error("jvm.dll exports no JNI_GetCreatedJavaVMs");
    JavaVM* vm = nullptr;
    jsize count = 0;
    if (getCreated(&vm, 1, &count) != JNI_OK || count < 1) throw std::runtime_error("jvm.dll is loaded but has no running VM");
    return vm;
}

}  // namespace

void RunBackend(const std::filesystem::path& dir) {
    const std::optional<order::Order> pending = agent::TakeOrder(dir);
    JavaVM* vm = FindVm();
    JNIEnv* env = nullptr;
    JavaVMAttachArgs args{JNI_VERSION_21, const_cast<char*>("Headstart backend"), nullptr};
    if (vm->AttachCurrentThreadAsDaemon(reinterpret_cast<void**>(&env), &args) != JNI_OK)
        throw std::runtime_error("could not attach to the Java VM");
    try {
        if (pending) agent::Run(env, vm, *pending);
        else host::Run(env, vm, dir);
    } catch (...) {
        vm->DetachCurrentThread();
        throw;
    }
    vm->DetachCurrentThread();
}

}  // namespace uht::java
