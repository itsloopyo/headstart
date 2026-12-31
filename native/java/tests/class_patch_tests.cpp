// SPDX-License-Identifier: LicenseRef-Headstart
// Copyright (c) 2026 itsloopyo

#include <cstring>

#include "../../common/tests/check.h"
#include "class_patch.h"

namespace {

using namespace uht::java;
using uht::test::Throws;

// A VM of only what class_patch asks for: one class of four bytes, which the transform gives back as they are.
struct Vm {
    jvmtiEventCallbacks callbacks{};
    bool listening = false, full = false;
    int rewritten = 0;
    JNINativeInterface_ jni{};
    JNIEnv env{};
    jvmtiInterface_1_ tools{};
    jvmtiEnv jvmti{};
    JNIInvokeInterface_ invoke{};
    JavaVM vm{};
    unsigned char given[4]{};
} g;

template <class T>
T Some(std::intptr_t n) { return reinterpret_cast<T>(n); }

// A function, since clang-cl cannot make a variadic function of a lambda.
jvmtiError JNICALL SetEventNotificationMode(jvmtiEnv*, jvmtiEventMode mode, jvmtiEvent, jthread, ...) {
    g.listening = mode == JVMTI_ENABLE;
    return JVMTI_ERROR_NONE;
}

void Fill() {
    g.env.functions = &g.jni;
    g.jvmti.functions = &g.tools;
    g.vm.functions = &g.invoke;
    g.invoke.GetEnv = [](JavaVM*, void** out, jint) -> jint { *out = &g.jvmti; return JNI_OK; };
    g.tools.GetPotentialCapabilities = [](jvmtiEnv*, jvmtiCapabilities*) { return JVMTI_ERROR_NONE; };
    g.tools.AddCapabilities = [](jvmtiEnv*, const jvmtiCapabilities*) { return JVMTI_ERROR_NONE; };
    g.tools.GetCapabilities = [](jvmtiEnv*, jvmtiCapabilities*) { return JVMTI_ERROR_NONE; };
    g.tools.SetEventCallbacks = [](jvmtiEnv*, const jvmtiEventCallbacks* c, jint) { g.callbacks = *c; return JVMTI_ERROR_NONE; };
    g.tools.SetEventNotificationMode = &SetEventNotificationMode;
    g.tools.Allocate = [](jvmtiEnv*, jlong, unsigned char** to) {
        *to = g.given;
        return g.full ? JVMTI_ERROR_OUT_OF_MEMORY : JVMTI_ERROR_NONE;
    };
    g.tools.RetransformClasses = [](jvmtiEnv* jvmti, jint count, const jclass* classes) {
        g.rewritten = 0;
        for (jint i = 0; i < count && g.listening; ++i) {
            const unsigned char was[4]{};
            jint length = 0;
            unsigned char* now = nullptr;
            g.callbacks.ClassFileLoadHook(jvmti, &g.env, classes[i], nullptr, "a/Game", nullptr, 4, was, &length, &now);
            g.rewritten += now != nullptr;
        }
        return JVMTI_ERROR_NONE;
    };
    g.jni.IsSameObject = [](JNIEnv*, jobject a, jobject b) -> jboolean { return a == b; };
    g.jni.NewByteArray = [](JNIEnv*, jsize) { return Some<jbyteArray>(3); };
    g.jni.SetByteArrayRegion = [](JNIEnv*, jbyteArray, jsize, jsize, const jbyte*) {};
    g.jni.GetByteArrayRegion = [](JNIEnv*, jbyteArray, jsize, jsize n, jbyte* to) { std::memset(to, 0, n); };
    g.jni.NewStringUTF = [](JNIEnv*, const char*) { return Some<jstring>(4); };
    g.jni.CallStaticObjectMethodV = [](JNIEnv*, jclass, jmethodID, va_list) { return Some<jobject>(3); };
    g.jni.ExceptionCheck = [](JNIEnv*) -> jboolean { return JNI_FALSE; };
    g.jni.GetArrayLength = [](JNIEnv*, jarray) -> jsize { return 4; };
}

}  // namespace

int main() {
    Fill();
    jvmtiEnv* const jvmti = class_patch::TakeJvmti(&g.vm);
    const std::vector<jclass> targets{Some<jclass>(1)};
    const auto apply = [&] { class_patch::Apply(jvmti, Some<jclass>(2), Some<jmethodID>(5), targets); };
    apply();
    CHECK(g.rewritten == 1);
    // 3D's patches fail, and head tracking's go in again after them.
    g.full = true;
    CHECK(Throws(apply));
    CHECK(g.rewritten == 0);
    g.full = false;
    CHECK(!Throws(apply));
    CHECK(g.rewritten == 1);
    return uht::test::Tally();
}
