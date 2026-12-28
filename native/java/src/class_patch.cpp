// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include "class_patch.h"

#include <stdexcept>
#include <string>

#include <cameraunlock/logging/file_log.h>

#include "jni_support.h"

namespace uht::java::class_patch {
namespace {

namespace log = cameraunlock::logging;

struct Transforming {
    jclass host = nullptr;
    jmethodID transform = nullptr;
    std::vector<jclass> targets;
    bool on = false;
    std::string error;
};
Transforming g_transforming;

void JNICALL ClassFileLoadHook(jvmtiEnv* jvmti, JNIEnv* env, jclass redefined, jobject, const char* name, jobject,
                               jint length, const unsigned char* data, jint* newLength, unsigned char** newData) {
    if (!g_transforming.on || !redefined || !name) return;
    bool ours = false;
    for (jclass t : g_transforming.targets) ours = ours || env->IsSameObject(t, redefined);
    if (!ours) return;
    jbyteArray bytes = env->NewByteArray(length);
    env->SetByteArrayRegion(bytes, 0, length, reinterpret_cast<const jbyte*>(data));
    jstring className = env->NewStringUTF(name);
    auto result = static_cast<jbyteArray>(env->CallStaticObjectMethod(g_transforming.host, g_transforming.transform, className, bytes));
    if (std::string e = jni::TakeException(env); !e.empty()) {
        g_transforming.error += std::string(name) + ": " + e + "; ";
        return;
    }
    if (!result) return;
    const jint n = env->GetArrayLength(result);
    unsigned char* copy = nullptr;
    if (jvmti->Allocate(n, &copy) != JVMTI_ERROR_NONE) {
        g_transforming.error += std::string(name) + ": JVMTI could not allocate the new class; ";
        return;
    }
    env->GetByteArrayRegion(result, 0, n, reinterpret_cast<jbyte*>(copy));
    *newLength = n;
    *newData = copy;
    log::Line("patch: %s rewritten (%d bytes, was %d)", name, n, length);
}

void Retransform(jvmtiEnv* jvmti, const std::vector<jclass>& targets, bool patch) {
    g_transforming.on = patch;
    jni::Jvmti(jvmti->SetEventNotificationMode(JVMTI_ENABLE, JVMTI_EVENT_CLASS_FILE_LOAD_HOOK, nullptr),
               "enabling the class file hook");
    const jvmtiError e = jvmti->RetransformClasses(static_cast<jint>(targets.size()), targets.data());
    jvmti->SetEventNotificationMode(JVMTI_DISABLE, JVMTI_EVENT_CLASS_FILE_LOAD_HOOK, nullptr);
    g_transforming.on = false;
    jni::Jvmti(e, "RetransformClasses");
}

}  // namespace

jvmtiEnv* TakeJvmti(JavaVM* vm) {
    jvmtiEnv* jvmti = nullptr;
    const jint got = vm->GetEnv(reinterpret_cast<void**>(&jvmti), JVMTI_VERSION_21);
    if (got != JNI_OK) throw std::runtime_error("the VM gave no JVMTI environment (GetEnv returned " + std::to_string(got) + ")");
    jvmtiCapabilities potential{};
    jni::Jvmti(jvmti->GetPotentialCapabilities(&potential), "GetPotentialCapabilities");
    log::Line("jvmti: potential can_retransform_classes=%u can_retransform_any_class=%u can_generate_all_class_hook_events=%u",
              potential.can_retransform_classes, potential.can_retransform_any_class,
              potential.can_generate_all_class_hook_events);
    jvmtiCapabilities want{};
    want.can_retransform_classes = 1;
    jni::Jvmti(jvmti->AddCapabilities(&want), "AddCapabilities(can_retransform_classes)");
    jvmtiCapabilities have{};
    jni::Jvmti(jvmti->GetCapabilities(&have), "GetCapabilities");
    log::Line("jvmti: granted can_retransform_classes=%u", have.can_retransform_classes);
    jvmtiEventCallbacks callbacks{};
    callbacks.ClassFileLoadHook = &ClassFileLoadHook;
    jni::Jvmti(jvmti->SetEventCallbacks(&callbacks, sizeof(callbacks)), "SetEventCallbacks");
    return jvmti;
}

void Apply(jvmtiEnv* jvmti, jclass host, jmethodID transform, const std::vector<jclass>& targets) {
    g_transforming.host = host;
    g_transforming.transform = transform;
    g_transforming.targets = targets;
    g_transforming.error.clear();
    Retransform(jvmti, targets, true);
    if (!g_transforming.error.empty()) {
        // Classes whose patch went in are put back, so the game is as it was.
        Retransform(jvmti, targets, false);
        throw std::runtime_error("a patch could not be written, and every class is back as the game shipped it: " +
                                 g_transforming.error);
    }
}

}  // namespace uht::java::class_patch
